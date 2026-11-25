// The device output of app/features/sounds/core/sfx_output.h: WASAPI shared
// mode on Windows, a CoreAudio AUHAL output on macOS, both event driven
// (built-in OS APIs, no third-party library), a stub elsewhere. Runs
// entirely on the sound player's audio thread.

#include "app/features/sounds/core/sfx_output.h"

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
#include <avrt.h>
#include <ksmedia.h>
#include <mmdeviceapi.h>
#include <mmreg.h>

#include <algorithm>
#include <cstring>

#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "avrt.lib")

namespace veyra::sounds {

namespace {

// The audio session of Veyra's sound effects (its own entry in the volume
// mixer, apart from the ambient player's default session).
// {6B5C1D0E-3A7F-4D2B-9C1E-5F0A8B7D2E41}
constexpr GUID kSessionGuid = {0x6b5c1d0e, 0x3a7f, 0x4d2b, {0x9c, 0x1e, 0x5f, 0x0a, 0x8b, 0x7d, 0x2e, 0x41}};

// The shortest period asked of IAudioClient3 (drivers may offer less; a
// period this short is plenty for UI sounds and gentle on the CPU).
constexpr int kMinPeriodUs = 3000;

template <typename T>
void SafeRelease(T** p) {
  if (*p) {
    (*p)->Release();
    *p = nullptr;
  }
}

bool IsFloat32(const WAVEFORMATEX* f) {
  if (!f || f->wBitsPerSample != 32 || f->nChannels < 1) return false;
  if (f->wFormatTag == WAVE_FORMAT_IEEE_FLOAT) return true;
  if (f->wFormatTag == WAVE_FORMAT_EXTENSIBLE && f->cbSize >= sizeof(WAVEFORMATEXTENSIBLE) - sizeof(WAVEFORMATEX)) {
    return reinterpret_cast<const WAVEFORMATEXTENSIBLE*>(f)->SubFormat == KSDATAFORMAT_SUBTYPE_IEEE_FLOAT;
  }
  return false;
}

class WasapiOutput final : public Output {
 public:
  explicit WasapiOutput(bool silent) : silent_(silent) {
    wake_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    ready_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
  }
  ~WasapiOutput() override {
    Close();
    if (wake_) CloseHandle(wake_);
    if (ready_) CloseHandle(ready_);
  }

  bool Open(std::string* error) override {
    const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    com_initialized_ = SUCCEEDED(co);  // S_FALSE too: balanced by CoUninitialize.
    if (!Init(error)) {
      Close();
      return false;
    }
    DWORD task = 0;
    mmcss_ = AvSetMmThreadCharacteristicsW(L"Audio", &task);
    open_ = true;
    return true;
  }

  int sample_rate() const override { return rate_; }
  int period_frames() const override { return period_; }
  int stream_latency_frames() const override { return latency_; }

  int Writable() override {
    const int q = Queued();
    return q < 0 ? -1 : std::max(0, static_cast<int>(buffer_frames_) - q);
  }
  int Queued() override {
    if (!client_) return -1;
    UINT32 padding = 0;
    if (FAILED(client_->GetCurrentPadding(&padding))) return -1;
    return static_cast<int>(padding);
  }

  bool Write(const float* stereo, int frames) override {
    if (!render_) return false;
    if (frames <= 0) return true;
    BYTE* data = nullptr;
    if (FAILED(render_->GetBuffer(static_cast<UINT32>(frames), &data))) return false;
    DWORD flags = 0;
    if (silent_) {
      flags = AUDCLNT_BUFFERFLAGS_SILENT;
    } else {
      float* out = reinterpret_cast<float*>(data);
      if (channels_ == 2) {
        std::memcpy(out, stereo, static_cast<size_t>(frames) * 2 * sizeof(float));
      } else {
        for (int i = 0; i < frames; ++i) {
          const float l = stereo[2 * i], r = stereo[2 * i + 1];
          float* frame = out + static_cast<size_t>(i) * channels_;
          if (channels_ == 1) {
            frame[0] = 0.5f * (l + r);
          } else {
            frame[0] = l;
            frame[1] = r;
            std::fill(frame + 2, frame + channels_, 0.0f);
          }
        }
      }
    }
    return SUCCEEDED(render_->ReleaseBuffer(static_cast<UINT32>(frames), flags));
  }

