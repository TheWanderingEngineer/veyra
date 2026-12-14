// "shields" feature: built-in ad/tracker blocking (SHLD-001..SHLD-005,
// SHLD-011, PRIV-011, PRIV-012, PRIV-013, PRIV-017, INC-007). Bridge:
// docs/bridge/shields.md. Engine and list management: the process-wide
// ShieldsService (app/services/shields/), shared by every profile.
//
// Per instance (= per profile, once features are per-profile):
//   - prefs (host.Prefs()): shields.level ("off" | "standard" | "aggressive",
//     default "standard"), shields.stripTrackingParams (true), shields.gpc
//     (true);
//   - <DataDir>/shields.db: allowlist (sites with Shields off), blocklist
//     (hosts always blocked), per-site levels;
//   - a private-window overlay of those (memory only, dropped with the last
//     private tab; INC-001), copied from the normal settings on the first
//     per-site change made in a private window;
//   - the CefResourceRequestHandler of the profile's windows
//     (request_handler.h) and per-tab blocked counters (never stored).
//
// Shields v2 (SHLD-006, SHLD-007; shields_renderer.h has the renderer side):
//   - every tab is created with extra_info (AddTabExtraInfo) holding the
//     policy (levels, site lists, the profile's custom +js rules) and the
//     zstd-packed scriptlet rules of the lists. CEF hands it to the renderer
//     before the first document, so scriptlets run in OnContextCreated: in
//     the page's main world, before any page script, in every frame;
//   - the renderer then installs the content agent (rust/js/agent.js). Its
//     "hello" carries the generations of the data the renderer used; stale
//     renderers get the current policy and scriptlets (process messages),
//     and a frame that ran with a wrong on/off decision is loaded once more;
//   - the agent receives the cosmetic data for its URL (hide selectors,
//     procedural filters as JSON), reports new classes and ids (generic
//     ##.class / ###id rules, answered with "hide") and runs the element
//     picker (rust/js/picker.js) the user starts from the page menu or the
//     Shields panel. Picked elements become "<site>##<selector>" rules in
//     shields.pickerRules; shields.customRules holds the user's own rules.
//     Both prefs sync with the settings (shields. prefix).
// CEF has no isolated-world API: the agent runs in the main world, with its
// built-ins captured before page scripts run; it exposes nothing to the page
// and only sends JSON messages the browser checks field by field.
//
// Pop-up guard (SEC-023, core/popup_guard.h): BlockPopup decides every new
// tab a page asks for, with the content agent's click and window.open
// reports; tab-unders are cancelled by the request handler. Blocked pop-ups
// count in the tab's Shields counter (TabShields.popups); "Allow on this
// site" stores the site in the pref shields.popupAllow (synced).
//
// Fingerprint protection (PRIV-018, fingerprint_renderer.h): pref
// shields.fingerprinting ("standard" | "off", default "standard") and the sites
// excepted from it, shields.fingerprintAllow (one site key per line); both
// sync. Each instance makes a random session key at start (and one for its
// private windows, new after the last private tab closes); the renderer
// seeds its noise with the key and the top-level site. The key, the setting
// and the exceptions travel with the renderer policy.
//
// User-added filter lists (SHLD-002): shields.addList / removeList /
// refreshList; the lists are process-wide like the built-in ones
// (ShieldsService), mirrored into the pref shields.userLists (JSON
// [{url, enabled}], synced): a change of that pref coming from sync adds,
// removes or switches lists.
//
// --veyra-shields-test: offline end-to-end check in a real tab (custom
// blocklist, engine rule, redirect resource, first-party policy, cosmetic
// rule, GPC header and JS, parameter stripping); logs "SHIELDSTEST RESULT
// PASS|FAIL" and quits. --veyra-shields-no-update: no automatic list update.
// --veyra-test-shields-rules=<file>: extra standard-engine rules (tests).

#pragma once

#include <map>
#include <memory>
#include <set>
#include <string>
#include <string_view>

#include "app/features/feature.h"
#include "app/features/shields/core/popup_guard.h"
#include "app/features/shields/core/site_policy.h"
#include "app/features/shields/request_handler.h"
#include "app/features/shields/shields_state.h"
#include "app/services/db/db_worker.h"

namespace veyra {

class ShieldsFeature : public Feature {
 public:
  ShieldsFeature();
  ~ShieldsFeature() override;

  std::string_view name() const override { return "shields"; }
  void Start(FeatureHost& host) override;
  void Shutdown() override;

  void OnTabCreated(const TabInfo& info) override;
  void OnTabClosed(const TabInfo& info, bool window_closing) override;
  void OnTabActivated(const TabInfo& info) override;
  void OnTabNavigated(const TabInfo& info, NavigationKind kind) override;
  void OnTabTitleChanged(const TabInfo& info) override;
  bool OnFrameMessage(const TabInfo& info, CefRefPtr<CefFrame> frame,
                      CefRefPtr<CefProcessMessage> message) override;
  void AddTabExtraInfo(bool is_private, CefRefPtr<CefDictionaryValue> extra_info) override;
  // Tabs wait for the standard engine (its scriptlet rules go into their
  // extra_info; a fresh profile compiles it at its first start).
  bool ReadyForTabCreation() const override;
  void PageContextItems(const TabInfo& tab, const std::string& link_url,
                        std::vector<PageMenuItem>* items) override;

  bool AllowCommandFromPage(std::string_view page_host,
                            std::string_view cmd) const override;
  void HandleCommand(const BridgeRequest& request, BridgeCallback callback) override;

