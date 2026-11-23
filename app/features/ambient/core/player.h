// The ambient player engine (AMB-001, AMB-007, AMB-010): one dedicated audio
// thread that owns the output (app/features/ambient/core/audio_sink.h) and
// the mixer (mixer.h), started on play and gone after stop:
//
//   - stopped: no thread, no device, no mixer, no buffers (zero cost);
//   - Play(): starts the thread, which opens the device and fades in;
//   - Stop(): fades out; when silent the thread closes the device and ends
//     by itself, then calls the "ended" callback (the owner joins it with
//     Reap() on its own thread);
//   - a lost device (unplugged, default device changed) is opened again on
//     the new default device, keeping the mix and fades.
//
// Control calls come from one owner thread (the CEF UI thread) and only set
// targets under a short lock; the audio thread picks them up between
// blocks. Block-based DSP, ~25 wake-ups per second.
// CEF-free, unit tested with the null sink (tests/unit/ambient_player_test.cc).
//
// Covers: AMB-001, AMB-007, AMB-010

#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

#include "app/features/ambient/core/ambient_model.h"
#include "app/features/ambient/core/audio_sink.h"

namespace veyra::ambient {

class Player {
 public:
  using SinkFactory = std::function<std::unique_ptr<Sink>()>;
  enum class EndReason {
    kFadedOut,     // Stop() finished.
    kDeviceError,  // The device could not be opened (again); see error().
  };
  // Audio thread: the thread ended by itself. Post to the owner's thread
  // and call Reap() there.
  using EndedCallback = std::function<void(EndReason)>;

  explicit Player(SinkFactory factory);
  // Stops at once (no fade) and joins the thread.
  ~Player();
  Player(const Player&) = delete;
  Player& operator=(const Player&) = delete;

  void SetEndedCallback(EndedCallback callback) { ended_ = std::move(callback); }

  // Plays |mix| and fades in to full over |fade_ms| (from where a running
  // fade is). Starts the audio thread if it is not running; cancels a
  // pending Stop().
  void Play(const Mix& mix, int fade_ms);
  // Changes the mix while playing (volumes glide).
  void SetMix(const Mix& mix);
  // Ducking gain (AMB-008), kept across Play/Stop.
  void SetDuck(float gain, int ms);
  // Fades out over |fade_ms|, then the thread releases the device and ends.
  void Stop(int fade_ms);
  // Ends at once (no fade) and joins. Idempotent.
  void StopNow();
  // Joins a thread that ended by itself. True if one was joined.
  bool Reap();

  // A thread exists and has not decided to end (playing or fading out).
  bool running() const;
  // Playing or fading in (not fading out to stop).
  bool playing() const;

  struct Stats {
    bool thread_alive = false;
    bool device_open = false;   // A real device (not the null sink).
    bool sink_open = false;     // Any sink, null sink included.
    int sample_rate = 0;
    uint64_t frames = 0;        // Frames rendered since the thread started.
    float peak = 0;             // Since the last ResetPeak().
    uint64_t non_finite = 0;
    uint64_t underruns = 0;
    float fade_gain = 0;
    float duck_gain = 1;
    int layers = 0;
    int device_reopens = 0;
    double cpu_seconds = 0;     // CPU time of the audio thread (last run).
  };
  Stats stats() const;
  void ResetPeak() { reset_peak_.store(true); }
  // The last device error (empty if none).
  std::string error() const;

 private:
  void Run();
  void Wake();

  SinkFactory factory_;
  EndedCallback ended_;
  std::thread thread_;

  // Shared with the audio thread, under mutex_.
  mutable std::mutex mutex_;
  Mix mix_;
  uint64_t mix_version_ = 0;
  float duck_target_ = 1;
  int duck_ms_ = 0;
  uint64_t duck_version_ = 0;
  float fade_target_ = 0;
  int fade_ms_ = 0;
  uint64_t fade_version_ = 0;
  bool stop_when_silent_ = false;
  bool exit_now_ = false;
  bool ending_ = false;  // The thread decided to end (set by it).
  Sink* sink_ = nullptr;  // While the thread has one (for Wake()).
  std::string error_;

  // Written by the audio thread, read by stats().
  std::atomic<bool> thread_alive_{false};
  std::atomic<bool> device_open_{false};
  std::atomic<bool> sink_open_{false};
  std::atomic<int> sample_rate_{0};
  std::atomic<uint64_t> frames_{0};
  std::atomic<float> peak_{0};
  std::atomic<uint64_t> non_finite_{0};
  std::atomic<uint64_t> underruns_{0};
  std::atomic<float> fade_gain_{0};
  std::atomic<float> duck_gain_{1};
  std::atomic<int> layers_{0};
  std::atomic<int> reopens_{0};
  std::atomic<double> cpu_seconds_{0};
  std::atomic<bool> reset_peak_{false};
};

}  // namespace veyra::ambient
