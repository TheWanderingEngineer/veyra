// The null output of app/features/sounds/core/sfx_output.h: behaves like an
// event-driven device with a 10 ms period and a two-period buffer, at real
// time, without any device.

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <mutex>

#include "app/features/sounds/core/sfx_output.h"

namespace veyra::sounds {

namespace {

class NullOutput final : public Output {
 public:
  explicit NullOutput(int rate) : rate_(std::clamp(rate, 8000, 192000)), period_(rate_ / 100) {}

  bool Open(std::string*) override { return true; }
  int sample_rate() const override { return rate_; }
  int period_frames() const override { return period_; }

  int Writable() override { return std::max(0, 2 * period_ - Queued()); }
  int Queued() override {
    if (!running_) return static_cast<int>(written_);
    const int64_t played = Played();
    return static_cast<int>(std::clamp<int64_t>(written_ - played, 0, 2 * period_));
  }
  bool Write(const float*, int frames) override {
    if (running_) {
      // An underrun: the played position cannot pass what was written.
      const int64_t played = Played();
      if (played > written_) {
        base_ += played - written_;
      }
    }
    written_ += frames;
    return true;
  }
  bool Start() override {
    if (running_) return true;
    running_ = true;
    start_ = std::chrono::steady_clock::now();
    base_ = 0;
    return true;
  }
  void Stop() override {
    running_ = false;
    written_ = 0;
  }
  void Wait(int timeout_ms) override {
    std::unique_lock<std::mutex> lock(mutex_);
    auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(std::max(0, timeout_ms));
    if (running_) {
      // The next period boundary.
      const int64_t played = Played();
      const int64_t next = (played / period_ + 1) * period_;
      const auto at = start_ + std::chrono::microseconds((next + base_) * 1000000 / rate_);
      until = std::min(until, at);
    }
    cv_.wait_until(lock, until, [this] { return woken_; });
    woken_ = false;
  }
  void Wake() override {
    {
      std::lock_guard<std::mutex> lock(mutex_);
      woken_ = true;
    }
    cv_.notify_one();
  }
  void Close() override { Stop(); }
  bool is_device() const override { return false; }

 private:
  int64_t Played() const {
    const auto elapsed = std::chrono::steady_clock::now() - start_;
    return std::chrono::duration_cast<std::chrono::microseconds>(elapsed).count() * rate_ / 1000000 - base_;
  }

  const int rate_;
  const int period_;
  bool running_ = false;
  int64_t written_ = 0;
  int64_t base_ = 0;  // Frames of underrun skipped.
  std::chrono::steady_clock::time_point start_;
  std::mutex mutex_;
  std::condition_variable cv_;
  bool woken_ = false;
};

}  // namespace

std::unique_ptr<Output> CreateNullOutput(int sample_rate) { return std::make_unique<NullOutput>(sample_rate); }

}  // namespace veyra::sounds
