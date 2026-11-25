#include "app/features/sounds/core/sfx_player.h"

#include <algorithm>
#include <chrono>
#include <vector>

#include "app/features/sounds/core/sfx_synth.h"

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <time.h>
#endif

namespace veyra::sounds {

namespace {

constexpr int kChunk = 1024;              // Frames rendered at once.
constexpr int64_t kRetryUs = 5'000'000;   // After an output failed to open.
constexpr int kTailMs = 80;               // Silence before the stream stops.
constexpr int64_t kDefaultCheckUs = 1'000'000;  // Idle this long: check the default device.

double ThreadCpuSeconds() {
#if defined(_WIN32)
  FILETIME created, exited, kernel, user;
  if (!GetThreadTimes(GetCurrentThread(), &created, &exited, &kernel, &user)) return 0;
  auto seconds = [](const FILETIME& f) {
    return static_cast<double>((static_cast<uint64_t>(f.dwHighDateTime) << 32) | f.dwLowDateTime) * 1e-7;
  };
  return seconds(kernel) + seconds(user);
#else
  timespec ts{};
  if (clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts) != 0) return 0;
  return static_cast<double>(ts.tv_sec) + static_cast<double>(ts.tv_nsec) / 1e9;
#endif
}

void StoreMax(std::atomic<double>& a, double v) {
  double cur = a.load();
  while (v > cur && !a.compare_exchange_weak(cur, v)) {
  }
}

}  // namespace

Player::Player(OutputFactory factory) : factory_(std::move(factory)) {}

Player::~Player() { Close(); }

int64_t Player::NowUs() {
  return std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

void Player::StartThread() {
  if (thread_.joinable()) thread_.join();  // Ended by itself (or ending now).
  {
    std::lock_guard<std::mutex> lock(mutex_);
    exit_ = false;
  }
  thread_ended_.store(false);
  thread_ = std::thread(&Player::Run, this);
}

bool Player::Play(Event e, Pack pack, float gain) {
  if (!(gain > 0)) return false;
  bool restart = false;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    if (failed_at_us_ && NowUs() - failed_at_us_ < kRetryUs) return false;
    if (queued_ >= kQueueSize) return false;
    queue_[queued_++] = {e, pack, std::min(gain, 1.0f), NowUs()};
    if (thread_ended_.load()) {
      restart = true;
    } else if (output_) {
      output_->Wake();
    }
  }
  if (restart) StartThread();
  return true;
}

void Player::Warm() {
  {
    std::lock_guard<std::mutex> lock(mutex_);
    if (failed_at_us_ && NowUs() - failed_at_us_ < kRetryUs) return;
  }
  if (thread_ended_.load()) StartThread();
}

void Player::Close() {
  {
    std::lock_guard<std::mutex> lock(mutex_);
    exit_ = true;
    queued_ = 0;
    if (output_) output_->Wake();
  }
  if (thread_.joinable()) thread_.join();
}

std::string Player::error() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return error_;
}

Player::Stats Player::stats() const {
  Stats s;
  s.thread_alive = !thread_ended_.load();
  s.output_open = output_open_.load();
  s.device = device_.load();
  s.running = running_.load();
  s.sample_rate = sample_rate_.load();
  s.period_frames = period_.load();
  s.triggers = triggers_.load();
  s.frames = frames_.load();
  s.starts = starts_.load();
  s.opens = opens_.load();
  s.open_failures = open_failures_.load();
  s.peak = peak_.load();
  s.non_finite = non_finite_.load();
  s.max_voices = max_voices_.load();
  s.stolen = stolen_.load();
  s.choked = choked_.load();
  s.last_latency_ms = last_latency_ms_.load();
  s.max_latency_ms = max_latency_ms_.load();
  s.cpu_seconds = cpu_seconds_.load();
  return s;
}

