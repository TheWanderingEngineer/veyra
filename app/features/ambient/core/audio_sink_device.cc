// The device sink of app/features/ambient/core/audio_sink.h: WASAPI shared
// mode on Windows, a CoreAudio AUHAL output on macOS (built-in OS APIs, no
// third-party library), a stub elsewhere. Runs entirely on the player's
// audio thread.

#include "app/features/ambient/core/audio_sink.h"

#if defined(_WIN32)

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <objbase.h>

#include <audioclient.h>
#include <audiopolicy.h>
#include <mmdeviceapi.h>
#include <mmreg.h>
#include <ksmedia.h>

#include <algorithm>
#include <atomic>
#include <cstring>

#pragma comment(lib, "ole32.lib")

namespace veyra::ambient {

namespace {

// Audio kept queued in the device buffer, and the device buffer itself.
constexpr int kQueueMs = 120;
constexpr REFERENCE_TIME kBufferHns = 200 * 10000;  // 200 ms.

template <typename T>
void SafeRelease(T** p) {
  if (*p) {
    (*p)->Release();
    *p = nullptr;
  }
}

class WasapiSink final : public Sink {
 public:
  explicit WasapiSink(bool silent) : silent_(silent) {
    wake_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
  }
  ~WasapiSink() override {
    Close(0);
    if (wake_) CloseHandle(wake_);
  }

  bool Open(std::string* error) override {
    const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    com_initialized_ = SUCCEEDED(co);  // S_FALSE too: balanced by CoUninitialize.
    if (!Init(error)) {
      Close(0);
      return false;
    }
    open_ = true;
    return true;
  }

  int sample_rate() const override { return rate_; }

  int Wait(int max_wait_ms) override {
    if (!client_) return -1;
    WaitForSingleObject(wake_, static_cast<DWORD>(std::max(0, max_wait_ms)));
    UINT32 padding = 0;
    if (FAILED(client_->GetCurrentPadding(&padding))) return -1;
    if (padding == 0 && started_) underruns_.fetch_add(1, std::memory_order_relaxed);
    const UINT32 target = std::min<UINT32>(buffer_frames_, static_cast<UINT32>(rate_) * kQueueMs / 1000);
    return target > padding ? static_cast<int>(target - padding) : 0;
  }

  bool Write(const float* interleaved, int frames) override {
    if (!render_ || frames <= 0) return render_ != nullptr;
    BYTE* data = nullptr;
    if (FAILED(render_->GetBuffer(static_cast<UINT32>(frames), &data))) return false;
    DWORD flags = 0;
    if (silent_) {
      flags = AUDCLNT_BUFFERFLAGS_SILENT;
    } else {
      std::memcpy(data, interleaved, static_cast<size_t>(frames) * 2 * sizeof(float));
    }
    if (FAILED(render_->ReleaseBuffer(static_cast<UINT32>(frames), flags))) return false;
    if (!started_) {
      // Start once the first audio is queued (no initial underrun).
      if (FAILED(client_->Start())) return false;
      started_ = true;
    }
    return true;
  }

  void Close(int drain_ms) override {
    if (client_ && started_ && drain_ms > 0) {
      // Let the queued (already faded) audio play out.
      const ULONGLONG until = GetTickCount64() + static_cast<ULONGLONG>(drain_ms);
      UINT32 padding = 0;
      while (SUCCEEDED(client_->GetCurrentPadding(&padding)) && padding > 0 &&
             GetTickCount64() < until) {
        Sleep(10);
      }
    }
    if (client_ && started_) client_->Stop();
    started_ = false;
    SafeRelease(&render_);
    SafeRelease(&client_);
    SafeRelease(&device_);
    SafeRelease(&enumerator_);
    // Let COM unload the audio DLLs it loaded for this thread, if unused.
    if (com_initialized_) {
      CoFreeUnusedLibrariesEx(0, 0);
      CoUninitialize();
    }
    com_initialized_ = false;
    open_ = false;
  }

  void Wake() override {
    if (wake_) SetEvent(wake_);
  }
  bool is_device() const override { return open_; }
  uint64_t underruns() const override { return underruns_.load(std::memory_order_relaxed); }

