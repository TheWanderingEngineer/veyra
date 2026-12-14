// "clipguard" feature: the clipboard command warning (SAFE-004, docs/adr/0018-clipboard-command-warning.md,
// docs/bridge/clipguard.md). Fake "verify you are human" pages ("ClickFix") put a hidden command on the clipboard
// and tell the user to paste it into Win+R, Run, Terminal or PowerShell. Veyra notices the copy and warns.
//
// How it works (per profile, while the profile's setting is on):
//   1. The system clipboard is watched (app/features/clipshare/clip_platform.h, shared with the universal
//      clipboard). Only copies made in Veyra count (Source::kVeyra); Veyra's own writes (kSelf: clearing,
//      "Put it back", the universal clipboard) and other apps' copies are ignored.
//   2. Which page made it: the most recently active Veyra window must be one of this profile's, and the browser
//      that last got the focus there must be its active tab's page (FeatureHost::FocusedPageTab), an http(s) or
//      file page. A copy in Veyra's own UI (sidebar, address bar, agent panel) never warns.
//   3. The text is rated (core/command_check.h): kDangerous -> the clipboard is emptied at once and the tab shows a
//      red notice ("Leave this site", "Put it back"); kCommand -> an amber notice ("Clear clipboard", "Don't warn
//      on this site"; the latter not in private windows, which save nothing), skipped for allowed sites.
//      The page leaves full screen first (the notice bar is hidden in full screen) and may not go full screen
//      again while the notice is shown.
//   Nothing about the copied text or the address is logged (level, reason codes and tab id only) or stored; the
//   text for "Put it back" lives in the notice's action, in memory, until the notice closes.
//
// Bridge (docs/bridge/clipguard.md):
//   clipguard.get {} -> Status                        settings page, sidebar
//   clipguard.set {enabled} -> Status                 settings page, sidebar
//   clipguard.removeSite {site} -> Status             settings page, sidebar
//   event clipguard.changed {Status}
// Prefs: clipguard.enabled (bool, default true), clipguard.allowedSites (one host per line).
// Test builds: clipguard.testState (the last decision, the clipboard's text) from the sidebar; see the bridge doc.

#include <algorithm>
#include <memory>
#include <string>
#include <vector>

#include "app/core/tabs/tab_sleep.h"
#include "app/features/clipguard/core/command_check.h"
#include "app/features/clipshare/clip_platform.h"
#include "app/features/feature.h"
#include "app/services/prefs/prefs.h"
#include "include/base/cef_logging.h"
#include "include/wrapper/cef_helpers.h"
#include "veyra_build_config.h"

namespace veyra {
namespace {

namespace cp = clipshare::platform;
using clipguard::Action;
using clipguard::Level;

constexpr char kChangedEvent[] = "clipguard.changed";
constexpr char kNoticePrefix[] = "clipguard:";
constexpr size_t kMaxSiteArgBytes = 2048;

#if defined(OS_MAC)
constexpr bool kMac = true;
#else
constexpr bool kMac = false;
#endif

class ClipGuardFeature : public Feature {
 public:
  ~ClipGuardFeature() override { *alive_ = false; }

  std::string_view name() const override { return "clipguard"; }

  void Start(FeatureHost& host) override {
    CEF_REQUIRE_UI_THREAD();
    host_ = &host;
    prefs::Prefs& prefs = host.Prefs();
    prefs.Register(clipguard::kEnabledPref, true);
    prefs.Register(clipguard::kAllowedSitesPref, std::string());
    prefs_observer_ = prefs.AddObserver([this](const std::string& key) {
      if (!host_ || (key != clipguard::kEnabledPref && key != clipguard::kAllowedSitesPref)) return;
      UpdateWatch();
      host_->Broadcast(kChangedEvent, Status());
    });
    UpdateWatch();
  }

  void Shutdown() override {
    *alive_ = false;
    if (host_ && prefs_observer_) host_->Prefs().RemoveObserver(prefs_observer_);
    prefs_observer_ = 0;
    if (watcher_) cp::RemoveWatcher(watcher_);
    watcher_ = 0;
    host_ = nullptr;
  }

