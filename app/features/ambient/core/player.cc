#include "app/features/ambient/core/player.h"

#include <algorithm>
#include <chrono>
#include <vector>

#include "app/features/ambient/core/mixer.h"

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <pthread.h>
#include <time.h>
#endif

#if defined(_M_X64) || defined(__x86_64__) || defined(_M_IX86) || defined(__i386__)
#include <xmmintrin.h>
#define VEYRA_AMBIENT_SSE 1
#endif

namespace veyra::ambient {

namespace {

// The thread wakes at least this often (the sink keeps ~120 ms queued).
constexpr int kWaitMs = 40;
// Frames rendered per call into the sink.
constexpr int kChunk = 2048;
// Attempts to open a device again after it was lost, and the pause between.
constexpr int kReopenAttempts = 5;
constexpr int kReopenDelayMs = 300;
// Queued audio played out when the thread ends after a fade-out.
constexpr int kDrainMs = 200;

double ThreadCpuSeconds() {
#if defined(_WIN32)
  FILETIME created, exited, kernel, user;
  if (!GetThreadTimes(GetCurrentThread(), &created, &exited, &kernel, &user)) return 0;
  auto to100ns = [](const FILETIME& f) {
    return (static_cast<uint64_t>(f.dwHighDateTime) << 32) | f.dwLowDateTime;
  };
  return static_cast<double>(to100ns(kernel) + to100ns(user)) / 1e7;
#else
  timespec ts{};
  if (clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts) != 0) return 0;
  return static_cast<double>(ts.tv_sec) + static_cast<double>(ts.tv_nsec) / 1e9;
#endif
}

void PrepareAudioThread() {
#if defined(VEYRA_AMBIENT_SSE)
  // Denormals (decaying filter tails) would cost hundreds of cycles each.
  _mm_setcsr(_mm_getcsr() | 0x8040);  // FTZ | DAZ.
#endif
#if defined(_WIN32)
  SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);
  SetThreadDescription(GetCurrentThread(), L"VeyraAmbientAudio");
#elif defined(__APPLE__)
  pthread_setname_np("VeyraAmbientAudio");
  // Above the default, like THREAD_PRIORITY_ABOVE_NORMAL on Windows.
  pthread_set_qos_class_self_np(QOS_CLASS_USER_INITIATED, 0);
#else
  pthread_setname_np(pthread_self(), "VeyraAmbientAudio");
#endif
}

}  // namespace

Player::Player(SinkFactory factory) : factory_(std::move(factory)) {}

Player::~Player() { StopNow(); }

void Player::Play(const Mix& mix, int fade_ms) {
  {
    std::lock_guard<std::mutex> lock(mutex_);
    mix_ = mix;
    ++mix_version_;
    fade_target_ = 1;
    fade_ms_ = std::max(0, fade_ms);
    ++fade_version_;
    stop_when_silent_ = false;
    if (thread_.joinable() && !ending_) {
      if (sink_) sink_->Wake();
      return;
    }
  }
  // Not running, or ended by itself and not reaped yet.
  if (thread_.joinable()) thread_.join();
  {
    std::lock_guard<std::mutex> lock(mutex_);
    ending_ = false;
    exit_now_ = false;
    error_.clear();
  }
  thread_alive_.store(true);
  frames_.store(0);
  thread_ = std::thread(&Player::Run, this);
}

void Player::SetMix(const Mix& mix) {
  std::lock_guard<std::mutex> lock(mutex_);
  mix_ = mix;
  ++mix_version_;
}

void Player::SetDuck(float gain, int ms) {
  std::lock_guard<std::mutex> lock(mutex_);
  duck_target_ = std::clamp(gain, 0.0f, 1.0f);
  duck_ms_ = std::max(0, ms);
  ++duck_version_;
}

void Player::Stop(int fade_ms) {
  std::lock_guard<std::mutex> lock(mutex_);
  if (!thread_.joinable() || ending_) return;
  fade_target_ = 0;
  fade_ms_ = std::max(0, fade_ms);
  ++fade_version_;
  stop_when_silent_ = true;
  if (sink_) sink_->Wake();
}

void Player::StopNow() {
  {
    std::lock_guard<std::mutex> lock(mutex_);
    exit_now_ = true;
    if (sink_) sink_->Wake();
  }
  if (thread_.joinable()) thread_.join();
  thread_alive_.store(false);
}

bool Player::Reap() {
  {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!thread_.joinable() || !ending_) return false;
  }
  thread_.join();
  return true;
}

bool Player::running() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return thread_.joinable() && !ending_;
}

bool Player::playing() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return thread_.joinable() && !ending_ && !stop_when_silent_;
}

std::string Player::error() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return error_;
}

Player::Stats Player::stats() const {
  Stats s;
  s.thread_alive = thread_alive_.load();
  s.device_open = device_open_.load();
  s.sink_open = sink_open_.load();
  s.sample_rate = sample_rate_.load();
  s.frames = frames_.load();
  s.peak = peak_.load();
  s.non_finite = non_finite_.load();
  s.underruns = underruns_.load();
  s.fade_gain = fade_gain_.load();
  s.duck_gain = duck_gain_.load();
  s.layers = layers_.load();
  s.device_reopens = reopens_.load();
  s.cpu_seconds = cpu_seconds_.load();
  return s;
}

