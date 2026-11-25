// The CoreAudio output of app/services/audio/coreaudio_output.h (macOS
// only; this file is empty on other platforms).

#include "app/services/audio/coreaudio_output.h"

#if defined(__APPLE__)

#include <AudioToolbox/AudioToolbox.h>
#include <CoreAudio/CoreAudio.h>
#include <dispatch/dispatch.h>

#include <atomic>
#include <chrono>
#include <cstring>
#include <mutex>
#include <set>
#include <thread>
#include <vector>

#include "app/services/audio/stereo_ring.h"

namespace veyra::audio {

namespace {

constexpr char kNoDevice[] = "No audio output device";
constexpr char kUnavailable[] = "The audio output device is not available";
constexpr char kRefused[] = "The audio output device refused the stream";

AudioObjectPropertyAddress Address(AudioObjectPropertySelector selector,
                                   AudioObjectPropertyScope scope = kAudioObjectPropertyScopeGlobal) {
  return {selector, scope, kAudioObjectPropertyElementMain};
}

template <typename T>
bool GetProperty(AudioObjectID object, const AudioObjectPropertyAddress& address, T* value) {
  UInt32 size = sizeof(T);
  return AudioObjectGetPropertyData(object, &address, 0, nullptr, &size, value) == noErr && size == sizeof(T);
}

AudioObjectPropertySelector DefaultSelector(bool system_output) {
  return system_output ? kAudioHardwarePropertyDefaultSystemOutputDevice : kAudioHardwarePropertyDefaultOutputDevice;
}

AudioDeviceID DefaultDevice(bool system_output) {
  AudioDeviceID device = kAudioObjectUnknown;
  if (!GetProperty(kAudioObjectSystemObject, Address(DefaultSelector(system_output)), &device)) {
    return kAudioObjectUnknown;
  }
  return device;
}

bool DeviceAlive(AudioDeviceID device) {
  UInt32 alive = 0;
  return GetProperty(device, Address(kAudioDevicePropertyDeviceIsAlive), &alive) && alive != 0;
}

double NominalRate(AudioDeviceID device) {
  Float64 rate = 0;
  if (!GetProperty(device, Address(kAudioDevicePropertyNominalSampleRate), &rate)) return 0;
  return rate;
}

// Device frames between a frame leaving the I/O buffer and it being heard:
// the device's own latency, its safety offset and the first output
// stream's latency.
int DeviceLatencyFrames(AudioDeviceID device) {
  UInt32 latency = 0, safety = 0, stream_latency = 0;
  GetProperty(device, Address(kAudioDevicePropertyLatency, kAudioObjectPropertyScopeOutput), &latency);
  GetProperty(device, Address(kAudioDevicePropertySafetyOffset, kAudioObjectPropertyScopeOutput), &safety);
  const AudioObjectPropertyAddress streams = Address(kAudioDevicePropertyStreams, kAudioObjectPropertyScopeOutput);
  UInt32 size = 0;
  if (AudioObjectGetPropertyDataSize(device, &streams, 0, nullptr, &size) == noErr && size >= sizeof(AudioStreamID)) {
    std::vector<AudioStreamID> ids(size / sizeof(AudioStreamID));
    if (AudioObjectGetPropertyData(device, &streams, 0, nullptr, &size, ids.data()) == noErr && !ids.empty()) {
      GetProperty(ids[0], Address(kAudioStreamPropertyLatency), &stream_latency);
    }
  }
  return static_cast<int>(latency + safety + stream_latency);
}

class MacOutput;

// Outputs that may receive property notifications. A notification runs on
// a HAL thread under this lock and only touches an output that is still
// listed, so an output that is closing (removed first) is never used after
// it is gone, even if CoreAudio delivers a late notification.
std::mutex& ListenerMutex() {
  static std::mutex* mutex = new std::mutex;
  return *mutex;
}
std::set<const void*>& Listening() {
  static std::set<const void*>* set = new std::set<const void*>;
  return *set;
}

class MacOutput final : public CoreAudioOutput {
 public:
  explicit MacOutput(const Options& options) : options_(options) { wake_ = dispatch_semaphore_create(0); }

