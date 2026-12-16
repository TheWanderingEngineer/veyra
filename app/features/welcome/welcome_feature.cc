// "welcome" feature (ONB-001): the first-run welcome page, veyra://welcome/ (ui/src/pages/welcome). Shown once, in
// the first window of a brand-new profile (the prefs database did not exist yet: Prefs::WasNew), never for a
// profile that existed before (an update to this version included), never in private windows. Every step can be
// skipped; finishing or skipping marks it done. Settings → About reopens it (welcome.open).
//
// Pref welcome.state: "" (not decided yet) → "pending" (a new profile) or "existing" (decided once, at the first
// start of this version) → "shown" (opened once) → "done" (finished or skipped).
//
// Bridge (page host "welcome" only, docs/bridge/welcome.md):
//   welcome.state {}               -> {theme, palette, shields, dns: {mode, provider}, mac}
//   welcome.set {key, value}       -> {ok}   key: "theme" (system|light|dark), "palette" (a palette string,
//                                            THM-014), "shields" (standard|aggressive)
//   welcome.done {}                -> {ok}   (and the tab shows the new tab page)
//   welcome.openSettings {section} -> {ok}   opens veyra://settings/#<section> in a new tab (a few sections)
// Settings page: welcome.open {} (Settings → About, "Show the welcome tour again").
// The welcome page also runs import.* (app/features/import).
//
// Test builds: the page opens only with --veyra-welcome-test (other suites start fresh profiles too);
// --veyra-welcome-test=force opens it whatever the state.

#include <string>

#include "app/features/feature.h"
#include "app/features/import/feature_call.h"
#include "app/services/prefs/prefs.h"
#include "include/cef_command_line.h"
#include "include/wrapper/cef_helpers.h"
#include "veyra_build_config.h"

namespace veyra {
namespace {

constexpr char kStatePref[] = "welcome.state";
constexpr char kUrl[] = "veyra://welcome/";
constexpr char kNewTabUrl[] = "veyra://newtab/";
constexpr char kHost[] = "welcome";

class WelcomeFeature : public Feature {
 public:
  std::string_view name() const override { return "welcome"; }

  void Start(FeatureHost& host) override {
    host_ = &host;
    prefs::Prefs& prefs = host.Prefs();
    prefs.Register(kStatePref, std::string());
    allowed_ = true;
#if VEYRA_TEST_HOOKS
    CefRefPtr<CefCommandLine> cl = CefCommandLine::GetGlobalCommandLine();
    allowed_ = cl->HasSwitch("veyra-welcome-test");
    if (allowed_ && cl->GetSwitchValue("veyra-welcome-test").ToString() == "force") prefs.Set(kStatePref, std::string("pending"));
#endif
    // Test builds without the switch decide nothing (the profile then looks like one from before this version).
    if (allowed_ && prefs.GetString(kStatePref).empty()) {
      prefs.Set(kStatePref, std::string(prefs.WasNew() ? "pending" : "existing"));
    }
  }

  void Shutdown() override { host_ = nullptr; }

  void OnSidebarReady(int window_id) override {
    if (!host_ || !allowed_ || host_->Prefs().GetString(kStatePref) != "pending") return;
    const TabInfo* active = nullptr;
    std::vector<TabInfo> tabs = host_->AllTabs();
    for (const TabInfo& t : tabs) {
      if (t.window_id != window_id) continue;
      if (t.is_private) return;  // Never in a private window: the next normal window shows it.
      if (t.active) active = &t;
    }
    host_->Prefs().Set(kStatePref, std::string("shown"));
    // The start page of a new window becomes the welcome page; anything the user opened stays.
    if (active && (active->url.empty() || active->url.rfind(kNewTabUrl, 0) == 0) && host_->NavigateTab(active->tab_id, kUrl)) {
      return;
    }
    host_->OpenTabInWindow(window_id, kUrl, /*activate=*/true);
  }

  std::vector<commands::CommandSpec> Commands() const override {
    return {{.id = "welcome.open",
             .title = "Show the welcome tour",
             .category = "Help",
             .keywords = "welcome tour onboarding first run getting started tips import theme"}};
  }

  bool RunCommand(std::string_view id, const TabInfo& active) override {
    if (id != "welcome.open" || !host_) return false;
    host_->OpenUrl(kUrl, OpenDisposition::kForegroundTab, active.tab_id);
    return true;
  }

  bool AllowCommandFromPage(std::string_view page_host, std::string_view cmd) const override {
    if (page_host == kHost) return cmd != "welcome.open";
    return page_host == "settings" && cmd == "welcome.open";
  }

