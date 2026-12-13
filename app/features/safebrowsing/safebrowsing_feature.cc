// "safebrowsing" feature: warnings for phishing and malware sites from local lists (SAFE-001..003,
// docs/adr/0016-local-safe-browsing-lists.md). The lists live in the process-wide Service
// (safebrowsing_service.h); this per-profile part checks each navigation of the profile's tabs (normal and
// private windows) and shows the warning page.
//
// What is checked (from VeyraWindow::OnBeforeBrowse, before any request goes out): every http(s) navigation
// of a tab's main frame (Feature::InterceptMainFrameNavigation, asked before every other feature: InterceptOrder
// -100, so a listed http:// site shows this warning rather than HTTPS-only's upgrade or page) and of its
// subframes (Feature::OnNavigationStarting), each server redirect included.
//   - Main frame on a list: the navigation is cancelled and the tab shows veyra://dangerous/ ("Dangerous
//     site: <host> is on a list of phishing / malware sites") instead. "Go back (recommended)" returns to
//     the page before (or a new tab page); "Continue anyway" loads the address and remembers the host for
//     this session (normal and private windows separately, never on disk).
//   - Subframe on a list: cancelled quietly (the frame stays empty). A full-page warning over the site the
//     user opened would blame that site for an embedded frame (often an ad), and "Go back" would leave a
//     site that is not on any list. A host the user continued to is not blocked in frames either.
// Downloads that start without a navigation (<a download>) are not checked here.
//
// Bridge (docs/bridge/safebrowsing.md):
//   safebrowsing.get {} -> status                      settings page, sidebar
//   safebrowsing.set {enabled} -> status               settings page, sidebar
//   safebrowsing.update {} -> {ok}                     settings page, sidebar
//   safebrowsing.proceed {} -> {ok}                    veyra://dangerous ("Continue anyway")
//   safebrowsing.leave {} -> {ok}                      veyra://dangerous ("Go back" without history)
//   safebrowsing.check {url} -> {listed, threat, byUrl, host}   sidebar only (diagnostics, tests)
//   event safebrowsing.changed {status}
// Pref: safebrowsing.enabled (bool, default true), per profile.
//
// Test builds: --veyra-safebrowsing-lists-test=<base url> fetches the lists from <base url><id>.txt (a
// loopback server of tests/safebrowsing/), accepts small lists and turns automatic updates off.

#include <memory>
#include <set>
#include <string>

#include "app/core/internal_pages.h"
#include "app/features/feature.h"
#include "app/features/safebrowsing/core/safe_lists.h"
#include "app/features/safebrowsing/safebrowsing_service.h"
#include "app/services/diagnostics/log_files.h"
#include "app/services/prefs/prefs.h"
#include "app/services/util/utf8_path.h"
#include "include/base/cef_logging.h"
#include "include/wrapper/cef_helpers.h"
#include "veyra_build_config.h"

#if VEYRA_TEST_HOOKS
#include "include/cef_command_line.h"
#endif

namespace veyra {
namespace {

using safebrowsing::Service;

constexpr char kEnabledKey[] = "safebrowsing.enabled";
constexpr char kChangedEvent[] = "safebrowsing.changed";

#if VEYRA_TEST_HOOKS
constexpr char kTestListsSwitch[] = "veyra-safebrowsing-lists-test";
#endif

class SafeBrowsingFeature : public Feature {
 public:
  std::string_view name() const override { return "safebrowsing"; }

  void Start(FeatureHost& host) override {
    CEF_REQUIRE_UI_THREAD();
    host_ = &host;
    prefs::Prefs& prefs = host.Prefs();
    prefs.Register(kEnabledKey, true);
    std::string test_base;
#if VEYRA_TEST_HOOKS
    CefRefPtr<CefCommandLine> cl = CefCommandLine::GetGlobalCommandLine();
    if (cl && cl->HasSwitch(kTestListsSwitch)) test_base = cl->GetSwitchValue(kTestListsSwitch).ToString();
#endif
    // Process-wide folder next to the profiles: <user data root>/DangerousSites (like Shields' lists; the
    // "Safe Browsing" folder there is Chromium's own).
    std::string data_dir;
    if (!host.DataDir().empty()) {
      data_dir = PathToUtf8(PathFromUtf8(host.DataDir()).parent_path().parent_path() / "DangerousSites");
    }
    Service& service = Service::Get();
    service.Start(this, data_dir, std::move(test_base));
    service.SetWanted(this, prefs.GetBool(kEnabledKey));
    observer_ = service.AddObserver([this] { BroadcastStatus(); });
    prefs_observer_ = prefs.AddObserver([this](const std::string& key) {
      if (key != kEnabledKey || !host_) return;
      Service::Get().SetWanted(this, host_->Prefs().GetBool(kEnabledKey));
      BroadcastStatus();
    });
  }

