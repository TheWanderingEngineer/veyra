// Covers: AMB-004 (layers, volumes, master), AMB-007 (fade in/out),
// AMB-008 (ducking gain), AMB-010 (player thread only while playing, null
// sink, device released after stop)

#include "app/features/ambient/core/mixer.h"

#include <algorithm>
#include <atomic>
#include <functional>
#include <chrono>
#include <cmath>
#include <thread>
#include <vector>

#include "app/features/ambient/core/player.h"
#include "tests/gtest/include/gtest/gtest.h"

namespace veyra::ambient {
namespace {

constexpr float kRate = 48000.0f;

Mix MakeMix(std::initializer_list<MixLayer> layers, float master = 1.0f) {
  Mix m;
  m.layers = layers;
  m.master = master;
  return m;
}

// RMS of |seconds| rendered as interleaved stereo.
double RenderRms(Mixer& mixer, float seconds, float* peak = nullptr) {
  const int frames = static_cast<int>(kRate * seconds);
  std::vector<float> buf(static_cast<size_t>(frames) * 2);
  mixer.Render(buf.data(), frames, 2);
  double sum = 0;
  float p = 0;
  for (float v : buf) {
    sum += static_cast<double>(v) * v;
    p = std::max(p, std::fabs(v));
  }
  if (peak) *peak = p;
  return std::sqrt(sum / static_cast<double>(buf.size()));
}

TEST(AmbientMixer, SilentUntilFadedInThenFollowsFade) {
  Mixer mixer(kRate);
  mixer.SetMix(MakeMix({{"pink", 1.0f}}));
  EXPECT_EQ(RenderRms(mixer, 0.2f), 0.0);  // Fade gain starts at 0.
  mixer.FadeTo(1, 500);
  EXPECT_TRUE(mixer.fading());
  RenderRms(mixer, 0.6f);
  EXPECT_FALSE(mixer.fading());
  EXPECT_EQ(mixer.fade_gain(), 1.0f);
  const double full = RenderRms(mixer, 1.0f);
  EXPECT_GT(full, 0.05);
  mixer.FadeTo(0, 300);
  RenderRms(mixer, 0.4f);
  EXPECT_EQ(mixer.fade_gain(), 0.0f);
  EXPECT_EQ(RenderRms(mixer, 0.1f), 0.0);
}

TEST(AmbientMixer, VolumesAndMasterScaleTheOutput) {
  Mixer mixer(kRate);
  mixer.FadeTo(1, 0);
  mixer.SetMix(MakeMix({{"brown", 1.0f}}, 1.0f));
  RenderRms(mixer, 0.5f);  // Let the volume glide settle.
  const double full = RenderRms(mixer, 2.0f);
  mixer.SetMix(MakeMix({{"brown", 0.5f}}, 1.0f));
  RenderRms(mixer, 0.5f);
  const double half_slider = RenderRms(mixer, 2.0f);
  // Squared taper: slider 0.5 -> gain 0.25 (-12 dB).
  EXPECT_NEAR(half_slider / full, 0.25, 0.05);
  mixer.SetMix(MakeMix({{"brown", 1.0f}}, 0.5f));
  RenderRms(mixer, 0.5f);
  EXPECT_NEAR(RenderRms(mixer, 2.0f) / full, 0.25, 0.05);
}

TEST(AmbientMixer, RemovedLayersFadeAndAreFreed) {
  Mixer mixer(kRate);
  mixer.FadeTo(1, 0);
  mixer.SetMix(MakeMix({{"rain", 0.8f}, {"wind", 0.5f}, {"fire", 0.5f}}));
  RenderRms(mixer, 0.1f);
  EXPECT_EQ(mixer.layer_count(), 3u);
  mixer.SetMix(MakeMix({{"rain", 0.8f}}));
  EXPECT_EQ(mixer.layer_count(), 3u);  // Still fading out.
  RenderRms(mixer, 1.5f);
  EXPECT_EQ(mixer.layer_count(), 1u);
  mixer.SetMix(Mix{});
  RenderRms(mixer, 1.5f);
  EXPECT_EQ(mixer.layer_count(), 0u);
  EXPECT_EQ(RenderRms(mixer, 0.1f), 0.0);
}

TEST(AmbientMixer, DuckingLowersAndRestores) {
  Mixer mixer(kRate);
  mixer.FadeTo(1, 0);
  mixer.SetMix(MakeMix({{"pink", 1.0f}}));
  RenderRms(mixer, 0.5f);
  const double full = RenderRms(mixer, 1.0f);
  mixer.DuckTo(0.2f, 600);
  RenderRms(mixer, 0.7f);
  EXPECT_NEAR(mixer.duck_gain(), 0.2f, 1e-6);
  EXPECT_NEAR(RenderRms(mixer, 1.0f) / full, 0.2, 0.04);
  mixer.DuckTo(1.0f, 1800);
  RenderRms(mixer, 0.9f);
  const float mid = mixer.duck_gain();
  EXPECT_GT(mid, 0.3f);
  EXPECT_LT(mid, 0.9f);
  RenderRms(mixer, 1.0f);
  EXPECT_EQ(mixer.duck_gain(), 1.0f);
}

TEST(AmbientMixer, LoudMixesStayBoundedAndFinite) {
  Mixer mixer(kRate);
  mixer.FadeTo(1, 0);
  Mix all;
  all.master = 1.0f;
  for (const char* id : {"storm", "rain", "wind", "waves", "stream", "fire", "crickets", "brown"}) {
    all.layers.push_back({id, 1.0f});
  }
  mixer.SetMix(all);
  float peak = 0;
  RenderRms(mixer, 30.0f, &peak);
  EXPECT_LE(peak, 1.0f);
  EXPECT_EQ(mixer.non_finite(), 0u);
  EXPECT_LE(mixer.peak(), 1.0f);
}

TEST(AmbientMixer, MonoAndMultichannelOutput) {
  Mixer mixer(kRate);
  mixer.FadeTo(1, 0);
  mixer.SetMix(MakeMix({{"white", 1.0f}}));
  std::vector<float> mono(1000), quad(4000);
  mixer.Render(mono.data(), 1000, 1);
  mixer.Render(quad.data(), 1000, 4);
  bool rear_silent = true, front_sound = false;
  for (int i = 0; i < 1000; ++i) {
    rear_silent = rear_silent && quad[i * 4 + 2] == 0 && quad[i * 4 + 3] == 0;
    front_sound = front_sound || quad[i * 4] != 0;
  }
  EXPECT_TRUE(rear_silent);
  EXPECT_TRUE(front_sound);
}

// --------------------------------------------------------------------------
// Player with the null sink: real threads, no device.

bool WaitFor(const std::function<bool()>& done, int ms) {
  const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
  while (std::chrono::steady_clock::now() < until) {
    if (done()) return true;
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  return done();
}

TEST(AmbientPlayer, NoThreadUntilPlayAndNoneAfterStop) {
  std::atomic<int> ended{0};
  Player player([] { return CreateNullSink(48000); });
  player.SetEndedCallback([&](Player::EndReason reason) {
    EXPECT_EQ(reason, Player::EndReason::kFadedOut);
    ++ended;
  });
  EXPECT_FALSE(player.stats().thread_alive);
  EXPECT_FALSE(player.running());

  player.Play(MakeMix({{"rain", 0.7f}, {"wind", 0.3f}}), 100);
  EXPECT_TRUE(player.running());
  EXPECT_TRUE(player.playing());
  ASSERT_TRUE(WaitFor([&] { return player.stats().fade_gain >= 1.0f; }, 2000));
  std::this_thread::sleep_for(std::chrono::milliseconds(500));
  Player::Stats s = player.stats();
  EXPECT_TRUE(s.thread_alive);
  EXPECT_TRUE(s.sink_open);
  EXPECT_FALSE(s.device_open);  // Null sink: no device.
  EXPECT_EQ(s.sample_rate, 48000);
  EXPECT_EQ(s.layers, 2);
  EXPECT_GT(s.peak, 0.01f);
  EXPECT_EQ(s.non_finite, 0u);
  // Real-time pacing: ~0.6 s rendered plus the ~120 ms queue.
  EXPECT_GT(s.frames, 48000u * 4 / 10);
  EXPECT_LT(s.frames, 48000u * 2);

  player.Stop(200);
  EXPECT_FALSE(player.playing());
  ASSERT_TRUE(WaitFor([&] { return ended == 1; }, 3000));
  EXPECT_FALSE(player.running());
  EXPECT_TRUE(player.Reap());
  s = player.stats();
  EXPECT_FALSE(s.thread_alive);
  EXPECT_FALSE(s.sink_open);
  EXPECT_FALSE(player.Reap());
}

TEST(AmbientPlayer, PlayDuringFadeOutCancelsTheStop) {
  std::atomic<int> ended{0};
  Player player([] { return CreateNullSink(48000); });
  player.SetEndedCallback([&](Player::EndReason) { ++ended; });
  player.Play(MakeMix({{"pink", 0.5f}}), 0);
  ASSERT_TRUE(WaitFor([&] { return player.stats().frames > 0; }, 2000));
  player.Stop(1500);
  std::this_thread::sleep_for(std::chrono::milliseconds(300));
  player.Play(MakeMix({{"pink", 0.5f}}), 200);
  ASSERT_TRUE(WaitFor([&] { return player.stats().fade_gain >= 1.0f; }, 3000));
  EXPECT_TRUE(player.running());
  EXPECT_EQ(ended.load(), 0);
  player.StopNow();
  EXPECT_FALSE(player.stats().thread_alive);
  EXPECT_EQ(ended.load(), 0);  // StopNow never calls back.
}

TEST(AmbientPlayer, PlayAfterItEndedStartsANewThread) {
  std::atomic<int> ended{0};
  Player player([] { return CreateNullSink(44100); });
  player.SetEndedCallback([&](Player::EndReason) { ++ended; });
  player.Play(MakeMix({{"brown", 0.5f}}), 0);
  player.Stop(0);
  ASSERT_TRUE(WaitFor([&] { return ended == 1; }, 3000));
  // Not reaped yet: Play joins the old thread itself.
  player.Play(MakeMix({{"brown", 0.5f}}), 0);
  EXPECT_TRUE(player.running());
  ASSERT_TRUE(WaitFor([&] { return player.stats().frames > 0; }, 2000));
  EXPECT_EQ(player.stats().sample_rate, 44100);
}

TEST(AmbientPlayer, DeviceErrorEndsWithAnError) {
  class FailingSink final : public Sink {
   public:
    bool Open(std::string* error) override {
      *error = "No audio output device";
      return false;
    }
    int sample_rate() const override { return 48000; }
    int Wait(int) override { return -1; }
    bool Write(const float*, int) override { return false; }
    void Close(int) override {}
    void Wake() override {}
    bool is_device() const override { return false; }
  };
  std::atomic<int> ended{0};
  Player player([] { return std::make_unique<FailingSink>(); });
  player.SetEndedCallback([&](Player::EndReason reason) {
    EXPECT_EQ(reason, Player::EndReason::kDeviceError);
    ++ended;
  });
  player.Play(MakeMix({{"rain", 0.5f}}), 0);
  ASSERT_TRUE(WaitFor([&] { return ended.load() == 1; }, 2000));
  EXPECT_TRUE(player.Reap());
  EXPECT_FALSE(player.running());
  EXPECT_EQ(player.error(), "No audio output device");
}

TEST(AmbientPlayer, LostDeviceIsOpenedAgain) {
  // A sink that "loses" its device after a few wake-ups, once.
  class FlakySink final : public Sink {
   public:
    explicit FlakySink(std::atomic<int>* opens) : opens_(opens) {}
    bool Open(std::string*) override {
      ++*opens_;
      return true;
    }
    int sample_rate() const override { return 48000; }
    int Wait(int) override {
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
      if (*opens_ == 1 && ++waits_ > 5) return -1;
      return 480;
    }
    bool Write(const float*, int) override { return true; }
    void Close(int) override {}
    void Wake() override {}
    bool is_device() const override { return true; }

   private:
    std::atomic<int>* opens_;
    int waits_ = 0;
  };
  std::atomic<int> opens{0};
  Player player([&] { return std::make_unique<FlakySink>(&opens); });
  player.Play(MakeMix({{"wind", 0.5f}}), 0);
  ASSERT_TRUE(WaitFor([&] { return player.stats().device_reopens == 1; }, 3000));
  EXPECT_EQ(opens.load(), 2);
  EXPECT_TRUE(player.running());
  EXPECT_TRUE(player.stats().device_open);
  player.StopNow();
  EXPECT_FALSE(player.stats().device_open);
}

}  // namespace
}  // namespace veyra::ambient
