// macOS audio output for Veyra's own sounds (the ambient player,
// app/features/ambient/core/audio_sink.h, and the UI sound effects,
// app/features/sounds/core/sfx_output.h): one CoreAudio AUHAL output unit
// (kAudioUnitSubType_HALOutput, built-in OS API, no third-party library)
// bound to the current default output device, fed through a lock-free
// ring (stereo_ring.h) from the owner's audio thread.
//
//   - The client format is 32-bit float interleaved stereo at |sample_rate|
//     (0: the device's own nominal rate, no conversion); AUHAL converts rate
//     and channels to the device's format.
//   - |buffer_ms| > 0 asks the device for an I/O period that short (the
//     sound effects: ~10 ms); 0 keeps the device's period (the ambient
//     player keeps ~120 ms in the ring instead).
//   - Started only between Start() and Stop(): a stopped unit gets no
//     I/O callbacks (no CPU, no wake-ups). Close() releases the unit.
//   - lost() turns true when the device can no longer be used: it was
//     unplugged or died, the system default output moved to another device
//     (headphones plugged in), or (|lost_on_rate_change|) its nominal rate
//     changed. The owner then closes this output and opens a new one.
//
// One owner thread calls everything except Wake() (any thread). The device
// callback runs on CoreAudio's real-time I/O thread and only pops the ring,
// counts and signals. Compiled on macOS only (the .cc is empty elsewhere).
//
// Covers: AMB-010, SFX-004

#pragma once

#include <algorithm>
#include <cstdint>
#include <memory>
#include <string>

namespace veyra::audio {

class CoreAudioOutput {
 public:
  struct Options {
    // Which default device: the system's "sound effects" output (alerts,
    // UI sounds: System Settings > Sound > Play sound effects through) or
    // the default output for media.
    bool system_output = false;
    int sample_rate = 0;   // 0: the device's nominal rate.
    int buffer_ms = 0;     // 0: the device's own I/O period.
    int ring_ms = 250;     // Ring capacity.
    bool silent = false;   // Feed the device silence only (tests).
    // Signal Wait() after every device cycle (event driven writers).
    bool signal_each_cycle = false;
    bool lost_on_rate_change = false;
  };

  // Opens (not started). Null with a user-presentable |error| if it cannot.
  static std::unique_ptr<CoreAudioOutput> Open(const Options& options, std::string* error);

  virtual ~CoreAudioOutput() = default;

  virtual int sample_rate() const = 0;
  // The device's I/O period in client frames.
  virtual int period_frames() const = 0;
  // Device + stream latency and the safety offset, in client frames.
  virtual int latency_frames() const = 0;
  virtual int capacity_frames() const = 0;
  // Frames in the ring (written, not taken by the device yet).
  virtual int queued() const = 0;
  virtual int writable() const = 0;
  // Appends up to |frames| frames. Returns how many were taken.
  virtual int Write(const float* interleaved, int frames) = 0;
  virtual bool Start() = 0;
  // Stops the device callbacks and drops what is queued.
  virtual void Stop() = 0;
  virtual bool started() const = 0;
  // Waits up to |timeout_ms| for a device cycle (signal_each_cycle), Wake()
  // or the device being lost.
  virtual void Wait(int timeout_ms) = 0;
  virtual void Wake() = 0;
  virtual bool lost() const = 0;
  // The opened device is still the system's default output.
  virtual bool StillDefault() const = 0;
  // Device cycles that found the ring short while started.
  virtual uint64_t underruns() const = 0;
  // Lets the ring play out (at most |max_ms|) without counting underruns.
  virtual void Drain(int max_ms) = 0;
};

// Platform-neutral helpers (unit tested everywhere).

// The device's I/O period to ask for: |want_ms| at |rate| frames per second
// (at least 32 frames), within the device's range [min, max] (a bound <= 0
// is ignored).
inline int PickBufferFrames(int rate, int want_ms, int min_frames, int max_frames) {
  int frames = std::max(32, static_cast<int>(static_cast<int64_t>(std::max(rate, 0)) * std::max(want_ms, 0) / 1000));
  if (min_frames > 0) frames = std::max(frames, min_frames);
  if (max_frames > 0) frames = std::min(frames, max_frames);
  return frames;
}

// |frames| at |from_rate| as frames at |to_rate| (rounded up; 0 for bad
// rates or counts <= 0).
inline int ConvertFrames(int64_t frames, int from_rate, int to_rate) {
  if (frames <= 0 || from_rate <= 0 || to_rate <= 0) return 0;
  return static_cast<int>((frames * to_rate + from_rate - 1) / from_rate);
}

}  // namespace veyra::audio
