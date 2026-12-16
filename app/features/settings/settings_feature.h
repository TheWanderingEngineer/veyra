// "settings" feature: the bridge behind veyra://settings/ (UI-020) on top of
// the typed prefs store (app/services/prefs/prefs.h), plus the setting it
// owns and applies live:
//   appearance.theme  "system" | "light" | "dark"   (THM-001)
//   appearance.finish "matte" | "glossy" | "frosted" | "satin" | "paper" |
//                     "aurora"                       (THM-013)
//   appearance.<finish>.<param>  0..100: each finish's adjustments
//   appearance.groupTitleSize "small" | "default" | "large" | "larger",
//   appearance.groupTitleWeight "regular" | "semibold" | "bold"  (GRP-001:
//                     tab group names in the sidebar)
//   appearance.stickyNewTab  bool, default true (VT-001: the sidebar's
//                     "New tab" row stays in view while the list scrolls)
// (search.* belongs to the search feature, docs/bridge/search.md.)
//
// Bridge (docs/bridge/settings.md):
//   settings.getAll / set / reset   sidebar, veyra://settings
//   settings.getTheme {theme, finish, params, groupTitleSize,
//                      groupTitleWeight, stickyNewTab}  sidebar, every
//                      internal page
//   settings.clearBrowsingData {cookies, cache}  veyra://settings (HIS-003;
//                      "Cookies" also clears site storage, PRIV-022)
//   event settings.changed {key, value}  after every change of any pref
//
// Validation and the engine list live in core/settings_schema.h (CEF-free).

#pragma once

#include <functional>
#include <memory>
#include <string>
#include <string_view>

#include "app/features/feature.h"

namespace veyra {

class SettingsFeature : public Feature {
 public:
  SettingsFeature();
  ~SettingsFeature() override;

  std::string_view name() const override { return "settings"; }
  void Start(FeatureHost& host) override;
  void Shutdown() override;
  bool AllowCommandFromPage(std::string_view page_host,
                            std::string_view cmd) const override;
  void HandleCommand(const BridgeRequest& request,
                     BridgeCallback callback) override;
  // Palette commands (KEY-003): open settings, switch the theme.
  std::vector<commands::CommandSpec> Commands() const override;
  bool RunCommand(std::string_view id, const TabInfo& active) override;

 private:
  void GetAll(BridgeCallback callback);
  void Set(const BridgeRequest& request, BridgeCallback callback);
  void Reset(const BridgeRequest& request, BridgeCallback callback);
  void ClearBrowsingData(const BridgeRequest& request, BridgeCallback callback);
  // The live part of a "Cookies" clear for site storage (settings_feature.cc).
  struct SiteDataResult {
    int cleared = 0;        // Sites Chromium cleared now.
    bool complete = true;   // Every store read and every site cleared.
  };
  void ClearSiteDataNow(int tab_id, const std::string& profile_dir, std::shared_ptr<SiteDataResult> result,
                        std::function<void()> done);
  // Prefs observer: applies the owned settings and broadcasts the change.
  void OnPrefChanged(const std::string& key);
  // THM-004: starts the OS accent watch once the palette follows it; on a change, pages get the new colors.
  void WatchSystemAccent();

  FeatureHost* host_ = nullptr;
  int observer_id_ = 0;
  int accent_observer_id_ = 0;  // THM-004: the OS accent watch (system_accent.h).
};

}  // namespace veyra