  bool Start() override {
    if (!client_) return false;
    if (started_) return true;
    if (FAILED(client_->Start())) return false;
    started_ = true;
    return true;
  }

  void Stop() override {
    if (client_ && started_) {
      client_->Stop();
      client_->Reset();
    }
    started_ = false;
  }

  void Wait(int timeout_ms) override {
    HANDLE handles[2] = {wake_, ready_};
    WaitForMultipleObjects(started_ ? 2 : 1, handles, FALSE, static_cast<DWORD>(std::max(0, timeout_ms)));
  }

  void Wake() override {
    if (wake_) SetEvent(wake_);
  }

  void Close() override {
    Stop();
    SafeRelease(&render_);
    SafeRelease(&client_);
    SafeRelease(&device_);
    SafeRelease(&enumerator_);
    if (id_) {
      CoTaskMemFree(id_);
      id_ = nullptr;
    }
    if (mmcss_) {
      AvRevertMmThreadCharacteristics(mmcss_);
      mmcss_ = nullptr;
    }
    if (com_initialized_) {
      CoFreeUnusedLibrariesEx(0, 0);
      CoUninitialize();
    }
    com_initialized_ = false;
    open_ = false;
  }

  bool is_device() const override { return open_; }

  bool StillDefault() override {
    if (!enumerator_ || !id_) return false;
    IMMDevice* now = nullptr;
    if (FAILED(enumerator_->GetDefaultAudioEndpoint(eRender, eConsole, &now))) return false;
    LPWSTR id = nullptr;
    const bool same = SUCCEEDED(now->GetId(&id)) && id && wcscmp(id, id_) == 0;
    if (id) CoTaskMemFree(id);
    now->Release();
    return same;
  }