 private:
  bool Init(std::string* error) {
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                __uuidof(IMMDeviceEnumerator), reinterpret_cast<void**>(&enumerator_)))) {
      *error = "Audio output is not available";
      return false;
    }
    if (FAILED(enumerator_->GetDefaultAudioEndpoint(eRender, eMultimedia, &device_))) {
      *error = "No audio output device";
      return false;
    }
    if (FAILED(device_->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr,
                                 reinterpret_cast<void**>(&client_)))) {
      *error = "The audio output device is not available";
      return false;
    }
    WAVEFORMATEX* mix = nullptr;
    if (FAILED(client_->GetMixFormat(&mix)) || !mix) {
      *error = "The audio output device is not available";
      return false;
    }
    CoTaskMemFree(mix);
    // Always 48 kHz 32-bit float stereo: the sounds are tuned (and cost the
    // same) at one rate; the audio engine converts to the device's rate,
    // channels and format (AUTOCONVERTPCM, default-quality resampler).
    rate_ = 48000;
    WAVEFORMATEXTENSIBLE format = {};
    format.Format.wFormatTag = WAVE_FORMAT_EXTENSIBLE;
    format.Format.nChannels = 2;
    format.Format.nSamplesPerSec = static_cast<DWORD>(rate_);
    format.Format.wBitsPerSample = 32;
    format.Format.nBlockAlign = 8;
    format.Format.nAvgBytesPerSec = static_cast<DWORD>(rate_) * 8;
    format.Format.cbSize = sizeof(WAVEFORMATEXTENSIBLE) - sizeof(WAVEFORMATEX);
    format.Samples.wValidBitsPerSample = 32;
    format.dwChannelMask = SPEAKER_FRONT_LEFT | SPEAKER_FRONT_RIGHT;
    format.SubFormat = KSDATAFORMAT_SUBTYPE_IEEE_FLOAT;
    const DWORD flags = AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY;
    if (FAILED(client_->Initialize(AUDCLNT_SHAREMODE_SHARED, flags, kBufferHns, 0,
                                   reinterpret_cast<WAVEFORMATEX*>(&format), nullptr))) {
      *error = "The audio output device refused the stream";
      return false;
    }
    if (FAILED(client_->GetBufferSize(&buffer_frames_)) || buffer_frames_ == 0) {
      *error = "The audio output device is not available";
      return false;
    }
    if (FAILED(client_->GetService(__uuidof(IAudioRenderClient), reinterpret_cast<void**>(&render_)))) {
      *error = "The audio output device is not available";
      return false;
    }
    // The name in the Windows volume mixer (optional).
    IAudioSessionControl* session = nullptr;
    if (SUCCEEDED(client_->GetService(__uuidof(IAudioSessionControl), reinterpret_cast<void**>(&session)))) {
      session->SetDisplayName(L"Veyra ambient sounds", nullptr);
      session->Release();
    }
    return true;
  }

  const bool silent_;
  HANDLE wake_ = nullptr;
  bool com_initialized_ = false;
  bool open_ = false;
  bool started_ = false;
  int rate_ = 48000;
  UINT32 buffer_frames_ = 0;
  IMMDeviceEnumerator* enumerator_ = nullptr;
  IMMDevice* device_ = nullptr;
  IAudioClient* client_ = nullptr;
  IAudioRenderClient* render_ = nullptr;
  std::atomic<uint64_t> underruns_{0};
};

}  // namespace

std::unique_ptr<Sink> CreateDeviceSink(bool silent) { return std::make_unique<WasapiSink>(silent); }

}  // namespace veyra::ambient

#elif defined(__APPLE__)

#include <algorithm>

#include "app/services/audio/coreaudio_output.h"

namespace veyra::ambient {

namespace {

// Audio kept queued in the ring (as on Windows), and the ring itself.
constexpr int kQueueMs = 120;
constexpr int kRingMs = 250;

// A CoreAudio AUHAL output on the default output device
// (app/services/audio/coreaudio_output.h): 48 kHz float stereo, converted
// by the unit to the device's rate and channels. Timer driven like the
// WASAPI sink: Wait() sleeps ~40 ms (the device's I/O callbacks only pop
// the ring; they never wake this thread).
class CoreAudioSink final : public Sink {
 public:
  explicit CoreAudioSink(bool silent) : silent_(silent) {}
  ~CoreAudioSink() override { Close(0); }

  bool Open(std::string* error) override {
    audio::CoreAudioOutput::Options options;
    options.sample_rate = 48000;  // The sounds are tuned at one rate.
    options.ring_ms = kRingMs;
    options.silent = silent_;
    out_ = audio::CoreAudioOutput::Open(options, error);
    return out_ != nullptr;
  }

  int sample_rate() const override { return out_ ? out_->sample_rate() : 48000; }

  int Wait(int max_wait_ms) override {
    if (!out_) return -1;
    out_->Wait(max_wait_ms);
    if (out_->lost()) return -1;
    const int target = std::min(out_->capacity_frames(), out_->sample_rate() * kQueueMs / 1000);
    const int queued = out_->queued();
    return target > queued ? target - queued : 0;
  }

  bool Write(const float* interleaved, int frames) override {
    if (!out_ || out_->lost()) return false;
    if (frames <= 0) return true;
    out_->Write(interleaved, frames);
    // Start once the first audio is queued (no initial underrun).
    return out_->started() || out_->Start();
  }

  void Close(int drain_ms) override {
    if (!out_) return;
    if (drain_ms > 0) out_->Drain(drain_ms);
    out_.reset();
  }

  void Wake() override {
    if (out_) out_->Wake();
  }
  bool is_device() const override { return out_ != nullptr; }
  uint64_t underruns() const override { return out_ ? out_->underruns() : 0; }

 private:
  const bool silent_;
  std::unique_ptr<audio::CoreAudioOutput> out_;
};

}  // namespace

std::unique_ptr<Sink> CreateDeviceSink(bool silent) { return std::make_unique<CoreAudioSink>(silent); }

}  // namespace veyra::ambient

#else  // Neither Windows nor macOS.

namespace veyra::ambient {

namespace {

// No output on other platforms: the player reports that playback is not
// available.
class UnavailableSink final : public Sink {
 public:
  bool Open(std::string* error) override {
    *error = "Ambient sounds are not available on this platform";
    return false;
  }
  int sample_rate() const override { return 48000; }
  int Wait(int) override { return -1; }
  bool Write(const float*, int) override { return false; }
  void Close(int) override {}
  void Wake() override {}
  bool is_device() const override { return false; }
};

}  // namespace

std::unique_ptr<Sink> CreateDeviceSink(bool) { return std::make_unique<UnavailableSink>(); }

}  // namespace veyra::ambient

#endif
