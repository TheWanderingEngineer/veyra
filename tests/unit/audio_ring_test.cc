// Covers: AMB-010, SFX-004 (the ring between the audio threads and a pull
// style device callback, and the device-period helpers of the macOS output)

#include "app/services/audio/stereo_ring.h"

#include <algorithm>
#include <atomic>
#include <thread>
#include <vector>

#include "app/services/audio/coreaudio_output.h"
#include "tests/gtest/include/gtest/gtest.h"

namespace veyra::audio {
namespace {

std::vector<float> Frames(int first, int count) {
  std::vector<float> v;
  for (int i = 0; i < count; ++i) {
    v.push_back(static_cast<float>(first + i));
    v.push_back(-static_cast<float>(first + i));
  }
  return v;
}

TEST(StereoRing, PushPopKeepsOrderAcrossTheWrap) {
  StereoRing ring(5);
  EXPECT_EQ(ring.capacity(), 5);
  EXPECT_EQ(ring.size(), 0);
  EXPECT_EQ(ring.writable(), 5);
  int next_in = 0, next_out = 0;
  for (int round = 0; round < 20; ++round) {
    const int n = 1 + round % 4;
    const std::vector<float> in = Frames(next_in, n);
    ASSERT_EQ(ring.Push(in.data(), n), n);
    next_in += n;
    EXPECT_EQ(ring.size(), n);
    std::vector<float> out(static_cast<size_t>(n) * 2, 99.0f);
    ASSERT_EQ(ring.Pop(out.data(), n), n);
    for (int i = 0; i < n; ++i) {
      EXPECT_EQ(out[2 * i], static_cast<float>(next_out + i));
      EXPECT_EQ(out[2 * i + 1], -static_cast<float>(next_out + i));
    }
    next_out += n;
    EXPECT_EQ(ring.size(), 0);
  }
}

TEST(StereoRing, FullAndDryAreBounded) {
  StereoRing ring(4);
  const std::vector<float> in = Frames(1, 6);
  EXPECT_EQ(ring.Push(in.data(), 6), 4);  // Only what fits.
  EXPECT_EQ(ring.writable(), 0);
  EXPECT_EQ(ring.Push(in.data(), 1), 0);
  std::vector<float> out(12, 7.0f);
  EXPECT_EQ(ring.Pop(out.data(), 6), 4);  // Only what is there.
  EXPECT_EQ(out[6], 4.0f);
  EXPECT_EQ(out[8], 7.0f);  // The rest is untouched.
  EXPECT_EQ(ring.Pop(out.data(), 1), 0);
  EXPECT_EQ(ring.Push(in.data(), 0), 0);
  EXPECT_EQ(ring.Push(in.data(), -3), 0);
  EXPECT_EQ(ring.Pop(out.data(), -1), 0);
}

TEST(StereoRing, NullPushIsSilenceAndResetDrops) {
  StereoRing ring(8);
  const std::vector<float> in = Frames(5, 3);
  ring.Push(in.data(), 3);
  ring.Reset();
  EXPECT_EQ(ring.size(), 0);
  EXPECT_EQ(ring.writable(), 8);
  EXPECT_EQ(ring.Push(nullptr, 7), 7);  // Wraps: silence on both sides.
  std::vector<float> out(14, 1.0f);
  EXPECT_EQ(ring.Pop(out.data(), 7), 7);
  for (float v : out) EXPECT_EQ(v, 0.0f);
}

TEST(StereoRing, ProducerAndConsumerThreadsSeeEveryFrameOnce) {
  StereoRing ring(64);
  constexpr int kTotal = 200000;
  std::atomic<bool> bad{false};
  std::thread consumer([&] {
    std::vector<float> out(2 * 37);
    int expect = 0;
    while (expect < kTotal) {
      const int n = ring.Pop(out.data(), 37);
      for (int i = 0; i < n; ++i) {
        if (out[2 * i] != static_cast<float>(expect) || out[2 * i + 1] != -static_cast<float>(expect)) bad = true;
        ++expect;
      }
      if (!n) std::this_thread::yield();
    }
  });
  int next = 0;
  while (next < kTotal) {
    const int want = std::min(1 + next % 50, kTotal - next);
    const std::vector<float> in = Frames(next, want);
    const int n = ring.Push(in.data(), want);
    next += n;
    if (n < want) std::this_thread::yield();
  }
  consumer.join();
  EXPECT_FALSE(bad.load());
  EXPECT_EQ(ring.size(), 0);
}

TEST(CoreAudioHelpers, BufferFramesFollowTheWishWithinTheDeviceRange) {
  EXPECT_EQ(PickBufferFrames(48000, 10, 0, 0), 480);
  EXPECT_EQ(PickBufferFrames(44100, 10, 15, 4096), 441);
  EXPECT_EQ(PickBufferFrames(48000, 10, 512, 4096), 512);   // Device minimum.
  EXPECT_EQ(PickBufferFrames(96000, 100, 15, 4096), 4096);  // Device maximum.
  EXPECT_EQ(PickBufferFrames(48000, 0, 0, 0), 32);          // Never below 32.
  EXPECT_EQ(PickBufferFrames(-1, -5, 0, 0), 32);
}

TEST(CoreAudioHelpers, ConvertFramesRoundsUp) {
  EXPECT_EQ(ConvertFrames(512, 44100, 48000), 558);  // 557.3
  EXPECT_EQ(ConvertFrames(480, 48000, 48000), 480);
  EXPECT_EQ(ConvertFrames(480, 48000, 44100), 441);
  EXPECT_EQ(ConvertFrames(1, 192000, 8000), 1);
  EXPECT_EQ(ConvertFrames(0, 48000, 44100), 0);
  EXPECT_EQ(ConvertFrames(100, 0, 44100), 0);
  EXPECT_EQ(ConvertFrames(100, 48000, 0), 0);
  EXPECT_EQ(ConvertFrames(int64_t{48000} * 3600, 48000, 44100), 44100 * 3600);  // No overflow.
}

}  // namespace
}  // namespace veyra::audio
