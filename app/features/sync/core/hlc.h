// Hybrid Logical Clock of docs/SYNC_PROTOCOL.md 5: hlc = physical_ms << 16 | counter. Same rules as the
// Go reference (syncclient.HLC). Not thread-safe (the engine uses it on the UI thread).
// Covers: SYNC-008

#pragma once

#include <cstdint>
#include <functional>
#include <string_view>

namespace veyra::sync {

class Hlc {
 public:
  explicit Hlc(std::function<int64_t()> now_ms) : now_ms_(std::move(now_ms)) {}

  // A new value for a local event, greater than every value issued or observed.
  uint64_t Tick();
  // Merges a received value. Values more than 24 h ahead of the wall clock are ignored for the
  // clock (still merged by the caller); returns false for those.
  bool Observe(uint64_t remote);

  uint64_t last() const { return last_; }
  void Restore(uint64_t last) {
    if (last > last_) last_ = last;
  }

  // (a, device_a) wins over (b, device_b): higher HLC, ties broken by device ID bytewise.
  static bool Newer(uint64_t a, std::string_view da, uint64_t b, std::string_view db) {
    return a != b ? a > b : da > db;
  }

 private:
  uint64_t Wall() const { return static_cast<uint64_t>(now_ms_()); }
  std::function<int64_t()> now_ms_;
  uint64_t last_ = 0;
};

}  // namespace veyra::sync