 private:
  bool Init(std::string* error) {
    const char* unavailable = "The audio output device is not available";
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator),
                                reinterpret_cast<void**>(&enumerator_)))) {
      *error = "Audio output is not available";
      return false;
    }
    if (FAILED(enumerator_->GetDefaultAudioEndpoint(eRender, eConsole, &device_))) {
      *error = "No audio output device";
      return false;
    }
    device_->GetId(&id_);
    if (!InitClient()) {
      *error = "The audio output device refused the stream";
      return false;
    }
    if (FAILED(client_->SetEventHandle(ready_)) || FAILED(client_->GetBufferSize(&buffer_frames_)) ||
        buffer_frames_ == 0 ||
        FAILED(client_->GetService(__uuidof(IAudioRenderClient), reinterpret_cast<void**>(&render_)))) {
      *error = unavailable;
      return false;
    }
    REFERENCE_TIME latency = 0;
    if (SUCCEEDED(client_->GetStreamLatency(&latency))) {
      latency_ = static_cast<int>(static_cast<int64_t>(latency) * rate_ / 10000000);
    }
    IAudioSessionControl* session = nullptr;
    if (SUCCEEDED(client_->GetService(__uuidof(IAudioSessionControl), reinterpret_cast<void**>(&session)))) {
      session->SetDisplayName(L"Veyra sound effects", nullptr);
      session->Release();
    }
    return true;
  }

  // A fresh IAudioClient(2/3) marked as sound effects.
  bool Activate(IAudioClient** out) {
    if (FAILED(device_->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, reinterpret_cast<void**>(out)))) {
      return false;
    }
    IAudioClient2* c2 = nullptr;
    if (SUCCEEDED((*out)->QueryInterface(__uuidof(IAudioClient2), reinterpret_cast<void**>(&c2)))) {
      AudioClientProperties props = {};
      props.cbSize = sizeof(props);
      props.bIsOffload = FALSE;
      props.eCategory = AudioCategory_SoundEffects;
      c2->SetClientProperties(&props);
      c2->Release();
    }
    return true;
  }

  bool InitClient() {
    WAVEFORMATEX* mix = nullptr;
    if (!Activate(&client_) || FAILED(client_->GetMixFormat(&mix)) || !mix) return false;
    bool ok = false;
    if (IsFloat32(mix)) {
      rate_ = static_cast<int>(mix->nSamplesPerSec);
      channels_ = mix->nChannels;
      // Low latency (Windows 10+): the shortest period the engine offers.
      IAudioClient3* c3 = nullptr;
      if (SUCCEEDED(client_->QueryInterface(__uuidof(IAudioClient3), reinterpret_cast<void**>(&c3)))) {
        UINT32 def = 0, fundamental = 0, min = 0, max = 0;
        if (SUCCEEDED(c3->GetSharedModeEnginePeriod(mix, &def, &fundamental, &min, &max)) && fundamental > 0) {
          const UINT32 want = static_cast<UINT32>(static_cast<int64_t>(rate_) * kMinPeriodUs / 1000000);
          UINT32 period = std::max(min, (want + fundamental - 1) / fundamental * fundamental);
          period = std::min(period, def);
          if (SUCCEEDED(c3->InitializeSharedAudioStream(AUDCLNT_STREAMFLAGS_EVENTCALLBACK, period, mix,
                                                        &kSessionGuid))) {
            period_ = static_cast<int>(period);
            ok = true;
          }
        }
        c3->Release();
        if (!ok) {
          // A failed Initialize leaves the client unusable: start over.
          SafeRelease(&client_);
          if (!Activate(&client_)) {
            CoTaskMemFree(mix);
            return false;
          }
        }
      }
      if (!ok) {
        ok = SUCCEEDED(client_->Initialize(AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_EVENTCALLBACK, 0, 0, mix,
                                           &kSessionGuid));
        if (ok) period_ = DefaultPeriod();
      }
    }
    CoTaskMemFree(mix);
    if (ok) return true;

    // Not float (rare): 48 kHz float stereo, converted by the engine.
    SafeRelease(&client_);
    if (!Activate(&client_)) return false;
    rate_ = 48000;
    channels_ = 2;
    WAVEFORMATEXTENSIBLE format = {};
    format.Format.wFormatTag = WAVE_FORMAT_EXTENSIBLE;
    format.Format.nChannels = 2;
    format.Format.nSamplesPerSec = 48000;
    format.Format.wBitsPerSample = 32;
    format.Format.nBlockAlign = 8;
    format.Format.nAvgBytesPerSec = 48000 * 8;
    format.Format.cbSize = sizeof(WAVEFORMATEXTENSIBLE) - sizeof(WAVEFORMATEX);
    format.Samples.wValidBitsPerSample = 32;
    format.dwChannelMask = SPEAKER_FRONT_LEFT | SPEAKER_FRONT_RIGHT;
    format.SubFormat = KSDATAFORMAT_SUBTYPE_IEEE_FLOAT;
    const DWORD flags = AUDCLNT_STREAMFLAGS_EVENTCALLBACK | AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM |
                        AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY;
    if (FAILED(client_->Initialize(AUDCLNT_SHAREMODE_SHARED, flags, 0, 0, reinterpret_cast<WAVEFORMATEX*>(&format),
                                   &kSessionGuid))) {
      return false;
    }
    period_ = DefaultPeriod();
    return true;
  }

  int DefaultPeriod() const {
    REFERENCE_TIME def = 0, min = 0;
    if (client_ && SUCCEEDED(client_->GetDevicePeriod(&def, &min)) && def > 0) {
      return static_cast<int>(static_cast<int64_t>(def) * rate_ / 10000000);
    }
    return rate_ / 100;
  }

  const bool silent_;
  HANDLE wake_ = nullptr;
  HANDLE ready_ = nullptr;
  HANDLE mmcss_ = nullptr;
  bool com_initialized_ = false;
  bool open_ = false;
  bool started_ = false;
  int rate_ = 48000;
  int channels_ = 2;
  int period_ = 480;
  int latency_ = 0;
  UINT32 buffer_frames_ = 0;
  IMMDeviceEnumerator* enumerator_ = nullptr;
  IMMDevice* device_ = nullptr;
  LPWSTR id_ = nullptr;
  IAudioClient* client_ = nullptr;
  IAudioRenderClient* render_ = nullptr;
};

}  // namespace

