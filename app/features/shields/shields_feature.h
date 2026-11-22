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
// Cosmetic filtering: on every frame's load start (OnFrameLoadStart) the
// hide selectors for the frame's URL are injected as a constructed
// stylesheet (document.adoptedStyleSheets) with frame->ExecuteJavaScript.
// CEF has no isolated-world API, so this runs in the page's main world: the
// page can see (and remove) the stylesheet. Nothing of the internal bridge is
// exposed: the injected code is a self-contained literal.
//
// --veyra-shields-test: offline end-to-end check in a real tab (custom
// blocklist, engine rule, redirect resource, first-party policy, cosmetic
// rule, GPC header and JS, parameter stripping); logs "SHIELDSTEST RESULT
// PASS|FAIL" and quits. --veyra-shields-no-update: no automatic list update.

#pragma once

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
  void OnFrameLoadStart(const TabInfo& info, CefRefPtr<CefFrame> frame) override;

  bool AllowCommandFromPage(std::string_view page_host,
                            std::string_view cmd) const override;
  void HandleCommand(const BridgeRequest& request, BridgeCallback callback) override;

  CefRefPtr<CefResourceRequestHandler> GetResourceRequestHandler() override;

 private:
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