void Player::Run() {
  std::unique_ptr<Output> out;
  std::unique_ptr<Synth> synth;
  std::vector<float> buf(2 * kChunk);
  bool running = false;
  int64_t idle_since = NowUs();
  int tail = 0;
  int64_t pending_since = 0;  // Trigger time of a sound not written yet.

  auto close = [&] {
    if (out) {
      {
        std::lock_guard<std::mutex> lock(mutex_);
        output_ = nullptr;
      }
      out->Close();
      out.reset();
    }
    running = false;
    running_.store(false);
    output_open_.store(false);
    device_.store(false);
  };
  auto open = [&]() -> bool {
    out = factory_();
    std::string error;
    if (!out || !out->Open(&error)) {
      out.reset();
      std::lock_guard<std::mutex> lock(mutex_);
      error_ = error.empty() ? "The audio output is not available" : error;
      failed_at_us_ = NowUs();
      queued_ = 0;  // Late sounds are worse than none.
      open_failures_.fetch_add(1);
      return false;
    }
    {
      std::lock_guard<std::mutex> lock(mutex_);
      output_ = out.get();
      error_.clear();
      failed_at_us_ = 0;
    }
    opens_.fetch_add(1);
    output_open_.store(true);
    device_.store(out->is_device());
    sample_rate_.store(out->sample_rate());
    period_.store(out->period_frames());
    if (!synth || synth->sample_rate() != static_cast<float>(out->sample_rate())) {
      synth = std::make_unique<Synth>(static_cast<float>(out->sample_rate()));
    }
    return true;
  };
  auto write = [&](int frames) -> bool {
    while (frames > 0) {
      const int n = std::min(frames, kChunk);
      synth->Render(buf.data(), n);
      if (!out->Write(buf.data(), n)) return false;
      frames_.fetch_add(static_cast<uint64_t>(n));
      frames -= n;
    }
    if (reset_peak_.exchange(false)) synth->ResetPeak();
    peak_.store(synth->peak());
    non_finite_.store(synth->non_finite());
    stolen_.store(synth->voices_stolen());
    choked_.store(synth->voices_choked());
    return true;
  };
  auto latency = [&](int queued_before) {
    if (!pending_since) return;
    const double ms = static_cast<double>(NowUs() - pending_since) / 1000.0 +
                      1000.0 * (queued_before + out->stream_latency_frames()) / out->sample_rate();
    last_latency_ms_.store(ms);
    StoreMax(max_latency_ms_, ms);
    pending_since = 0;
  };

  bool ok = open();
  if (ok) {
    // The first start of a new stream wakes the audio engine's endpoint
    // (~80 ms measured). When nothing waits yet (Warm()), pay that now with
    // a period of silence, so the first real sound starts at once.
    bool waiting = false;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      waiting = queued_ > 0;
    }
    const int w = waiting ? 0 : out->Writable();
    if (w > 0) {
      std::fill(buf.begin(), buf.end(), 0.0f);
      for (int left = w; left > 0;) {
        const int n = std::min(left, kChunk);
        out->Write(buf.data(), n);
        left -= n;
      }
      if (out->Start()) {
        out->Wait(50);
        out->Stop();
      }
    }
  }
  while (ok) {
    Pending local[kQueueSize];
    int count = 0;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      if (exit_) break;
      count = queued_;
      std::copy(queue_, queue_ + count, local);
      queued_ = 0;
    }
    for (int i = 0; i < count; ++i) {
      synth->Trigger(local[i].event, local[i].pack, local[i].gain);
      triggers_.fetch_add(1);
      if (!pending_since) pending_since = local[i].at_us;
    }
    if (count) max_voices_.store(std::max(max_voices_.load(), synth->sounding_voices()));

    if (!running) {
      if (!synth->active()) {
        // Idle: wait for a sound; after a long silence, release everything.
        const int64_t idle_ms = (NowUs() - idle_since) / 1000;
        const int limit = idle_close_ms_.load();
        if (idle_ms >= limit) {
          std::lock_guard<std::mutex> lock(mutex_);
          if (queued_ == 0) {
            // From here on Play() starts a new thread (joining this one).
            thread_ended_.store(true);
            break;
          }
          continue;  // A sound just came in: play it.
        }
        out->Wait(static_cast<int>(std::min<int64_t>(limit - idle_ms, 1000)));
        continue;
      }
      // A sound after a pause: on the current default output.
      if (NowUs() - idle_since > kDefaultCheckUs && !out->StillDefault()) {
        close();
        if (!(ok = open())) break;
      }
      int w = out->Writable();
      if (w < 0) {
        close();
        if (!(ok = open())) break;
        w = out->Writable();
      }
      if (w > 0 && write(w) && out->Start()) {
        latency(0);
        running = true;
        running_.store(true);
        starts_.fetch_add(1);
        tail = 0;
      } else {
        // The device would not take audio: drop the sound, try again later.
        synth->ReleaseAll();
        close();
        if (!(ok = open())) break;
        idle_since = NowUs();
      }
      continue;
    }

    const int queued_before = out->Queued();
    const int w = out->Writable();
    if (w < 0 || queued_before < 0) {
      // Lost (unplugged, default changed, exclusive mode taken): reopen.
      close();
      if (!(ok = open())) break;
      idle_since = NowUs();
      continue;
    }
    if (w > 0) {
      if (!write(w)) {
        close();
        if (!(ok = open())) break;
        idle_since = NowUs();
        continue;
      }
      latency(queued_before);
      if (synth->active()) {
        tail = 0;
      } else if ((tail += w) >= out->sample_rate() * kTailMs / 1000) {
        out->Stop();
        running = false;
        running_.store(false);
        idle_since = NowUs();
        cpu_seconds_.store(ThreadCpuSeconds());
        continue;
      }
    }
    out->Wait(50);
  }
  close();
  cpu_seconds_.store(ThreadCpuSeconds());
  thread_ended_.store(true);
}

}  // namespace veyra::sounds
