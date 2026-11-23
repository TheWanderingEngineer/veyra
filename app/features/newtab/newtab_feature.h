// "newtab" feature: configuration and user shortcuts of the new tab page
// (veyra://newtab/), stored in <DataDir>/newtab.db on its own DbWorker.
//
// Bridge (docs/bridge/newtab.md):
//   newtab.getConfig / setConfig            sidebar, veyra://newtab, veyra://settings
//   newtab.listShortcuts / addShortcut / updateShortcut /
//   removeShortcut / moveShortcut           sidebar, veyra://newtab
//   newtab.getWallpaper / setWallpaper /
//   clearWallpaper                          veyra://newtab (set/clear: not
//                                           from private windows)
//   event newtab.changed {what: "config"|"shortcuts"|"wallpaper"}
// Covers: NTP-001 (local data only), NTP-003, NTP-004 (widget toggles)

#pragma once

#include <memory>
#include <string_view>

#include "app/features/feature.h"
#include "app/features/newtab/core/wallpaper.h"
#include "app/services/db/db_worker.h"

namespace veyra {

class NewtabFeature : public Feature {
 public:
  NewtabFeature();
  ~NewtabFeature() override;

  std::string_view name() const override { return "newtab"; }
  void Start(FeatureHost& host) override;
  void Shutdown() override;
  bool AllowCommandFromPage(std::string_view page_host,
                            std::string_view cmd) const override;
  void HandleCommand(const BridgeRequest& request,
                     BridgeCallback callback) override;

 private:
  void GetConfig(BridgeCallback callback);
  void SetConfig(const BridgeRequest& request, BridgeCallback callback);
  void ListShortcuts(BridgeCallback callback);
  void AddShortcut(const BridgeRequest& request, BridgeCallback callback);
  void UpdateShortcut(const BridgeRequest& request, BridgeCallback callback);
  void RemoveShortcut(const BridgeRequest& request, BridgeCallback callback);
  void MoveShortcut(const BridgeRequest& request, BridgeCallback callback);
  void GetWallpaper(BridgeCallback callback);
  void SetWallpaper(const BridgeRequest& request, BridgeCallback callback);
  void ClearWallpaper(const BridgeRequest& request, BridgeCallback callback);
  // Broadcasts newtab.changed {what} (UI thread).
  void NotifyChanged(const char* what);

  FeatureHost* host_ = nullptr;
  std::unique_ptr<db::DbWorker> worker_;
  // The image upload in progress (UI thread; one at a time, a new token
  // replaces it).
  newtab::WallpaperUpload upload_;
  // Expires at Shutdown(): replies posted back from the worker after that no
  // longer touch the feature.
  std::shared_ptr<int> alive_ = std::make_shared<int>(0);
};

}  // namespace veyra
