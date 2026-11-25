// A single-producer, single-consumer ring of interleaved stereo float
// frames: the bridge between a push-style audio writer (the ambient player's
// and the UI sound player's audio threads write when the output wants
// audio) and a pull-style device callback (CoreAudio's I/O thread asks for
// frames, app/services/audio/coreaudio_output.h).
//
// Lock-free and allocation-free after construction: Pop() is safe on a
// real-time thread. One thread pushes, one thread pops; size() and
// writable() may be read from either (a snapshot). Reset() only while the
// consumer is not running (the output is stopped).
//
// Covers: AMB-010, SFX-004

#pragma once

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <vector>

namespace veyra::audio {

class StereoRing {
 public:
  explicit StereoRing(int capacity_frames)
      : capacity_(std::max(1, capacity_frames)), data_(static_cast<size_t>(capacity_) * 2, 0.0f) {}
  StereoRing(const StereoRing&) = delete;
  StereoRing& operator=(const StereoRing&) = delete;

  int capacity() const { return capacity_; }
  // Frames queued (pushed, not popped yet).
  int size() const {
    const uint64_t w = write_.load(std::memory_order_acquire);
    const uint64_t r = read_.load(std::memory_order_acquire);
    return w > r ? static_cast<int>(std::min<uint64_t>(w - r, static_cast<uint64_t>(capacity_))) : 0;
  }
  int writable() const { return capacity_ - size(); }

  // Producer: copies up to |frames| frames (silence if |interleaved| is
  // null). Returns the frames taken (fewer when the ring is full).
  int Push(const float* interleaved, int frames) {
    if (frames <= 0) return 0;
    const uint64_t w = write_.load(std::memory_order_relaxed);
    const uint64_t r = read_.load(std::memory_order_acquire);
    const int room = capacity_ - static_cast<int>(w - r);
    const int n = std::min(frames, room);
    if (n <= 0) return 0;
    const int start = static_cast<int>(w % static_cast<uint64_t>(capacity_));
    const int first = std::min(n, capacity_ - start);
    Copy(data_.data() + static_cast<size_t>(start) * 2, interleaved, first);
    if (n > first) Copy(data_.data(), interleaved ? interleaved + static_cast<size_t>(first) * 2 : nullptr, n - first);
    write_.store(w + static_cast<uint64_t>(n), std::memory_order_release);
    return n;
  }

  // Consumer: moves up to |frames| frames to |out|. Returns the frames
  // given (fewer when the ring runs dry; the rest of |out| is untouched).
  int Pop(float* out, int frames) {
    if (frames <= 0) return 0;
    const uint64_t r = read_.load(std::memory_order_relaxed);
    const uint64_t w = write_.load(std::memory_order_acquire);
    const int n = std::min(frames, static_cast<int>(w - r));
    if (n <= 0) return 0;
    const int start = static_cast<int>(r % static_cast<uint64_t>(capacity_));
    const int first = std::min(n, capacity_ - start);
    std::memcpy(out, data_.data() + static_cast<size_t>(start) * 2, static_cast<size_t>(first) * 2 * sizeof(float));
    if (n > first) {
      std::memcpy(out + static_cast<size_t>(first) * 2, data_.data(),
                  static_cast<size_t>(n - first) * 2 * sizeof(float));
    }
    read_.store(r + static_cast<uint64_t>(n), std::memory_order_release);
    return n;
  }

  // Drops everything queued. Only while nothing pops.
  void Reset() { read_.store(write_.load(std::memory_order_acquire), std::memory_order_release); }

 private:
  static void Copy(float* to, const float* from, int frames) {
    const size_t bytes = static_cast<size_t>(frames) * 2 * sizeof(float);
    if (from) {
      std::memcpy(to, from, bytes);
    } else {
      std::memset(to, 0, bytes);
    }
  }

  const int capacity_;
  std::vector<float> data_;
  // Frames ever pushed / popped (64-bit: never wraps).
  std::atomic<uint64_t> write_{0};
  std::atomic<uint64_t> read_{0};
};

}  // namespace veyra::audio
