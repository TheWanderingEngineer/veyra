// Where UI sounds go (SFX-004): a low-latency output of their own, apart
// from the ambient player's (app/features/ambient/core/audio_sink.h keeps
// ~120 ms queued, right for a continuous mix and far too late for a click).
// Created, used and destroyed on the sound player's audio thread
// (sfx_player.h); only Wake() may be called from another thread.
//
//   Windows  WASAPI shared mode, event driven, in the endpoint's own mix
//            format (no conversion): IAudioClient3 at a ~3 ms period when the
//            driver offers it, else the engine's default period (~10 ms).
//            Stream category "sound effects", default *console* endpoint, an
//            audio session of its own ("Veyra sound effects" in the Windows
//            volume mixer, separate from ambient sounds, so neither moves the
//            other's volume), MMCSS "Audio" thread priority while open.
//            Started only while a sound plays: a stopped stream costs no
//            wake-ups. System mute and the mixer's volume apply as for any
//            app.
//   macOS    a CoreAudio AUHAL output unit (app/services/audio/
//            coreaudio_output.h) on the system's sound-effects output
//            (System Settings > Sound > "Play sound effects through", which
//            follows the default output unless the user picked another),
//            in the device's own sample rate (no conversion), a ~10 ms
//            device I/O period, event driven: every device cycle wakes the
//            thread, which keeps at most two periods in a lock-free ring.
//            User-interactive QoS for the writing thread. Started only
//            while a sound plays, as on Windows. A device that goes away,
//            the default moving to another device or a sample-rate change
//            counts as lost (reopened on the new default / rate). macOS has
//            no per-app volume mixer: system volume and mute apply.
//   Null     consumes audio at real-time pace with a 10 ms period, no
//            device (tests: nothing is ever heard).
//
// Covers: SFX-004

#pragma once

#include <cstdint>
#include <memory>
#include <string>

namespace veyra::sounds {

class Output {
 public:
  virtual ~Output() = default;
  // Opens the output (not started). False with |error| if it cannot.
  virtual bool Open(std::string* error) = 0;
  virtual int sample_rate() const = 0;
  // Device period in frames (how often a running output wants audio).
  virtual int period_frames() const = 0;
  // The engine's extra latency after a frame leaves the buffer, in frames.
  virtual int stream_latency_frames() const { return 0; }
  // Frames that can be written now (0: full), -1 if the device was lost.
  virtual int Writable() = 0;
  // Written frames not played yet, -1 if the device was lost.
  virtual int Queued() = 0;
  // Writes |frames| (<= Writable()) interleaved stereo frames.
  virtual bool Write(const float* stereo, int frames) = 0;
  virtual bool Start() = 0;
  // Stops and drops anything queued.
  virtual void Stop() = 0;
  // Waits until a running output wants audio, Wake() is called or
  // |timeout_ms| passes.
  virtual void Wait(int timeout_ms) = 0;
  // Any thread.
  virtual void Wake() = 0;
  virtual void Close() = 0;
  // A real device (false for the null output).
  virtual bool is_device() const = 0;
  // Still the system's default output (false: open the new default).
  virtual bool StillDefault() { return true; }
};

std::unique_ptr<Output> CreateNullOutput(int sample_rate = 48000);
// |silent|: the device is opened and fed, but only with silence (tests that
// measure the real device path without making a sound).
std::unique_ptr<Output> CreateDeviceOutput(bool silent);

}  // namespace veyra::sounds