  ~MacOutput() override {
    Close();
    if (wake_) dispatch_release(wake_);
  }

  bool Init(std::string* error) {
    device_ = DefaultDevice(options_.system_output);
    if (device_ == kAudioObjectUnknown || !DeviceAlive(device_)) {
      *error = kNoDevice;
      return false;
    }
    device_rate_ = static_cast<int>(NominalRate(device_) + 0.5);
    if (device_rate_ < 8000 || device_rate_ > 768000) {
      *error = kUnavailable;
      return false;
    }
    rate_ = options_.sample_rate > 0 ? options_.sample_rate : device_rate_;

    AudioComponentDescription desc = {};
    desc.componentType = kAudioUnitType_Output;
    desc.componentSubType = kAudioUnitSubType_HALOutput;
    desc.componentManufacturer = kAudioUnitManufacturer_Apple;
    AudioComponent component = AudioComponentFindNext(nullptr, &desc);
    if (!component || AudioComponentInstanceNew(component, &unit_) != noErr || !unit_) {
      unit_ = nullptr;
      *error = "Audio output is not available";
      return false;
    }
    // Output only (AUHAL's default: input off, so no microphone access).
    if (AudioUnitSetProperty(unit_, kAudioOutputUnitProperty_CurrentDevice, kAudioUnitScope_Global, 0, &device_,
                             sizeof(device_)) != noErr) {
      *error = kUnavailable;
      return false;
    }
    if (options_.buffer_ms > 0) {
      AudioValueRange range = {};
      GetProperty(device_, Address(kAudioDevicePropertyBufferFrameSizeRange), &range);
      UInt32 frames = static_cast<UInt32>(PickBufferFrames(device_rate_, options_.buffer_ms,
                                                           static_cast<int>(range.mMinimum),
                                                           static_cast<int>(range.mMaximum)));
      // Best effort: a device that keeps its own period still plays.
      AudioUnitSetProperty(unit_, kAudioDevicePropertyBufferFrameSize, kAudioUnitScope_Output, 0, &frames,
                           sizeof(frames));
    }
    UInt32 device_period = 0;
    if (!GetProperty(device_, Address(kAudioDevicePropertyBufferFrameSize), &device_period) || device_period == 0) {
      device_period = static_cast<UInt32>(device_rate_ / 100);
    }
    period_ = std::max(1, ConvertFrames(device_period, device_rate_, rate_));
    latency_ = ConvertFrames(static_cast<int64_t>(DeviceLatencyFrames(device_)) + device_period, device_rate_, rate_);

    // What the render callback hands over: float32 interleaved stereo.
    AudioStreamBasicDescription format = {};
    format.mSampleRate = rate_;
    format.mFormatID = kAudioFormatLinearPCM;
    format.mFormatFlags = kAudioFormatFlagIsFloat | kAudioFormatFlagIsPacked;
    format.mBytesPerPacket = 8;
    format.mFramesPerPacket = 1;
    format.mBytesPerFrame = 8;
    format.mChannelsPerFrame = 2;
    format.mBitsPerChannel = 32;
    if (AudioUnitSetProperty(unit_, kAudioUnitProperty_StreamFormat, kAudioUnitScope_Input, 0, &format,
                             sizeof(format)) != noErr) {
      *error = kRefused;
      return false;
    }
    // Room for any slice the unit asks for (rate conversion, large periods).
    UInt32 max_slice = 4096;
    AudioUnitSetProperty(unit_, kAudioUnitProperty_MaximumFramesPerSlice, kAudioUnitScope_Global, 0, &max_slice,
                         sizeof(max_slice));
    AURenderCallbackStruct callback = {&MacOutput::Render, this};
    if (AudioUnitSetProperty(unit_, kAudioUnitProperty_SetRenderCallback, kAudioUnitScope_Input, 0, &callback,
                             sizeof(callback)) != noErr) {
      *error = kRefused;
      return false;
    }
    if (AudioUnitInitialize(unit_) != noErr) {
      *error = kRefused;
      return false;
    }
    initialized_ = true;

    const int ring = options_.ring_ms > 0 ? static_cast<int>(static_cast<int64_t>(rate_) * options_.ring_ms / 1000)
                                          : 2 * period_;
    ring_ = std::make_unique<StereoRing>(std::max(ring, 2 * period_));
    Listen(true);
    return true;
  }

