// Where the ambient player's audio goes (AMB-010): the OS audio device, or
// a null sink that consumes audio at real-time pace without any device
// (tests: nothing is ever heard). A sink is created, used and destroyed on
// the player's audio thread; only Wake() may be called from another thread.
//
//   Windows  WASAPI shared mode on the default "multimedia" render endpoint,
//            32-bit float stereo at the device's mix rate (the audio engine
//            converts channels/format: AUTOCONVERTPCM). Timer driven: the
//            thread wakes every ~40 ms and keeps ~120 ms queued, so it costs
//            ~25 wake-ups per second and no event per device period. The
//            session shows as "Veyra ambient sounds" in the volume mixer.
//   macOS    a CoreAudio AUHAL output unit on the default output device
//            (app/services/audio/coreaudio_output.h), 32-bit float stereo
//            at 48 kHz, converted by the unit to the device's rate and
//            channels. Same timing as on Windows: the thread wakes every
//            ~40 ms and keeps ~120 ms queued in a lock-free ring that the
//            device's I/O callback pops (the callback never wakes the
//            thread). The default output moving to another device
//            (headphones, AirPods) or the device going away is reported as
//            lost, so the player reopens on the new default.
//
// Covers: AMB-010, AMB-012

#pragma once

#include <cstdint>
#include <memory>
#include <string>

namespace veyra::ambient {

class Sink {
 public:
  virtual ~Sink() = default;
  // Opens the output. False with |error| (user-presentable) if it cannot.
  virtual bool Open(std::string* error) = 0;
  // Frames per second of the opened output (stereo float frames).
  virtual int sample_rate() const = 0;
  // Waits up to |max_wait_ms| (less if Wake() is called) and returns how
  // many frames should be written now (0: none yet), or -1 if the device
  // was lost (unplugged, default device changed): close and open again.
  virtual int Wait(int max_wait_ms) = 0;
  // Writes |frames| interleaved stereo frames. False if the device was lost.
  virtual bool Write(const float* interleaved, int frames) = 0;
  // Lets queued audio play out (at most |drain_ms|), then releases the
  // device. Idempotent.
  virtual void Close(int drain_ms) = 0;
  // Any thread: makes a pending Wait() return early.
  virtual void Wake() = 0;
  // A real device is open (false for the null sink).
  virtual bool is_device() const = 0;
  // Times the device ran out of queued audio while playing.
  virtual uint64_t underruns() const { return 0; }
};

// Real-time paced, no device. |sample_rate| frames per second.
std::unique_ptr<Sink> CreateNullSink(int sample_rate = 48000);
// The OS audio output. |silent|: the device is opened and fed, but only
// with silence (tests that measure the real device path without sound).
std::unique_ptr<Sink> CreateDeviceSink(bool silent);

}  // namespace veyra::ambient
