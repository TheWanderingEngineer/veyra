// The UI sound player (SFX-004): one audio thread that owns the output
// (sfx_output.h) and the synthesizer (sfx_synth.h).
//
//   - no thread, no device until the first sound (or Warm());
//   - Play() queues a trigger (a short lock, never blocks on audio) and wakes
//     the thread, which renders it into the very next buffer: a stopped
//     stream is filled and started at once, a running one is topped up
//     without waiting for the device's next period;
//   - the stream runs only while a voice sounds (+80 ms of silence), then
//     stops: no wake-ups while idle;
//   - after |idle_close_ms| without a sound the thread releases the device
//     and ends (zero cost); a lost device or a new default output is opened
//     again on the next sound;
//   - an output that cannot open is retried at most every 5 s.
//
// Control calls come from one owner thread (the CEF UI thread). CEF-free,
// unit tested with the null output (tests/unit/sounds_player_test.cc).
//
// Covers: SFX-004

#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

#include "app/features/sounds/core/sfx_model.h"
#include "app/features/sounds/core/sfx_output.h"

namespace veyra::sounds {

class Player {
 public:
  using OutputFactory = std::function<std::unique_ptr<Output>()>;
  static constexpr int kDefaultIdleCloseMs = 5 * 60 * 1000;
  static constexpr int kQueueSize = 16;

  explicit Player(OutputFactory factory);
  // Ends at once and joins the thread.
  ~Player();
  Player(const Player&) = delete;
  Player& operator=(const Player&) = delete;

  // Plays |e| in |pack| at linear |gain| (0..1). Starts the thread if needed.
  // False if dropped (queue full, or the output failed less than 5 s ago).
  bool Play(Event e, Pack pack, float gain);
  // Opens the output in advance (no sound), so the first sound is not late.
  void Warm();
  // Releases the output and ends the thread at once (sound effects off).
  void Close();
  void SetIdleCloseMs(int ms) { idle_close_ms_.store(ms); }

  struct Stats {
    bool thread_alive = false;
    bool output_open = false;
    bool device = false;          // A real device (not the null output).
    bool running = false;         // The stream is started.
    int sample_rate = 0;
    int period_frames = 0;
    uint64_t triggers = 0;        // Sounds started by the synthesizer.
    uint64_t frames = 0;          // Frames written since the player was made.
    uint64_t starts = 0;          // Stream starts (one per burst of sound).
    uint64_t opens = 0;
    uint64_t open_failures = 0;
    float peak = 0;               // Since the last ResetPeak().
    uint64_t non_finite = 0;
    int max_voices = 0;           // Most voices sounding at once.
    uint64_t stolen = 0;
    uint64_t choked = 0;
    double last_latency_ms = 0;   // Play() to the sound's first frame leaving the
    double max_latency_ms = 0;    // device buffer, plus the engine's latency.
    double cpu_seconds = 0;       // Audio thread CPU time (last run).
  };
  Stats stats() const;
  void ResetPeak() { reset_peak_.store(true); }
  std::string error() const;

 private:
  struct Pending {
    Event event;
    Pack pack;
    float gain;
    int64_t at_us;
  };
  void Run();
  void StartThread();
  static int64_t NowUs();

  OutputFactory factory_;
  std::thread thread_;
  std::atomic<bool> thread_ended_{true};
  std::atomic<int> idle_close_ms_{kDefaultIdleCloseMs};

  mutable std::mutex mutex_;
  Pending queue_[kQueueSize];
  int queued_ = 0;
  bool exit_ = false;
  Output* output_ = nullptr;  // While the thread has one (for Wake()).
  std::string error_;
  int64_t failed_at_us_ = 0;

  std::atomic<bool> output_open_{false};
  std::atomic<bool> device_{false};
  std::atomic<bool> running_{false};
  std::atomic<int> sample_rate_{0};
  std::atomic<int> period_{0};
  std::atomic<uint64_t> triggers_{0};
  std::atomic<uint64_t> frames_{0};
  std::atomic<uint64_t> starts_{0};
  std::atomic<uint64_t> opens_{0};
  std::atomic<uint64_t> open_failures_{0};
  std::atomic<float> peak_{0};
  std::atomic<uint64_t> non_finite_{0};
  std::atomic<int> max_voices_{0};
  std::atomic<uint64_t> stolen_{0};
  std::atomic<uint64_t> choked_{0};
  std::atomic<double> last_latency_ms_{0};
  std::atomic<double> max_latency_ms_{0};
  std::atomic<double> cpu_seconds_{0};
  std::atomic<bool> reset_peak_{false};
};

}  // namespace veyra::sounds