  void Shutdown() override {
    *alive_ = false;
    if (host_ && prefs_observer_) host_->Prefs().RemoveObserver(prefs_observer_);
    prefs_observer_ = 0;
    if (observer_) Service::Get().RemoveObserver(observer_);
    observer_ = 0;
    Service::Get().Stop(this);
    host_ = nullptr;
  }

  // Main frames (asked before HTTPS-only: a listed http:// site shows this warning, not the https upgrade).
  int InterceptOrder() const override { return -100; }

  bool InterceptMainFrameNavigation(const TabInfo& tab, CefRefPtr<CefBrowser> /*browser*/,
                                    CefRefPtr<CefRequest> request, bool is_redirect) override {
    const std::string url = request->GetURL().ToString();
    const safebrowsing::Match match = Listed(tab, url);
    if (!match) return false;
    LOG(WARNING) << "safebrowsing: blocked " << diagnostics::RedactUrl(url) << " ("
                 << safebrowsing::ThreatName(match.threat) << (match.by_url ? " list, address" : " list, site")
                 << (is_redirect ? ", redirect" : "") << ")";
    safebrowsing::WarningInfo info;
    info.url = url;
    info.threat = match.threat;
    info.by_url = match.by_url;
    const std::string page = safebrowsing::BuildWarningPageUrl(info);
    const int tab_id = tab.tab_id;
    // After OnBeforeBrowse returned (the cancelled navigation ends first).
    PostToUi([this, alive = alive_, page, tab_id] {
      if (*alive && host_) host_->OpenUrl(page, OpenDisposition::kCurrentTab, tab_id);
    });
    return true;
  }

  // Subframes: cancelled quietly (see the file comment).
  bool OnNavigationStarting(int browser_id, bool main_frame, const std::string& url, bool /*user_gesture*/,
                            uint32_t /*transition*/, bool /*is_redirect*/) override {
    if (main_frame || !host_) return false;
    TabInfo tab;
    if (!host_->FindTabByBrowserId(browser_id, &tab)) return false;
    const safebrowsing::Match match = Listed(tab, url);
    if (!match) return false;
    LOG(WARNING) << "safebrowsing: blocked a frame of " << diagnostics::RedactUrl(url) << " ("
                 << safebrowsing::ThreatName(match.threat) << " list)";
    return true;
  }

  bool AllowCommandFromPage(std::string_view page_host, std::string_view cmd) const override {
    if (page_host == "settings") {
      return cmd == "safebrowsing.get" || cmd == "safebrowsing.set" || cmd == "safebrowsing.update";
    }
    if (page_host == safebrowsing::kWarningPageHost) {
      return cmd == "safebrowsing.proceed" || cmd == "safebrowsing.leave";
    }
    return false;
  }

