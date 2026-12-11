// A token bucket for agent calls (AGT-009; CEF-free, unit tested): |rate| calls per second on average, bursts
// up to |burst|. Default 20/s, burst 40.

#pragma once

#include <cstdint>

namespace veyra::agent {

class RateLimiter {
 public:
  RateLimiter(double rate_per_s = 20, double burst = 40) : rate_(rate_per_s), burst_(burst), tokens_(burst) {}

  // True if a call may run now (takes one token).
  bool Take(int64_t now_ms) {
    if (last_ms_ >= 0 && now_ms > last_ms_) {
      tokens_ += (now_ms - last_ms_) * rate_ / 1000.0;
      if (tokens_ > burst_) tokens_ = burst_;
    }
    if (last_ms_ < 0 || now_ms > last_ms_) last_ms_ = now_ms;
    if (tokens_ < 1) return false;
    tokens_ -= 1;
    return true;
  }

 private:
  double rate_;
  double burst_;
  double tokens_;
  int64_t last_ms_ = -1;
};

}  // namespace veyra::agent