std::unique_ptr<Output> CreateDeviceOutput(bool silent) { return std::make_unique<WasapiOutput>(silent); }

}  // namespace veyra::sounds

#elif defined(__APPLE__)

#include <pthread.h>

#include "app/services/audio/coreaudio_output.h"

namespace veyra::sounds {

namespace {

// The I/O period asked of the device (CoreAudio's default is 512 frames,
// ~11 ms; most devices go down to 32).
constexpr int kBufferMs = 10;

// A CoreAudio AUHAL output (app/services/audio/coreaudio_output.h) on the
// system's sound-effects output, in the device's own rate (no
// conversion), event driven: every device cycle wakes Wait(). The ring
// holds two periods.
class CoreAudioSfxOutput final : public Output {
 public:
  explicit CoreAudioSfxOutput(bool silent) : silent_(silent) {}
  ~CoreAudioSfxOutput() override { Close(); }

  bool Open(std::string* error) override {
    audio::CoreAudioOutput::Options options;
    options.system_output = true;
    options.sample_rate = 0;  // The device's rate.
    options.buffer_ms = kBufferMs;
    options.ring_ms = 0;  // Two periods.
    options.silent = silent_;
    options.signal_each_cycle = true;
    options.lost_on_rate_change = true;  // Reopen at the new rate.
    out_ = audio::CoreAudioOutput::Open(options, error);
    if (!out_) return false;
    // The writer has one period to refill: the macOS counterpart of the
    // MMCSS "Audio" class (the I/O thread itself is CoreAudio's).
    pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0);
    return true;
  }

  int sample_rate() const override { return out_ ? out_->sample_rate() : 48000; }
  int period_frames() const override { return out_ ? out_->period_frames() : 480; }
  int stream_latency_frames() const override { return out_ ? out_->latency_frames() : 0; }

  int Writable() override { return !out_ || out_->lost() ? -1 : out_->writable(); }
  int Queued() override { return !out_ || out_->lost() ? -1 : out_->queued(); }

  bool Write(const float* stereo, int frames) override {
    if (!out_ || out_->lost()) return false;
    if (frames <= 0) return true;
    return out_->Write(stereo, frames) == frames;
  }

  bool Start() override { return out_ && !out_->lost() && out_->Start(); }
  void Stop() override {
    if (out_) out_->Stop();
  }
  void Wait(int timeout_ms) override {
    if (out_) out_->Wait(timeout_ms);
  }
  void Wake() override {
    if (out_) out_->Wake();
  }
  void Close() override { out_.reset(); }
  bool is_device() const override { return out_ != nullptr; }
  bool StillDefault() override { return out_ && out_->StillDefault(); }

 private:
  const bool silent_;
  std::unique_ptr<audio::CoreAudioOutput> out_;
};

}  // namespace

std::unique_ptr<Output> CreateDeviceOutput(bool silent) { return std::make_unique<CoreAudioSfxOutput>(silent); }

}  // namespace veyra::sounds

#else  // Neither Windows nor macOS.

namespace veyra::sounds {

namespace {

// No output on other platforms.
class UnavailableOutput final : public Output {
 public:
  bool Open(std::string* error) override {
    *error = "Sound effects are not available on this platform";
    return false;
  }
  int sample_rate() const override { return 48000; }
  int period_frames() const override { return 480; }
  int Writable() override { return -1; }
  int Queued() override { return -1; }
  bool Write(const float*, int) override { return false; }
  bool Start() override { return false; }
  void Stop() override {}
  void Wait(int) override {}
  void Wake() override {}
  void Close() override {}
  bool is_device() const override { return false; }
};

}  // namespace

std::unique_ptr<Output> CreateDeviceOutput(bool) { return std::make_unique<UnavailableOutput>(); }

}  // namespace veyra::sounds

#endif