  void HandleCommand(const BridgeRequest& request, BridgeCallback callback) override {
    if (!host_) return ReplyError(callback, 503, "not ready");
    const std::string& cmd = request.cmd;
    if (cmd == "safebrowsing.get") return ReplyDictionary(callback, Status());
    if (cmd == "safebrowsing.set") {
      if (request.args->GetType("enabled") != VTYPE_BOOL) return ReplyError(callback, 400, "enabled must be a bool");
      host_->Prefs().Set(kEnabledKey, request.args->GetBool("enabled"));
      return ReplyDictionary(callback, Status());
    }
    if (cmd == "safebrowsing.update") {
      Service::Get().UpdateNow();
      return ReplyOk(callback);
    }
    if (cmd == "safebrowsing.proceed" || cmd == "safebrowsing.leave") {
      // The calling tab's own page says what it warns about; nothing is taken from the caller.
      const TabInfo* tab = nullptr;
      const std::vector<TabInfo> tabs = host_->AllTabs();
      for (const TabInfo& t : tabs) {
        if (t.tab_id == request.tab_id) tab = &t;
      }
      safebrowsing::WarningInfo info;
      if (!tab || !safebrowsing::ParseWarningPageUrl(tab->url, &info)) {
        return ReplyError(callback, 400, "not a warning page");
      }
      if (cmd == "safebrowsing.leave") {
        host_->OpenUrl(kNewTabPageUrl, OpenDisposition::kCurrentTab, tab->tab_id);
        return ReplyOk(callback);
      }
      safebrowsing::UrlKeys keys;
      if (!safebrowsing::MakeUrlKeys(info.url, &keys)) return ReplyError(callback, 400, "invalid address");
      Allowed(tab->is_private).insert(keys.host);
      LOG(WARNING) << "safebrowsing: the user continued to " << diagnostics::RedactUrl(info.url);
      host_->OpenUrl(info.url, OpenDisposition::kCurrentTab, tab->tab_id);
      return ReplyOk(callback);
    }
    if (cmd == "safebrowsing.check" && request.page_host == "ui") {
      const std::string url = request.args->GetType("url") == VTYPE_STRING ? request.args->GetString("url").ToString()
                                                                         : std::string();
      const safebrowsing::Match m = Service::Get().Check(url);
      CefRefPtr<CefDictionaryValue> out = CefDictionaryValue::Create();
      out->SetBool("listed", static_cast<bool>(m));
      out->SetString("threat", std::string(safebrowsing::ThreatName(m.threat)));
      out->SetBool("byUrl", m.by_url);
      out->SetString("host", m.host);
      return ReplyDictionary(callback, out);
    }
    ReplyError(callback, 404, "unknown command");
  }

 private:
  std::set<std::string>& Allowed(bool is_private) { return is_private ? allowed_private_ : allowed_; }

  // The list entry for |url| in |tab|, unless the protection is off or the user continued to the host.
  safebrowsing::Match Listed(const TabInfo& tab, const std::string& url) {
    if (!host_ || !host_->Prefs().GetBool(kEnabledKey)) return {};
    safebrowsing::Match match = Service::Get().Check(url);
    if (match && Allowed(tab.is_private).contains(match.host)) return {};
    return match;
  }

  CefRefPtr<CefDictionaryValue> Status() const {
    const Service& s = Service::Get();
    CefRefPtr<CefDictionaryValue> out = CefDictionaryValue::Create();
    out->SetBool("enabled", host_ && host_->Prefs().GetBool(kEnabledKey));
    out->SetBool("loaded", s.loaded());
    out->SetBool("updating", s.updating());
    out->SetDouble("lastCheck", static_cast<double>(s.last_check()));
    out->SetDouble("lastAttempt", static_cast<double>(s.last_attempt()));
    CefRefPtr<CefListValue> lists = CefListValue::Create();
    size_t i = 0;
    for (const safebrowsing::ListStatus& l : s.Lists()) {
      CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
      d->SetString("id", std::string(l.spec->id));
      d->SetString("name", std::string(l.spec->name));
      d->SetString("threat", std::string(safebrowsing::ThreatName(l.spec->threat)));
      d->SetString("homepage", std::string(l.spec->homepage));
      d->SetString("license", std::string(l.spec->license));
      d->SetString("sources", std::string(l.spec->sources));
      d->SetBool("present", l.present);
      d->SetDouble("entries", static_cast<double>(l.entries));
      d->SetDouble("updated", static_cast<double>(l.updated));
      d->SetString("error", l.error);
      lists->SetDictionary(i++, d);
    }
    out->SetList("lists", lists);
    return out;
  }

  void BroadcastStatus() {
    if (host_) host_->Broadcast(kChangedEvent, Status());
  }

  FeatureHost* host_ = nullptr;
  std::shared_ptr<bool> alive_ = std::make_shared<bool>(true);
  int observer_ = 0;
  int prefs_observer_ = 0;
  std::set<std::string> allowed_;
  std::set<std::string> allowed_private_;

 public:
  ~SafeBrowsingFeature() override { *alive_ = false; }
};

}  // namespace

VEYRA_REGISTER_FEATURE(SafeBrowsingFeature);

}  // namespace veyra