  int sample_rate() const override { return rate_; }
  int period_frames() const override { return period_; }
  int latency_frames() const override { return latency_; }
  int capacity_frames() const override { return ring_ ? ring_->capacity() : 0; }
  int queued() const override { return ring_ ? ring_->size() : 0; }
  int writable() const override { return ring_ ? ring_->writable() : 0; }

  int Write(const float* interleaved, int frames) override {
    return ring_ ? ring_->Push(interleaved, frames) : 0;
  }

  bool Start() override {
    if (!initialized_) return false;
    if (started_) return true;
    draining_.store(false);
    stopping_.store(false);
    if (AudioOutputUnitStart(unit_) != noErr) {
      stopping_.store(true);
      return false;
    }
    started_ = true;
    return true;
  }

  void Stop() override {
    if (started_) {
      // The callback checks |stopping_| after raising |in_callback_|, so
      // once this has seen it low no callback touches the ring any more.
      stopping_.store(true);
      AudioOutputUnitStop(unit_);
      while (in_callback_.load()) std::this_thread::yield();
      started_ = false;
    }
    if (ring_) ring_->Reset();
  }

  bool started() const override { return started_; }

  void Wait(int timeout_ms) override {
    if (lost_.load()) return;
    dispatch_semaphore_wait(wake_, dispatch_time(DISPATCH_TIME_NOW,
                                                 static_cast<int64_t>(std::max(0, timeout_ms)) * NSEC_PER_MSEC));
  }

  void Wake() override { dispatch_semaphore_signal(wake_); }

  bool lost() const override { return lost_.load(); }

  bool StillDefault() const override {
    return !lost_.load() && DefaultDevice(options_.system_output) == device_ && DeviceAlive(device_);
  }

  uint64_t underruns() const override { return underruns_.load(std::memory_order_relaxed); }