  bool AllowCommandFromPage(std::string_view page_host, std::string_view cmd) const override {
    return page_host == "settings" &&
           (cmd == "clipguard.get" || cmd == "clipguard.set" || cmd == "clipguard.removeSite");
  }

  void HandleCommand(const BridgeRequest& request, BridgeCallback callback) override {
    if (!host_) return ReplyError(callback, 503, "not ready");
    const std::string& cmd = request.cmd;
    CefRefPtr<CefDictionaryValue> args = request.args;
    if (cmd == "clipguard.get") return ReplyDictionary(callback, Status());
    if (cmd == "clipguard.set") {
      if (args->GetType("enabled") != VTYPE_BOOL) return ReplyError(callback, 400, "enabled must be a bool");
      host_->Prefs().Set(clipguard::kEnabledPref, args->GetBool("enabled"));
      return ReplyDictionary(callback, Status());
    }
    if (cmd == "clipguard.removeSite") {
      if (args->GetType("site") != VTYPE_STRING || args->GetString("site").ToString().size() > kMaxSiteArgBytes) {
        return ReplyError(callback, 400, "expected {site: string}");
      }
      const std::string site = tabs::NormalizeSite(args->GetString("site").ToString());
      std::vector<std::string> sites = Sites();
      std::erase(sites, site);
      host_->Prefs().Set(clipguard::kAllowedSitesPref, tabs::JoinSiteList(sites));
      return ReplyDictionary(callback, Status());
    }
#if VEYRA_TEST_HOOKS
    if (cmd == "clipguard.testState" && request.page_host == "ui") {
      // {clear?: true} empties the system clipboard first (a Veyra write: no warning).
      if (args->GetType("clear") == VTYPE_BOOL && args->GetBool("clear")) cp::Clear();
      CefRefPtr<CefDictionaryValue> out = Status();
      out->SetBool("watching", watcher_ != 0 && cp::Watching());
      out->SetInt("seen", test_.seen);
      out->SetString("lastLevel", test_.level);
      out->SetString("lastAction", test_.action);
      out->SetString("lastSkip", test_.skip);
      out->SetString("lastReasons", test_.reasons);
      out->SetInt("lastTabId", test_.tab_id);
      out->SetString("clipboard", cp::ReadText());
      return ReplyDictionary(callback, out);
    }
#endif
    ReplyError(callback, 404, "unknown command");
  }

 private:
  bool Enabled() const { return host_ && host_->Prefs().GetBool(clipguard::kEnabledPref); }

  std::vector<std::string> Sites() const {
    return host_ ? tabs::ParseSiteList(host_->Prefs().GetString(clipguard::kAllowedSitesPref))
                 : std::vector<std::string>();
  }

  void AllowSite(const std::string& host) {
    const std::string site = tabs::NormalizeSite(host);
    if (!host_ || site.empty()) return;
    std::vector<std::string> sites = Sites();
    if (std::find(sites.begin(), sites.end(), site) != sites.end()) return;
    if (sites.size() >= tabs::kMaxNeverSleepSites) sites.erase(sites.begin());  // the oldest goes
    sites.push_back(site);
    host_->Prefs().Set(clipguard::kAllowedSitesPref, tabs::JoinSiteList(sites));
  }

  CefRefPtr<CefDictionaryValue> Status() const {
    CefRefPtr<CefDictionaryValue> out = CefDictionaryValue::Create();
    out->SetBool("enabled", Enabled());
    CefRefPtr<CefListValue> list = CefListValue::Create();
    for (const std::string& s : Sites()) list->SetString(list->GetSize(), s);
    out->SetList("allowedSites", list);
    return out;
  }

  // The OS watch runs while the setting is on.
  void UpdateWatch() {
    const bool want = Enabled();
    if (want && !watcher_) {
      std::weak_ptr<bool> alive = alive_;
      watcher_ = cp::AddWatcher([this, alive](const cp::Change& change) {
        auto a = alive.lock();
        if (a && *a) OnClipboardChange(change);
      });
    } else if (!want && watcher_) {
      cp::RemoveWatcher(watcher_);
      watcher_ = 0;
    }
  }

