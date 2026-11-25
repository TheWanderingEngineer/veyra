// The YouTube side of the ambient player (AMB-006): the user's saved
// sources, one ambient::YtChannel per source of the current mix, and the
// hidden browser that hosts their players (youtube_host.h).
//
// AmbientFeature owns the mix and the play/pause state and tells this class
// what to do (Play / SetMix / Pause / SetDuck); this class turns that into
// player commands and keeps the browser's cost in check:
//
//   - no browser exists until a source is added or played;
//   - it is muted whenever no source should be heard, shown (off screen)
//     only while a new player starts, and closed after kIdleCloseMs without
//     anything playing (its memory goes with it; a source then continues
//     from where it stopped when it is played again);
//   - the master fade (play, pause, sleep timer) and the ducking gain apply
//     to every source through one shared gain.
//
// Nothing here is stored: positions live in memory until the profile
// closes. UI thread only.
//
// Covers: AMB-006, AMB-007, AMB-008, AMB-012

#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "app/features/ambient/core/ambient_model.h"
#include "app/features/ambient/core/youtube_channel.h"
#include "app/features/ambient/youtube_host.h"
#include "app/features/feature.h"

namespace veyra {

class AmbientYoutube : public YoutubeHost::Delegate {
 public:
  // What a video is like, asked from the player itself before a source is
  // saved (no other API, no key).
  struct ProbeResult {
    ambient::YtError error = ambient::YtError::kNone;
    std::string title;
    double duration_s = 0;
    std::string thumb;  // Data URL or empty.
  };
  using ProbeDone = std::function<void(const ProbeResult&)>;

  // YouTube's players are louder than the generated sounds at the same
  // slider position (YouTube normalizes to about -14 LUFS, the sounds sit
  // near -20): the same position should sound alike.
  static constexpr float kTrim = 0.5f;
  static constexpr int kIdleCloseMs = 120 * 1000;
  static constexpr int kStartTimeoutMs = 25 * 1000;
  static constexpr int kProbeTimeoutMs = 15 * 1000;
  // A new player that has said nothing after this long is loaded once more
  // (a request that hangs on a cold connection usually works the second
  // time).
  static constexpr int kRetryMs = 6 * 1000;
  // A playing source that reports nothing for this long is started again.
  static constexpr int kStallMs = 45 * 1000;

  // |changed|: something the UI shows changed (a source's status).
  AmbientYoutube(FeatureHost* host, bool verbose, std::function<void()> changed);
  ~AmbientYoutube() override;
  // Closes the browser. Nothing is called back afterwards.
  void Shutdown();

  // The saved sources (the cache of ambient.db). Channels of sources that
  // are gone stop; changed options apply at once.
  void SetSources(std::vector<ambient::YtSource> sources);
  const std::vector<ambient::YtSource>& sources() const { return sources_; }
  const ambient::YtSource* Find(int64_t id) const;
  bool sources_loaded() const { return sources_loaded_; }

  // The ambient player starts or resumes |mix|, fading in over |fade_ms|.
  void Play(const ambient::Mix& mix, int fade_ms);
  // The mix changed (volumes, mute, solo, sources added or removed).
  // |playing|: the ambient player is playing.
  void SetMix(const ambient::Mix& mix, bool playing);
  // Fades every source out over |fade_ms|, then pauses the players.
  void Pause(int fade_ms);
  void SetDuck(float gain, int ms);
  // Moves source |source| of the mix to |seconds| (YtChannel::Seek: kept
  // inside its A-B section). Where it went, or nothing if the source is not
  // part of the mix.
  std::optional<double> Seek(int64_t source, double seconds);

  // Some source plays or is about to (false once every source of the mix
  // ended or failed).
  bool AnyWanted() const;
  // The first failed source's message ("" if none).
  std::string FirstErrorMessage() const;

  // Loads |video_id| in the player without playing it and reports what it
  // is. One answer, always (an error after kProbeTimeoutMs).
  void Probe(const std::string& video_id, ProbeDone done);

  // [{source, status, error, message, position, duration, speed, at}] for
  // the YouTube layers of |mix| (the bridge's State.youtube).
  CefRefPtr<CefListValue> StateList(const ambient::Mix& mix) const;
  // Test hooks (--veyra-ambient-yt-test).
  CefRefPtr<CefDictionaryValue> TestDict() const;
  void SetIdleCloseMs(int ms);
  // Keeps the page awake while playing too (measurements only).
  void SetKeepAwakeForTests(bool keep);

  // YoutubeHost::Delegate
  void OnYoutubeHostReady() override;
  void OnYoutubePlayerEvent(int slot, const ambient::YtEvent& event) override;
  void OnYoutubeHostLost() override;

 private:
  struct Channel {
    int slot = 0;
    std::unique_ptr<ambient::YtChannel> channel;
    bool in_mix = true;
    int64_t start_deadline = 0;  // While starting.
    int64_t retry_at = 0;        // While starting and silent: load it again then.
    int64_t last_event = 0;
  };
  struct ProbeState {
    int slot = 0;
    std::string video_id;
    ProbeResult result;
    bool ready = false;
    bool fetching = false;  // The thumbnail.
    int64_t settle_at = 0;  // After "ready": when the answer is final.
    int64_t deadline = 0;
    int64_t retry_at = 0;
    ProbeDone done;
  };

  class CallScope {
   public:
    explicit CallScope(AmbientYoutube* self);
    ~CallScope();

   private:
    AmbientYoutube* self_;
  };

  // The gain every source shares: the play/pause fade x ducking.
  float Global(int64_t now) const;
  bool EnsureHost();
  void CloseHost();
  Channel* ChannelForSlot(int slot);
  void ApplyMix(const ambient::Mix& mix, bool playing, bool restart);
  void StartChannel(Channel& c, int64_t now, bool fade);
  void Flush();
  void Tick();
  void ScheduleTick();
  void UpdateHost(int64_t now);
  void NotifyIfChanged();
  void FinishProbe(int slot, ambient::YtError error);
  void OnProbeEvent(ProbeState& probe, const ambient::YtEvent& event, int64_t now);

  FeatureHost* host_env_;
  const bool verbose_;
  std::function<void()> changed_;
  std::shared_ptr<int> alive_ = std::make_shared<int>(0);

  std::vector<ambient::YtSource> sources_;
  bool sources_loaded_ = false;

  CefRefPtr<YoutubeHost> host_;
  std::map<int64_t, Channel> channels_;  // By source id.
  std::map<int, ProbeState> probes_;     // By slot.
  int next_slot_ = 1;
  ambient::Mix mix_;
  bool playing_ = false;
  bool pausing_ = false;  // Fading out towards a pause.
  ambient::YtRamp fade_{0};
  ambient::YtRamp duck_{1};
  int tick_generation_ = 0;
  int64_t idle_since_ = 0;
  int idle_close_ms_ = kIdleCloseMs;
  bool keep_awake_for_tests_ = false;
  int host_restarts_ = 0;
  int hosts_created_ = 0;
  std::string last_signature_;
  int call_depth_ = 0;        // Inside a call of AmbientFeature (CallScope).
  bool notify_later_ = false;
  std::set<std::string> test_hosts_;  // Verbose: hosts of browsers already closed.
};

}  // namespace veyra
