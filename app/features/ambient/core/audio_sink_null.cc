// The null sink of app/features/ambient/core/audio_sink.h: consumes audio at
// real-time pace (so the player behaves as with a device: same wake-ups,
// same fades and timers) without opening any device.

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <mutex>

#include "app/features/ambient/core/audio_sink.h"

namespace veyra::ambient {

namespace {

constexpr int kQueueMs = 120;

class NullSink final : public Sink {
 public:
  explicit NullSink(int rate) : rate_(std::clamp(rate, 8000, 192000)) {}

  bool Open(std::string*) override {
    start_ = std::chrono::steady_clock::now();
    written_ = 0;
    return true;
  }
  int sample_rate() const override { return rate_; }

  int Wait(int max_wait_ms) override {
    {
      std::unique_lock<std::mutex> lock(mutex_);
      cv_.wait_for(lock, std::chrono::milliseconds(std::max(0, max_wait_ms)), [this] { return woken_; });
      woken_ = false;
    }
    const auto elapsed = std::chrono::steady_clock::now() - start_;
    const int64_t played =
        std::chrono::duration_cast<std::chrono::microseconds>(elapsed).count() * rate_ / 1000000;
    const int64_t queued_target = played + static_cast<int64_t>(rate_) * kQueueMs / 1000;
    return static_cast<int>(std::clamp<int64_t>(queued_target - written_, 0, rate_));
  }

  bool Write(const float*, int frames) override {
    written_ += frames;
    return true;
  }
  void Close(int) override {}
  void Wake() override {
    {
      std::lock_guard<std::mutex> lock(mutex_);
      woken_ = true;
    }
    cv_.notify_one();
  }
  bool is_device() const override { return false; }

 private:
  const int rate_;
  std::chrono::steady_clock::time_point start_;
  int64_t written_ = 0;
  std::mutex mutex_;
  std::condition_variable cv_;
  bool woken_ = false;
};

}  // namespace

std::unique_ptr<Sink> CreateNullSink(int sample_rate) { return std::make_unique<NullSink>(sample_rate); }

}  // namespace veyra::ambient