  void Skip(const char* why) {
#if VEYRA_TEST_HOOKS
    test_.skip = why;
#else
    (void)why;
#endif
  }

  void OnClipboardChange(const cp::Change& change) {
    if (!host_ || change.source != clipshare::Source::kVeyra || !Enabled()) return;
#if VEYRA_TEST_HOOKS
    ++test_.seen;
    test_ = {test_.seen, "", "", "", "", 0};
#endif
    TabInfo tab;
    if (!host_->FocusedPageTab(&tab)) return Skip("not_page_focus");
    if (!clipguard::IsWatchedPageUrl(tab.url)) return Skip("not_web_page");
    const std::string text = cp::ReadText();
    const clipguard::Verdict verdict = clipguard::Check(text);
    clipguard::GuardInput in;
    in.level = verdict.level;
    in.enabled = true;
    in.site_allowed = verdict.level == Level::kCommand && tabs::SiteListMatches(tab.url, Sites());
    const Action action = clipguard::Decide(in);
    std::string reasons;
    for (std::string_view r : verdict.reasons) reasons += (reasons.empty() ? "" : ",") + std::string(r);
#if VEYRA_TEST_HOOKS
    test_.level = clipguard::LevelName(verdict.level);
    test_.reasons = reasons;
    test_.tab_id = tab.tab_id;
    test_.action = action == Action::kClearAndWarn ? "clear_warn" : action == Action::kWarn ? "warn" : "none";
    if (in.site_allowed) test_.skip = "allowed_site";
#endif
    if (action == Action::kNothing) return;
    // Level, reason codes and tab only: never the text or the address.
    LOG(WARNING) << "clipguard: tab " << tab.tab_id << " copied a " << clipguard::LevelName(verdict.level)
                 << " command (" << reasons << ")" << (action == Action::kClearAndWarn ? ", clipboard emptied" : "");
    const std::string site = clipguard::SiteLabel(tab.url);
    const int tab_id = tab.tab_id;
    std::weak_ptr<bool> alive = alive_;
    Notice notice;
    notice.id = kNoticePrefix + std::to_string(tab_id);
    notice.text = clipguard::NoticeText(verdict.level, site, kMac);
    if (action == Action::kClearAndWarn) {
      cp::Clear();
      notice.style = NoticeStyle::kDanger;
      notice.actions.push_back({"Leave this site", [this, alive, tab_id] {
                                  auto a = alive.lock();
                                  if (a && *a && host_) host_->LeavePage(tab_id);
                                }});
      // The exact text again, written by Veyra (no new warning, never shared to other devices).
      notice.actions.push_back({"Put it back", [text] { cp::WriteText(text); }});
    } else {
      notice.style = NoticeStyle::kWarning;
      const uint64_t seq = change.seq;
      notice.actions.push_back({"Clear clipboard", [seq] {
                                  // Only while the clipboard still holds the page's copy.
                                  if (cp::CurrentSeq() == seq) cp::Clear();
                                }});
      const std::string host = tabs::SleepHostOf(tab.url);
      if (!tab.is_private && !host.empty()) {
        notice.actions.push_back({"Don't warn on this site", [this, alive, host] {
                                    auto a = alive.lock();
                                    if (a && *a) AllowSite(host);
                                  }});
      }
    }
    host_->ShowTabNotice(tab_id, notice);
  }

  FeatureHost* host_ = nullptr;
  std::shared_ptr<bool> alive_ = std::make_shared<bool>(true);
  int prefs_observer_ = 0;
  int watcher_ = 0;
#if VEYRA_TEST_HOOKS
  struct TestState {
    int seen = 0;  // copies made in Veyra while on
    std::string level;
    std::string action;
    std::string skip;
    std::string reasons;
    int tab_id = 0;
  };
  TestState test_;
#endif
};

}  // namespace

VEYRA_REGISTER_FEATURE(ClipGuardFeature);

}  // namespace veyra