void Player::Run() {
  PrepareAudioThread();
  std::unique_ptr<Sink> sink;
  std::unique_ptr<Mixer> mixer;
  std::vector<float> buffer(static_cast<size_t>(kChunk) * 2);
  uint64_t seen_mix = 0, seen_duck = 0, seen_fade = 0;
  bool first = true;
  bool stop_when_silent = false;
  Mix mix;
  float duck_target = 1;
  float fade_target = 0;
  bool ended_by_itself = false;
  EndReason reason = EndReason::kFadedOut;
  auto last_cpu = std::chrono::steady_clock::now();

  auto open_sink = [&]() -> bool {
    std::unique_ptr<Sink> s = factory_ ? factory_() : nullptr;
    std::string error;
    if (!s || !s->Open(&error)) {
      std::lock_guard<std::mutex> lock(mutex_);
      error_ = error.empty() ? "Audio output is not available" : error;
      return false;
    }
    {
      std::lock_guard<std::mutex> lock(mutex_);
      sink_ = s.get();
    }
    sink = std::move(s);
    device_open_.store(sink->is_device());
    sink_open_.store(true);
    sample_rate_.store(sink->sample_rate());
    return true;
  };
  auto close_sink = [&](int drain_ms) {
    if (!sink) return;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      sink_ = nullptr;
    }
    underruns_.fetch_add(sink->underruns());
    sink->Close(drain_ms);
    sink.reset();
    device_open_.store(false);
    sink_open_.store(false);
  };

  if (!open_sink()) {
    ended_by_itself = true;
    reason = EndReason::kDeviceError;
  } else {
    mixer = std::make_unique<Mixer>(static_cast<float>(sink->sample_rate()));
  }

  while (mixer) {
    int writable = sink->Wait(kWaitMs);
    // Pick up what the owner changed.
    bool new_mix = false, new_duck = false, new_fade = false;
    int duck_ms = 0, fade_ms = 0;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      if (exit_now_) break;
      if (first || mix_version_ != seen_mix) {
        mix = mix_;
        seen_mix = mix_version_;
        new_mix = true;
      }
      if (first || duck_version_ != seen_duck) {
        duck_target = duck_target_;
        duck_ms = first ? 0 : duck_ms_;
        seen_duck = duck_version_;
        new_duck = true;
      }
      if (first || fade_version_ != seen_fade) {
        fade_target = fade_target_;
        fade_ms = fade_ms_;
        stop_when_silent = stop_when_silent_;
        seen_fade = fade_version_;
        new_fade = true;
      }
    }
    first = false;
    if (new_mix) mixer->SetMix(mix);
    if (new_duck) mixer->DuckTo(duck_target, duck_ms);
    if (new_fade) mixer->FadeTo(fade_target, fade_ms);

    // Render what the sink wants.
    bool lost = writable < 0;
    while (!lost && writable > 0) {
      const int n = std::min(writable, kChunk);
      mixer->Render(buffer.data(), n, 2);
      if (!sink->Write(buffer.data(), n)) {
        lost = true;
        break;
      }
      frames_.fetch_add(static_cast<uint64_t>(n));
      writable -= n;
    }

    if (lost) {
      // The device went away: open the (new) default device again.
      const float fade_gain = mixer->fade_gain();
      close_sink(0);
      bool reopened = false;
      for (int attempt = 0; attempt < kReopenAttempts && !reopened; ++attempt) {
        std::this_thread::sleep_for(std::chrono::milliseconds(kReopenDelayMs));
        {
          std::lock_guard<std::mutex> lock(mutex_);
          if (exit_now_) break;
        }
        reopened = open_sink();
      }
      if (!reopened) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!exit_now_) {
          ended_by_itself = true;
          reason = EndReason::kDeviceError;
        }
        break;
      }
      reopens_.fetch_add(1);
      if (static_cast<float>(sink->sample_rate()) != mixer->sample_rate()) {
        mixer = std::make_unique<Mixer>(static_cast<float>(sink->sample_rate()));
        mixer->SetMix(mix);
        mixer->SetFade(fade_gain);
        mixer->FadeTo(fade_target, 300);
        mixer->DuckTo(duck_target, 0);
      }
      continue;
    }

    // Numbers for stats() (cheap atomics, once per wake-up).
    if (reset_peak_.exchange(false)) mixer->ResetPeak();
    peak_.store(mixer->peak());
    non_finite_.store(mixer->non_finite());
    fade_gain_.store(mixer->fade_gain());
    duck_gain_.store(mixer->duck_gain());
    layers_.store(static_cast<int>(mixer->layer_count()));
    const auto now = std::chrono::steady_clock::now();
    if (now - last_cpu > std::chrono::seconds(1)) {
      cpu_seconds_.store(ThreadCpuSeconds());
      last_cpu = now;
    }

    // Faded out after Stop(): end, unless Play() came in meanwhile.
    if (stop_when_silent && !mixer->fading() && mixer->fade_gain() <= 0.0f) {
      std::lock_guard<std::mutex> lock(mutex_);
      if (fade_version_ == seen_fade && !exit_now_) {
        ending_ = true;
        ended_by_itself = true;
        reason = EndReason::kFadedOut;
        break;
      }
    }
  }

  bool exit_now = false;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    exit_now = exit_now_;
  }
  close_sink(exit_now ? 0 : kDrainMs);
  mixer.reset();
  cpu_seconds_.store(ThreadCpuSeconds());
  fade_gain_.store(0);
  layers_.store(0);
  if (ended_by_itself) {
    {
      std::lock_guard<std::mutex> lock(mutex_);
      ending_ = true;
    }
    thread_alive_.store(false);
    if (ended_) ended_(reason);
  } else {
    thread_alive_.store(false);
  }
}

void Player::Wake() {
  std::lock_guard<std::mutex> lock(mutex_);
  if (sink_) sink_->Wake();
}

}  // namespace veyra::ambient
