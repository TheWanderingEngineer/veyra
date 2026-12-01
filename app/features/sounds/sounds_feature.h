// "sounds" feature: short, quiet UI sound effects (SFX-001..SFX-006).
//
// Off by default. When on, tab, menu, pin, drop, toggle, bookmark, download
// and error moments make a small synthesized sound (app/features/sounds/core/): no
// samples, no files, nothing on the network. Where the cues come from:
//   - tab events (Feature::OnTab*): open, close, switch, pin / unpin, mapped
//     by sounds::TabCues (a window's opening burst is silent);
//   - other features through FeatureHost::Cue (OnCue): "download" (finished),
//     "error" (a download failed), "bookmark" (added);
//   - the sidebar (sounds.play): button clicks, menus opening and closing,
//     error notices, a dragged tab or group landing ("drop"), a switch or
//     checkbox flipping ("toggle") (ui/src/lib/sounds.ts).
// Every cue then goes through sounds::Decide (on/off, volumes, private
// windows, quiet while the system is busy) and sounds::Gate (rate limits)
// before the native player (sounds::Player) renders it on its own
// low-latency output. Previews from veyra://settings/#sounds skip the
// on/off switches but not the volumes.
//
// One player per profile (PRF-001), started with the first sound and gone
// after 5 minutes of silence or when sound effects are turned off. Settings
// are the profile's prefs ("sounds.*"); a private window can play (if
// allowed) but changes nothing on disk.
//
// Bridge: docs/bridge/sounds.md. Switches:
//   --veyra-sounds-null-sink       render to a null output (silent); the
//                                  ambient player's --veyra-ambient-null-sink
//                                  silences this one too
//   --veyra-sounds-silent-device   open the real device but feed it silence
// Test commands (sounds.test*) exist only in VEYRA_TEST_HOOKS builds and
// only with one of those switches.
//
// Covers: SFX-001, SFX-002, SFX-003, SFX-004, SFX-005, SFX-006

#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "app/features/feature.h"
#include "app/features/sounds/core/sfx_gate.h"
#include "app/features/sounds/core/sfx_model.h"
#include "app/features/sounds/core/sfx_player.h"

namespace veyra {

class SoundsFeature : public Feature {
 public:
  SoundsFeature();
  ~SoundsFeature() override;

  std::string_view name() const override { return "sounds"; }
  void Start(FeatureHost& host) override;
  void Shutdown() override;

  void OnTabCreated(const TabInfo& info) override;
  void OnTabClosed(const TabInfo& info, bool window_closing) override;
  void OnTabClosing(const TabInfo& info) override;
  void OnTabActivated(const TabInfo& info) override;
  void OnTabStripChanged(int window_id, const std::vector<TabInfo>& tabs,
                         const std::vector<TabGroupInfo>& groups) override;
  void OnWindowClosed(int window_id, bool last_window) override;
  void OnCue(std::string_view cue, bool is_private) override;

  std::vector<commands::CommandSpec> Commands() const override;
  bool RunCommand(std::string_view id, const TabInfo& active) override;

  bool AllowCommandFromPage(std::string_view page_host, std::string_view cmd) const override;
  void HandleCommand(const BridgeRequest& request, BridgeCallback callback) override;

 private:
  enum class Drop { kNone, kDisabled, kEventOff, kSilent, kPrivate, kBusy, kRate, kPlayer };

  sounds::Settings ReadSettings() const;
  // A cue from anywhere: decided, rate limited, played.
  Drop Cue(sounds::Event e, bool is_private);
  // A preview (settings page, palette): only the volumes apply.
  Drop Preview(sounds::Event e, sounds::Pack pack);
  bool SystemBusy();
  void EnsurePlayer();
  void ApplyEnabled();
  void ScheduleBroadcast();
  CefRefPtr<CefDictionaryValue> SettingsDict() const;
  void HandleSetSettings(const BridgeRequest& request, BridgeCallback callback);
  bool test_hooks() const;

  FeatureHost* host_ = nullptr;
  std::shared_ptr<int> alive_ = std::make_shared<int>(0);
  int prefs_observer_ = 0;
  bool broadcast_pending_ = false;

  sounds::Settings settings_;
  sounds::Gate gate_;
  sounds::TabCues tabs_;
  std::unique_ptr<sounds::Player> player_;

  bool busy_ = false;
  int64_t busy_checked_ms_ = -100000;
  int busy_override_ = -1;  // Tests: -1 ask the system, 0 free, 1 busy.

  bool null_sink_ = false;
  bool silent_device_ = false;

  // Counters for the test hooks (never stored or logged).
  std::array<uint64_t, sounds::kEventCount> played_{};
  std::array<uint64_t, 8> dropped_{};  // By Drop.
  uint64_t previews_ = 0;
  std::string last_event_;
};

}  // namespace veyra
