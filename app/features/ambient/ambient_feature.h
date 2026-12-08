// "ambient" feature: the built-in ambient sound player (AMB-001..AMB-013).
//
// One player per profile (PRF-001), independent of web pages: it keeps
// playing across tab and window switches and while tabs close, and stops
// when the profile's last window closes. Playback is native, in the browser
// process, on its own audio thread (app/features/ambient/core/player.h);
// nothing runs while stopped. The sounds are synthesized
// (app/features/ambient/core/sounds.h): no files, no network (AMB-012).
//
// Custom sources (AMB-006): a mix may also hold YouTube videos the user
// added by link. Those are not native: each plays in YouTube's own embedded
// player inside a hidden browser (ambient_youtube.h, youtube_host.h), which
// exists only while such a source is added or played and is the one part
// of this feature that uses the network.
//
// Storage: player settings in the profile's prefs ("ambient.*", including
// the last mix so the footer button can resume it); mixes saved by name and
// the YouTube sources in <DataDir>/ambient.db (app/features/ambient/core/ambient_store.h). Nothing
// about when or how long anything played is stored or logged. A private
// window may play, but its changes are never written (INC-001).
//
// Auto-ducking (AMB-008): lowers (or pauses) the player while a tab plays
// audible sound (Feature::OnTabAudioChanged, TAB-005).
//
// Bridge: docs/bridge/ambient.md. Test switches (test builds only, VEYRA_TEST_HOOKS):
//   --veyra-ambient-null-sink       render to a null sink (no device, silent)
//   --veyra-ambient-silent-device   open the real device but feed it silence
//   --veyra-ambient-test[=measure]  end-to-end self-test (ambient_selftest.cc;
//                                   implies the null sink unless measuring)
//   --veyra-ambient-yt-test[=<url>] the YouTube sources end to end, needs the
//                                   network (ambient_youtube_selftest.cc)
//
// Sync (AMB-011): the saved mixes, the YouTube sources and the default mix
// sync end-to-end encrypted through the "ambient" collection
// (app/features/sync/collections/core/ambient_sync.h); this feature gives the
// adapter its DB thread and refreshes the library after sync changed it.
//
// Covers: AMB-001, AMB-002, AMB-004, AMB-006, AMB-007, AMB-008, AMB-010, AMB-011, AMB-012

#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "app/features/ambient/core/ambient_model.h"
#include "app/features/ambient/core/ambient_store.h"
#include "app/features/ambient/core/ambient_sync_access.h"
#include "app/features/ambient/ambient_youtube.h"
#include "app/features/ambient/core/player.h"
#include "app/features/feature.h"
#include "app/services/db/db_worker.h"

namespace veyra {

class AmbientFeature : public Feature {
 public:
  AmbientFeature();
  ~AmbientFeature() override;

  std::string_view name() const override { return "ambient"; }
  void Start(FeatureHost& host) override;
  void Shutdown() override;

  void OnTabClosed(const TabInfo& info, bool window_closing) override;
  void OnTabAudioChanged(const TabInfo& info) override;

  std::vector<commands::CommandSpec> Commands() const override;
  bool RunCommand(std::string_view id, const TabInfo& active) override;

  bool AllowCommandFromPage(std::string_view page_host, std::string_view cmd) const override;
  void HandleCommand(const BridgeRequest& request, BridgeCallback callback) override;

 private:
  friend class AmbientSelfTest;
  friend class AmbientYoutubeSelfTest;

  enum class PausedBy { kNone, kUser, kDucking, kTimer, kError };

  ambient::Settings ReadSettings() const;
  void ApplyDuckAction(ambient::Ducker::Action action);
  void RecomputeOtherAudio();