  void Drain(int max_ms) override {
    draining_.store(true);
    if (!started_ || !ring_ || lost_.load()) return;
    const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(std::max(0, max_ms));
    while (ring_->size() > 0 && std::chrono::steady_clock::now() < until) {
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    // The last slice is still in the device's buffer.
    const auto tail = std::chrono::milliseconds(rate_ > 0 ? 1000LL * latency_ / rate_ : 0);
    const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(until - std::chrono::steady_clock::now());
    if (left.count() > 0) std::this_thread::sleep_for(std::min(tail, left));
  }

  void Close() {
    Listen(false);
    Stop();
    if (unit_) {
      if (initialized_) AudioUnitUninitialize(unit_);
      AudioComponentInstanceDispose(unit_);
    }
    unit_ = nullptr;
    initialized_ = false;
  }

 private:
  static OSStatus Render(void* ref, AudioUnitRenderActionFlags* flags, const AudioTimeStamp*, UInt32,
                         UInt32 frames, AudioBufferList* io) {
    MacOutput* self = static_cast<MacOutput*>(ref);
    self->in_callback_.store(true);
    if (!io || io->mNumberBuffers < 1 || !io->mBuffers[0].mData) {
      self->in_callback_.store(false);
      return noErr;
    }
    float* out = static_cast<float*>(io->mBuffers[0].mData);
    const int capacity = static_cast<int>(io->mBuffers[0].mDataByteSize / (2 * sizeof(float)));
    const int want = std::min(static_cast<int>(frames), capacity);
    int got = 0;
    if (!self->stopping_.load()) {
      got = self->ring_->Pop(out, want);
      if (got < want && !self->draining_.load()) self->underruns_.fetch_add(1, std::memory_order_relaxed);
    }
    if (got < want) std::memset(out + 2 * got, 0, static_cast<size_t>(want - got) * 2 * sizeof(float));
    if (self->options_.silent || got == 0) {
      if (got > 0) std::memset(out, 0, static_cast<size_t>(want) * 2 * sizeof(float));
      if (flags) *flags |= kAudioUnitRenderAction_OutputIsSilence;
    }
    if (self->options_.signal_each_cycle) dispatch_semaphore_signal(self->wake_);
    self->in_callback_.store(false);
    return noErr;
  }

  static OSStatus OnProperty(AudioObjectID, UInt32 count, const AudioObjectPropertyAddress* addresses, void* ref) {
    std::lock_guard<std::mutex> lock(ListenerMutex());
    if (!Listening().count(ref)) return noErr;
    static_cast<MacOutput*>(ref)->Changed(count, addresses);
    return noErr;
  }

  // A HAL notification thread, under ListenerMutex().
  void Changed(UInt32 count, const AudioObjectPropertyAddress* addresses) {
    bool lost = false;
    for (UInt32 i = 0; i < count; ++i) {
      switch (addresses[i].mSelector) {
        case kAudioHardwarePropertyDefaultOutputDevice:
        case kAudioHardwarePropertyDefaultSystemOutputDevice:
          if (addresses[i].mSelector == DefaultSelector(options_.system_output) &&
              DefaultDevice(options_.system_output) != device_) {
            lost = true;
          }
          break;
        case kAudioDevicePropertyDeviceIsAlive:
          if (!DeviceAlive(device_)) lost = true;
          break;
        case kAudioDevicePropertyNominalSampleRate:
          if (options_.lost_on_rate_change && static_cast<int>(NominalRate(device_) + 0.5) != device_rate_) {
            lost = true;
          }
          break;
        default:
          break;
      }
    }
    if (lost && !lost_.exchange(true)) dispatch_semaphore_signal(wake_);
  }

  void Listen(bool on) {
    if (on == listening_) return;
    const AudioObjectPropertyAddress system = Address(DefaultSelector(options_.system_output));
    const AudioObjectPropertyAddress alive = Address(kAudioDevicePropertyDeviceIsAlive);
    const AudioObjectPropertyAddress rate = Address(kAudioDevicePropertyNominalSampleRate);
    if (on) {
      {
        std::lock_guard<std::mutex> lock(ListenerMutex());
        Listening().insert(this);
      }
      AudioObjectAddPropertyListener(kAudioObjectSystemObject, &system, &MacOutput::OnProperty, this);
      AudioObjectAddPropertyListener(device_, &alive, &MacOutput::OnProperty, this);
      AudioObjectAddPropertyListener(device_, &rate, &MacOutput::OnProperty, this);
    } else {
      {
        std::lock_guard<std::mutex> lock(ListenerMutex());
        Listening().erase(this);
      }
      AudioObjectRemovePropertyListener(kAudioObjectSystemObject, &system, &MacOutput::OnProperty, this);
      AudioObjectRemovePropertyListener(device_, &alive, &MacOutput::OnProperty, this);
      AudioObjectRemovePropertyListener(device_, &rate, &MacOutput::OnProperty, this);
    }
    listening_ = on;
  }

  const Options options_;
  dispatch_semaphore_t wake_ = nullptr;
  AudioDeviceID device_ = kAudioObjectUnknown;
  AudioComponentInstance unit_ = nullptr;
  bool initialized_ = false;
  bool started_ = false;
  bool listening_ = false;
  int device_rate_ = 0;
  int rate_ = 48000;
  int period_ = 480;
  int latency_ = 0;
  std::unique_ptr<StereoRing> ring_;
  std::atomic<bool> in_callback_{false};
  std::atomic<bool> stopping_{true};
  std::atomic<bool> draining_{false};
  std::atomic<bool> lost_{false};
  std::atomic<uint64_t> underruns_{0};
};

}  // namespace

// static
std::unique_ptr<CoreAudioOutput> CoreAudioOutput::Open(const Options& options, std::string* error) {
  auto output = std::make_unique<MacOutput>(options);
  std::string why;
  if (!output->Init(&why)) {
    if (error) *error = why.empty() ? kUnavailable : why;
    return nullptr;
  }
  return output;
}

}  // namespace veyra::audio

#endif  // defined(__APPLE__)
