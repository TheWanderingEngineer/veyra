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
  void PageContextItems(const TabInfo& tab, const std::string& link_url,
                        std::vector<PageMenuItem>* items) override;

  bool AllowCommandFromPage(std::string_view page_host,
                            std::string_view cmd) const override;
  void HandleCommand(const BridgeRequest& request, BridgeCallback callback) override;

  CefRefPtr<CefResourceRequestHandler> GetResourceRequestHandler() override;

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
                    double payload_gen, double policy_gen, const std::string& custom_hash);
  void OnAgentIds(const TabInfo& info, CefRefPtr<CefFrame> frame,
                  CefRefPtr<CefDictionaryValue> m);
  void OnPick(const TabInfo& info, CefRefPtr<CefFrame> frame, CefRefPtr<CefDictionaryValue> m);
  shields::Level FrameLevel(const TabInfo& info, CefRefPtr<CefFrame> frame) const;
  bool StartPicker(const TabInfo& tab);
  void RebuildCustom();
  CefRefPtr<CefDictionaryValue> RulesDict() const;
  void SetCustomRules(const BridgeRequest& request, BridgeCallback callback);
  void RemovePickerRule(const BridgeRequest& request, BridgeCallback callback);

  std::map<int, CefRefPtr<CefBrowser>> browsers_;  // Tabs whose frames talked to us.
  std::map<int, PickerSession> pickers_;           // By browser id.
  std::map<std::string, int64_t> self_reloads_;    // Loop guard (frame id -> time).
  double policy_gen_ = 1;
  std::shared_ptr<const shields::Engine> custom_engine_;
  std::shared_ptr<const shields::Engine> custom_allow_engine_;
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
