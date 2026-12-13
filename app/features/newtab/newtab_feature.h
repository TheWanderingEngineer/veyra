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
//   newtab.liveList / liveDownload /
//   liveRemove / livePosters / livePreview  veyra://newtab (download/remove/preview: not from private windows;
//                                           posters: nothing fetched for private windows)
//   newtab.liveFavorite                     veyra://newtab (NTP-010: a favorite clip, kept in prefs and synced)
//   event newtab.changed {what: "config"|"shortcuts"|"wallpaper"}
//   event newtab.live {item}                a live background's download state changed
//   event newtab.live {favorites}           the favorite clips changed (here, in another window or by sync)
// The background is mirrored into the synced pref "newtab.background" (core/background_sync.h); live
// backgrounds are downloaded by the process-wide LiveBackgrounds and served at veyra://livebg/ (live_scheme.h).
// Covers: NTP-001 (local data only), NTP-003, NTP-004 (widget toggles), NTP-006 (live background library), NTP-007 (only the clip in use on disk),
// NTP-008 (more layouts: config only), NTP-010 (favorite live backgrounds)

#pragma once

#include <memory>
#include <string>
#include <string_view>

#include "app/features/feature.h"
#include "app/features/newtab/core/newtab_config.h"
#include "app/features/newtab/live_backgrounds.h"
#include "app/features/newtab/core/wallpaper.h"
#include "app/services/db/db_worker.h"

namespace veyra {

class NewtabFeature : public Feature, public LiveBackgrounds::Listener {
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
  void LiveList(const BridgeRequest& request, BridgeCallback callback);
  void LiveDownload(const BridgeRequest& request, BridgeCallback callback);
  void LiveRemove(const BridgeRequest& request, BridgeCallback callback);
  void LivePosters(const BridgeRequest& request, BridgeCallback callback);
  void LivePreview(const BridgeRequest& request, BridgeCallback callback);
  void LiveFavorite(const BridgeRequest& request, BridgeCallback callback);
  void LiveApplied(const newtab::ConfigPatch& patch);
  // Favorite live backgrounds (core/live_favorites.h): the favorite ids of this profile; broadcast to new tab pages as
  // newtab.live {favorites}; both prefs written (the observer ignores the write); the synced copy merged in.
  CefRefPtr<CefListValue> FavoritesList() const;
  void BroadcastFavorites();
  void WriteFavorites(const std::string& local, const std::string& synced);
  void MergeSyncedFavorites();
  // Broadcasts newtab.changed {what} (UI thread).
  void NotifyChanged(const char* what);
  // LiveBackgrounds::Listener: broadcasts newtab.live.
  void OnLiveChanged(const std::string& id) override;

  // Background sync (core/background_sync.h). After a setConfig: sends the user's change, or adopts the account's
  // background when the switch was turned on.
  void AfterConfigSaved(const newtab::ConfigPatch& patch, const newtab::Config& before,
                        const newtab::Config& after);
  // The synced pref changed (or differs from what was last seen at start): applies it if the switch is on.
  // |adopt|: every field (the switch was just turned on).
  void ApplySyncedBackground(bool adopt);
  void WriteSyncedBackground(const std::string& json);

  FeatureHost* host_ = nullptr;
  int prefs_observer_ = 0;
  bool writing_pref_ = false;
  bool live_listening_ = false;
  std::unique_ptr<db::DbWorker> worker_;
  // The image upload in progress (UI thread; one at a time, a new token
  // replaces it).
  newtab::WallpaperUpload upload_;
  // Expires at Shutdown(): replies posted back from the worker after that no
  // longer touch the feature.
  std::shared_ptr<int> alive_ = std::make_shared<int>(0);
};

}  // namespace veyra