  // Player control. |user|: a person asked (clears ducking's pause).
  // |persist|: false for private windows (nothing written, INC-001).
  void Play(const ambient::Mix& mix, std::string source, std::string name, bool user,
            bool persist = true);
  void Pause(PausedBy why, int fade_ms);
  void Toggle();
  void SetCurrentMix(const ambient::Mix& mix, std::string source, std::string name,
                     bool persist);
  void OnPlayerEnded(ambient::Player::EndReason reason);
  void EnsurePlayer();
  // Starts, updates or stops the native player for the generated sounds
  // that are heard now (none while a YouTube source is solo).
  void SyncNativePlayer(int fade_in_ms);
  // A YouTube source changed state: broadcast, and stop if nothing is left
  // to hear (every source ended or failed and no sound is layered).
  void OnYoutubeChanged();
  // |mix| without YouTube layers whose source no longer exists.
  ambient::Mix KnownSources(const ambient::Mix& mix) const;
  // The mix the footer button plays: the current one, the last one, or the
  // default mix.
  void ResolveResumeMix(ambient::Mix* mix, std::string* source, std::string* name) const;
  bool ResolveDefaultMix(const std::string& value, ambient::Mix* mix, std::string* source,
                         std::string* name) const;

  // Sleep timer (AMB-007).
  void SetTimer(int64_t duration_ms);
  void OnTimerFade(int generation);

  // Bridge replies / events.
  CefRefPtr<CefDictionaryValue> StateDict() const;
  CefRefPtr<CefDictionaryValue> SettingsDict() const;
  CefRefPtr<CefDictionaryValue> LibraryDict() const;
  CefRefPtr<CefListValue> MixesList() const;
  void BroadcastState();
  void LoadMixes();

  void HandleSetSettings(const BridgeRequest& request, BridgeCallback callback);
  void HandleSaveMix(const BridgeRequest& request, BridgeCallback callback);
  void HandleRenameMix(const BridgeRequest& request, BridgeCallback callback);
  void HandleDeleteMix(const BridgeRequest& request, BridgeCallback callback);
  void HandleAddYoutube(const BridgeRequest& request, BridgeCallback callback);
  void HandleUpdateYoutube(const BridgeRequest& request, BridgeCallback callback);
  void HandleDeleteYoutube(const BridgeRequest& request, BridgeCallback callback);
  // The cache of the saved sources changed: tell the players and the UI.
  void OnSourcesChanged(std::vector<ambient::YtSource> sources);

  // Sync of the mixes (AMB-011, app/features/sync/collections/core/ambient_sync.h).
  class SyncAccess;
  friend class SyncAccess;
  // A mix, a source or the default mix changed here: the sync adapter looks.
  void NotifySyncChange();
  // Sync changed ambient.db (|library|) and / or the default mix (local form).
  void OnSyncChanged(bool library, const std::optional<std::string>& default_mix);

  FeatureHost* host_ = nullptr;
  std::unique_ptr<ambient::AmbientSyncAccess> sync_access_;
  std::string sync_data_dir_;
  std::function<void()> sync_observer_;
  bool applying_sync_ = false;  // a pref change made by sync (not a local change)
  std::unique_ptr<db::DbWorker> worker_;
  std::unique_ptr<ambient::Player> player_;
  std::unique_ptr<AmbientYoutube> youtube_;
  std::shared_ptr<int> alive_ = std::make_shared<int>(0);
  int prefs_observer_ = 0;

  ambient::Mix current_mix_;
  std::string current_source_;  // "preset:<id>", "mix:<id>", "custom" or "".
  std::string current_name_;
  bool playing_ = false;        // Playing or fading in (the user's intent).
  // YouTube sources contact YouTube: their players start only after the
  // user pressed play (or turned such a source on) in this session, never
  // from "play when Veyra starts" or a restored mix alone.
  bool youtube_armed_ = false;
  PausedBy paused_by_ = PausedBy::kNone;
  std::string error_;

  ambient::Ducker ducker_;
  std::set<int> audible_tabs_;  // Tabs playing audible, unmuted sound.

  int64_t timer_end_ms_ = 0;    // Monotonic; 0: no timer.
  int64_t timer_end_wall_ms_ = 0;
  int timer_minutes_ = 0;
  int timer_generation_ = 0;

  std::vector<ambient::SavedMix> mixes_;  // Cache of ambient.db.
  bool mixes_loaded_ = false;

  bool null_sink_ = false;
  bool silent_device_ = false;
  bool test_mode_ = false;
  bool youtube_test_ = false;
};

}  // namespace veyra
