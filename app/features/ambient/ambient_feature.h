// "ambient" feature: the built-in ambient sound player (AMB-001..AMB-013).
//
// One player per profile (PRF-001), independent of web pages: it keeps
// playing across tab and window switches and while tabs close, and stops
// when the profile's last window closes. Playback is native, in the browser
// process, on its own audio thread (app/features/ambient/core/player.h);
// nothing runs while stopped. The sounds are synthesized
// (app/features/ambient/core/sounds.h): no files, no network (AMB-012).
//
// Storage: player settings in the profile's prefs ("ambient.*", including
// the last mix so the footer button can resume it); mixes saved by name in
// <DataDir>/ambient.db (app/features/ambient/core/ambient_store.h). Nothing
// about when or how long anything played is stored or logged. A private
// window may play, but its changes are never written (INC-001).
//
// Auto-ducking (AMB-008): lowers (or pauses) the player while a tab plays
// audible sound (Feature::OnTabAudioChanged, TAB-005).
//
// Bridge: docs/bridge/ambient.md. Test switches:
//   --veyra-ambient-null-sink       render to a null sink (no device, silent)
//   --veyra-ambient-silent-device   open the real device but feed it silence
//   --veyra-ambient-test[=measure]  end-to-end self-test (ambient_selftest.cc;
//                                   implies the null sink unless measuring)
//
// Covers: AMB-001, AMB-002, AMB-004, AMB-007, AMB-008, AMB-010, AMB-012

#pragma once

#include <cstdint>
#include <memory>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "app/features/ambient/core/ambient_model.h"
#include "app/features/ambient/core/ambient_store.h"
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

  FeatureHost* host_ = nullptr;
  std::unique_ptr<db::DbWorker> worker_;
  std::unique_ptr<ambient::Player> player_;
  std::shared_ptr<int> alive_ = std::make_shared<int>(0);
  int prefs_observer_ = 0;

  ambient::Mix current_mix_;
  std::string current_source_;  // "preset:<id>", "mix:<id>", "custom" or "".
  std::string current_name_;
  bool playing_ = false;        // Playing or fading in (the user's intent).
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
};

}  // namespace veyra