  void HandleCommand(const BridgeRequest& request, BridgeCallback callback) override {
    if (!host_) return ReplyError(callback, 503, "shutting down");
    const std::string& cmd = request.cmd;
    if (request.is_private && cmd != "welcome.open") return ReplyError(callback, 403, "not in private windows");
    if (cmd == "welcome.open") {
      host_->OpenUrl(kUrl, OpenDisposition::kForegroundTab, request.tab_id);
      return ReplyOk(callback);
    }
    if (cmd == "welcome.state") return State(callback);
    if (cmd == "welcome.set") return Set(request, callback);
    if (cmd == "welcome.done") {
      host_->Prefs().Set(kStatePref, std::string("done"));
      // The tab goes on to the new tab page (a page cannot navigate itself to another internal page).
      if (request.tab_id) host_->NavigateTab(request.tab_id, kNewTabUrl);
      return ReplyOk(callback);
    }
    if (cmd == "welcome.openSettings") {
      const std::string section =
          request.args->GetType("section") == VTYPE_STRING ? request.args->GetString("section").ToString() : "";
      if (section != "sync" && section != "shields" && section != "privacy" && section != "appearance" &&
          section != "import" && section != "passwords") {
        return ReplyError(callback, 400, "section: not one the welcome page opens");
      }
      host_->OpenUrl("veyra://settings/#" + section, OpenDisposition::kForegroundTab, request.tab_id);
      return ReplyOk(callback);
    }
    ReplyError(callback, 404, "unknown command");
  }

 private:
  void State(BridgeCallback callback) {
    CefRefPtr<CefDictionaryValue> out = CefDictionaryValue::Create();
    prefs::Prefs& prefs = host_->Prefs();
    out->SetString("theme", prefs.GetString("appearance.theme"));
    out->SetString("palette", prefs.GetString("appearance.palette"));
#if defined(OS_MAC)
    out->SetBool("mac", true);
#else
    out->SetBool("mac", false);
#endif
    // Shields and secure DNS as their own settings report them (nothing is guessed here).
    CallFeature(*host_, "shields.getSettings", nullptr, [this, out, callback](FeatureReply shields) {
      if (shields.ok && shields.value && shields.value->GetType() == VTYPE_DICTIONARY) {
        out->SetString("shields", shields.value->GetDictionary()->GetString("level"));
      }
      if (!host_) return ReplyDictionary(callback, out);
      CallFeature(*host_, "privacy.getSettings", nullptr, [out, callback](FeatureReply privacy) {
        if (privacy.ok && privacy.value && privacy.value->GetType() == VTYPE_DICTIONARY) {
          CefRefPtr<CefDictionaryValue> p = privacy.value->GetDictionary();
          if (p->GetType("dns") == VTYPE_DICTIONARY) {
            CefRefPtr<CefDictionaryValue> dns = p->GetDictionary("dns");
            CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
            d->SetString("mode", dns->GetString("mode"));
            d->SetString("provider", dns->GetString("providerName"));
            out->SetDictionary("dns", d);
          }
        }
        ReplyDictionary(callback, out);
      });
    });
  }

  void Set(const BridgeRequest& request, BridgeCallback callback) {
    const CefRefPtr<CefDictionaryValue>& args = request.args;
    if (args->GetType("key") != VTYPE_STRING || args->GetType("value") != VTYPE_STRING) {
      return ReplyError(callback, 400, "key and value: expected strings");
    }
    const std::string key = args->GetString("key").ToString();
    const std::string value = args->GetString("value").ToString();
    std::string cmd;
    CefRefPtr<CefDictionaryValue> forward = CefDictionaryValue::Create();
    if (key == "theme" || key == "palette") {
      // The settings feature validates the value (and broadcasts the change to every window and page).
      cmd = "settings.set";
      forward->SetString("key", key == "theme" ? "appearance.theme" : "appearance.palette");
      forward->SetString("value", value);
    } else if (key == "shields" && (value == "standard" || value == "aggressive")) {
      cmd = "shields.setSettings";
      forward->SetString("level", value);
    } else {
      return ReplyError(callback, 400, "not a setting the welcome page changes");
    }
    CallFeature(*host_, cmd, forward, [callback](FeatureReply r) {
      if (r.ok) return ReplyOk(callback);
      ReplyError(callback, r.code ? r.code : 500, r.error);
    });
  }

  FeatureHost* host_ = nullptr;
  bool allowed_ = true;
};

}  // namespace

VEYRA_REGISTER_FEATURE(WelcomeFeature);

}  // namespace veyra