  CefRefPtr<CefResourceRequestHandler> GetResourceRequestHandler() override;
  bool BlockPopup(const TabInfo& opener, CefRefPtr<CefFrame> frame, const std::string& url,
                  bool user_gesture, std::string* open_instead) override;

 private:
  // ---- v2: renderer data, content agent, picker, custom rules ----
  struct PickerSession {
    std::string frame_id;
    std::string site;
    int64_t started = 0;
  };
  CefRefPtr<CefDictionaryValue> RendererPolicy(bool is_private) const;
  void PushPolicy();
  void PushPayloadIfStale(CefRefPtr<CefFrame> frame, double renderer_gen);
  void SendToAgent(CefRefPtr<CefFrame> frame, const std::string& json);
  void OnAgentHello(const TabInfo& info, CefRefPtr<CefFrame> frame, bool off,
                    double payload_gen, double policy_gen, const std::string& custom_hash,
                    bool fingerprint);
  void OnAgentIds(const TabInfo& info, CefRefPtr<CefFrame> frame,
                  CefRefPtr<CefDictionaryValue> m);
  void OnPick(const TabInfo& info, CefRefPtr<CefFrame> frame, CefRefPtr<CefDictionaryValue> m);
  shields::Level FrameLevel(const TabInfo& info, CefRefPtr<CefFrame> frame) const;
  bool StartPicker(const TabInfo& tab);
  void RebuildCustom();
  CefRefPtr<CefDictionaryValue> RulesDict() const;
  void SetCustomRules(const BridgeRequest& request, BridgeCallback callback);
  void RemovePickerRule(const BridgeRequest& request, BridgeCallback callback);
  // Removes one picker rule and shows the element again in open tabs.
  bool RemovePickerRuleText(const std::string& rule);

  // ---- pop-up guard (SEC-023) ----
  void OnAgentClick(const TabInfo& info, CefRefPtr<CefFrame> frame, CefRefPtr<CefDictionaryValue> m);
  void OnAgentOpen(const TabInfo& info, CefRefPtr<CefFrame> frame, CefRefPtr<CefDictionaryValue> m);
  void OnUndoPick(const TabInfo& info, CefRefPtr<CefFrame> frame, CefRefPtr<CefDictionaryValue> m);
  void SetPopups(const BridgeRequest& request, BridgeCallback callback);
  // ---- fingerprint protection (PRIV-018) ----
  void SetFingerprint(const BridgeRequest& request, BridgeCallback callback);
  bool FingerprintFor(const std::string& site_key, bool is_private) const;
  std::string fp_key_;          // Session key (hex), normal windows.
  std::string fp_private_key_;  // Private windows.
  struct PopupLogEntry {
    int tab_id = 0;
    std::string url;
    std::string reason;
    bool blocked = false;
  };
  std::map<int, shields::PopupGuard> popup_guards_;  // By browser id.
  std::vector<PopupLogEntry> popup_log_;             // The last 50 decisions (tests).
  std::map<int, std::pair<std::string, int64_t>> recent_picks_;  // browser -> (rule, time)

  // ---- user-added lists (SHLD-002) ----
  void AddList(const BridgeRequest& request, BridgeCallback callback);
  std::string UserListsJson() const;
  void MirrorUserListsToPref();
  void ApplyUserListsPref();
  std::string user_lists_written_;  // The pref value this instance wrote last.
  bool allow_http_lists_ = false;   // Test builds: --veyra-test-shields-http-lists.

  std::map<int, CefRefPtr<CefBrowser>> browsers_;  // Tabs whose frames talked to us.
  std::map<int, PickerSession> pickers_;           // By browser id.
  std::map<std::string, int64_t> self_reloads_;    // Loop guard (frame id -> time).
  double policy_gen_ = 1;
  std::shared_ptr<const shields::Engine> custom_engine_;
  std::shared_ptr<const shields::Engine> custom_allow_engine_;
  std::shared_ptr<const shields::Engine> custom_popup_engine_;
  std::string custom_scriptlets_;
  std::string last_perf_;  // Test runs: the agent's last timing report.

  void Track(const TabInfo& info);
  void RebuildPolicy();
  void SaveSites();
  void FlushCounts();
  void BroadcastTab(const TabInfo& info);
  void BroadcastAllTabs();
  void BroadcastSettings();
  CefRefPtr<CefDictionaryValue> TabDict(const TabInfo& info) const;
  CefRefPtr<CefDictionaryValue> SettingsDict() const;
  bool ResolveTab(const BridgeRequest& request, TabInfo* out) const;
  shields::SiteSettings& EditableSites(bool is_private);

  void SetSite(const BridgeRequest& request, BridgeCallback callback);
  void SetSettings(const BridgeRequest& request, BridgeCallback callback);
  void SetSiteList(const BridgeRequest& request, BridgeCallback callback);
  void Import(const BridgeRequest& request, BridgeCallback callback);
  std::string ExportText() const;

  void TestStep(int attempt);
  void FinishTest(const TabInfo& info);

  FeatureHost* host_ = nullptr;
  std::shared_ptr<bool> alive_;
  std::shared_ptr<ShieldsState> state_;
  CefRefPtr<ShieldsRequestHandler> handler_;
  std::unique_ptr<db::DbWorker> worker_;
  shields::SiteSettings sites_;
  std::unique_ptr<shields::SiteSettings> private_sites_;
  std::set<int> private_tabs_;
  int prefs_observer_ = 0;
  int service_observer_ = 0;
  bool persist_ = true;
  bool test_mode_ = false;
  bool test_done_ = false;
};

}  // namespace veyra
