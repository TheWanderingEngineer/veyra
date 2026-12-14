// Covers: SFX-002 (every pack x event is a real, short sound), SFX-003
// (voice limits, choke, stealing: bursts stay bounded), SFX-004 (low-latency
// player on the null output: thread only while needed, latency, idle close)

#include "app/features/sounds/core/sfx_synth.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "app/features/sounds/core/sfx_player.h"
#include "tests/gtest/include/gtest/gtest.h"

namespace veyra::sounds {
namespace {

constexpr float kRate = 48000.0f;

struct Rendered {
  std::vector<float> left;  // Mono content (left == right).
  float peak = 0;
  double rms = 0;
  int first_audible = -1;   // First frame above -60 dBFS.
  int last_audible = -1;
  bool stereo_equal = true;
};

Rendered Render(Synth& synth, float seconds) {
  const int frames = static_cast<int>(kRate * seconds);
  std::vector<float> buf(static_cast<size_t>(frames) * 2);
  // Odd chunk sizes: rendering must not depend on how it is split.
  int done = 0;
  const int chunks[] = {1, 31, 32, 33, 480, 1024, 7};
  int c = 0;
  while (done < frames) {
    const int n = std::min(frames - done, chunks[c++ % 7]);
    synth.Render(buf.data() + 2 * done, n);
    done += n;
  }
  Rendered r;
  double sum = 0;
  for (int i = 0; i < frames; ++i) {
    const float l = buf[2 * i], rr = buf[2 * i + 1];
    r.stereo_equal = r.stereo_equal && l == rr;
    r.left.push_back(l);
    r.peak = std::max(r.peak, std::fabs(l));
    sum += static_cast<double>(l) * l;
    if (std::fabs(l) > 1e-3f) {
      if (r.first_audible < 0) r.first_audible = i;
      r.last_audible = i;
    }
  }
  r.rms = std::sqrt(sum / frames);
  return r;
}

TEST(SoundsSynth, EveryPackAndEventIsAShortBoundedSound) {
  for (int p = 0; p < kPackCount; ++p) {
    for (int e = 0; e < kEventCount; ++e) {
      Synth synth(kRate, 1234 + p * 31 + e);
      synth.Trigger(static_cast<Event>(e), static_cast<Pack>(p), 1.0f);
      ASSERT_TRUE(synth.active());
      const Rendered r = Render(synth, 1.5f);
      const char* what = EventId(static_cast<Event>(e));
      SCOPED_TRACE(std::string(PackId(static_cast<Pack>(p))) + "/" + what);
      // Heard, never loud: UI sounds sit well below full scale.
      EXPECT_GT(r.peak, 0.05f);
      EXPECT_LT(r.peak, 0.75f);
      EXPECT_EQ(synth.non_finite(), 0u);
      EXPECT_TRUE(r.stereo_equal);
      // Starts at once (within 1 ms of the trigger) ...
      EXPECT_GE(r.first_audible, 0);
      EXPECT_LT(r.first_audible, static_cast<int>(kRate * 0.001f));
      // ... and is over within ~1.2 s, ending in silence (no click).
      EXPECT_LT(r.last_audible, static_cast<int>(kRate * 1.2f));
      EXPECT_FALSE(synth.active());
      EXPECT_LT(std::fabs(r.left.back()), 1e-4f);
      // A UI sound: short. Most energy is in the first 400 ms.
      double early = 0, all = 0;
      for (size_t i = 0; i < r.left.size(); ++i) {
        const double v = static_cast<double>(r.left[i]) * r.left[i];
        all += v;
        if (i < static_cast<size_t>(kRate * 0.4f)) early += v;
      }
      EXPECT_GT(early / all, 0.7);
      std::printf("  %-6s %-10s peak %.3f rms %.4f len %4d ms\n", PackId(static_cast<Pack>(p)), what, r.peak, r.rms,
                  static_cast<int>(1000.0f * r.last_audible / kRate));
    }
  }
}

TEST(SoundsSynth, GainScalesAndZeroIsSilence) {
  Synth a(kRate, 7), b(kRate, 7), z(kRate, 7);
  a.Trigger(Event::kTabOpen, Pack::kWood, 1.0f);
  b.Trigger(Event::kTabOpen, Pack::kWood, 0.25f);
  z.Trigger(Event::kTabOpen, Pack::kWood, 0.0f);
  const Rendered ra = Render(a, 0.5f), rb = Render(b, 0.5f);
  EXPECT_NEAR(rb.peak / ra.peak, 0.25f, 0.02f);
  EXPECT_FALSE(z.active());
  EXPECT_EQ(Render(z, 0.1f).peak, 0.0f);
}

TEST(SoundsSynth, GesturesDiffer) {
  // Open rises, close falls: their pitch over time differs (zero crossings
  // early vs late).
  auto crossings = [](const std::vector<float>& v, int from, int to) {
    int n = 0;
    for (int i = from + 1; i < to; ++i) n += (v[i - 1] < 0) != (v[i] < 0) ? 1 : 0;
    return n;
  };
  Synth open(kRate, 3), close(kRate, 3);
  open.Trigger(Event::kTabOpen, Pack::kTones, 1.0f);
  close.Trigger(Event::kTabClose, Pack::kTones, 1.0f);
  const Rendered ro = Render(open, 0.3f), rc = Render(close, 0.3f);
  const int a = static_cast<int>(kRate * 0.005f), b = static_cast<int>(kRate * 0.035f);
  const int c = static_cast<int>(kRate * 0.06f), d = static_cast<int>(kRate * 0.09f);
  // Open: low then high; close: high then low.
  EXPECT_LT(crossings(ro.left, a, b), crossings(ro.left, c, d));
  EXPECT_GT(crossings(rc.left, a, b), crossings(rc.left, c, d));
}

TEST(SoundsSynth, BurstsChokeAndStealButStayBounded) {
  Synth synth(kRate, 99);
  std::vector<float> buf(2 * 240);
  float peak = 0;
  int most = 0;
  // 60 triggers, one every 5 ms, every event, full gain.
  for (int i = 0; i < 60; ++i) {
    synth.Trigger(static_cast<Event>(i % kEventCount), static_cast<Pack>(i % kPackCount), 1.0f);
    EXPECT_LE(synth.live_voices(), Synth::kMaxLive);
    most = std::max(most, synth.sounding_voices());
    synth.Render(buf.data(), 240);
    for (float v : buf) peak = std::max(peak, std::fabs(v));
  }
  EXPECT_LE(most, Synth::kSlots);
  EXPECT_GT(synth.voices_stolen(), 0u);
  EXPECT_GT(synth.voices_choked(), 0u);
  EXPECT_LE(peak, 1.0f);
  EXPECT_EQ(synth.non_finite(), 0u);
  // Same event retriggered: the old instance gives way.
  Synth one(kRate, 5);
  for (int i = 0; i < 10; ++i) {
    one.Trigger(Event::kClick, Pack::kGlass, 1.0f);
    one.Render(buf.data(), 240);
  }
  EXPECT_LE(one.live_voices(), 1);
  // Everything ends.
  Render(synth, 1.5f);
  EXPECT_FALSE(synth.active());
}

TEST(SoundsSynth, AnySampleRate) {
  for (float rate : {8000.0f, 22050.0f, 44100.0f, 96000.0f, 192000.0f}) {
    Synth synth(rate, 11);
    synth.Trigger(Event::kBookmark, Pack::kGlass, 1.0f);
    std::vector<float> buf(static_cast<size_t>(rate * 1.5f) * 2);
    synth.Render(buf.data(), static_cast<int>(rate * 1.5f));
    float peak = 0;
    for (float v : buf) {
      ASSERT_TRUE(std::isfinite(v));
      peak = std::max(peak, std::fabs(v));
    }
    EXPECT_GT(peak, 0.05f) << rate;
    EXPECT_LE(peak, 1.0f) << rate;
    EXPECT_FALSE(synth.active()) << rate;
  }
}

// ---------------------------------------------------------------- Player (null output, real threads)
//
// The player runs a real audio thread at real-time pace, so these tests never
// compare wall-clock times with fixed limits (a busy machine can hold any
// thread back for hundreds of ms): they wait for states with generous timeouts
// (returning as soon as the state is reached) and check the order of the
// output calls, which is the same however slow the machine is.

template <typename Fn>
bool WaitFor(Fn fn, int ms) {
  const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
  while (std::chrono::steady_clock::now() < until) {
    if (fn()) return true;
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  return fn();
}

// Generous: only reached when something is really wrong.
constexpr int kWaitMs = 15000;

// The null output, with every call the player makes recorded in order.
struct CallLog {
  std::mutex mutex;
  std::vector<std::string> calls;
  void Add(std::string c) {
    std::lock_guard<std::mutex> lock(mutex);
    calls.push_back(std::move(c));
  }
  std::vector<std::string> Get() {
    std::lock_guard<std::mutex> lock(mutex);
    return calls;
  }
};

class RecordingOutput final : public Output {
 public:
  RecordingOutput(std::unique_ptr<Output> inner, std::shared_ptr<CallLog> log)
      : inner_(std::move(inner)), log_(std::move(log)) {}
  bool Open(std::string* error) override {
    log_->Add("open");
    return inner_->Open(error);
  }
  int sample_rate() const override { return inner_->sample_rate(); }
  int period_frames() const override { return inner_->period_frames(); }
  int Writable() override { return inner_->Writable(); }
  int Queued() override { return inner_->Queued(); }
  bool Write(const float* stereo, int frames) override {
    bool audible = false;
    for (int i = 0; i < 2 * frames && !audible; ++i) audible = std::fabs(stereo[i]) > 1e-4f;
    // "write+": sound in it; "write0": silence. "@<n>": frames already queued ahead of it.
    log_->Add(std::string(audible ? "write+" : "write0") + "@" + std::to_string(inner_->Queued()));
    return inner_->Write(stereo, frames);
  }
  bool Start() override {
    log_->Add("start");
    return inner_->Start();
  }
  void Stop() override {
    log_->Add("stop");
    inner_->Stop();
  }
  void Wait(int timeout_ms) override {
    log_->Add("wait");
    inner_->Wait(timeout_ms);
  }
  void Wake() override { inner_->Wake(); }
  void Close() override {
    log_->Add("close");
    inner_->Close();
  }
  bool is_device() const override { return false; }

 private:
  std::unique_ptr<Output> inner_;
  std::shared_ptr<CallLog> log_;
};

TEST(SoundsPlayer, NoThreadUntilASoundAndTheStreamStopsAfterIt) {
  auto log = std::make_shared<CallLog>();
  Player player([log] { return std::make_unique<RecordingOutput>(CreateNullOutput(48000), log); });
  EXPECT_FALSE(player.stats().thread_alive);
  EXPECT_TRUE(log->Get().empty());  // No output before the first sound.
  const auto t0 = std::chrono::steady_clock::now();
  EXPECT_TRUE(player.Play(Event::kTabOpen, Pack::kSoft, 0.5f));
  // |starts|, not |running|: on a busy machine the short sound may be over before this thread looks.
  ASSERT_TRUE(WaitFor([&] { return player.stats().triggers == 1 && player.stats().starts >= 1; }, kWaitMs));
  const double elapsed_ms =
      std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
  Player::Stats s = player.stats();
  EXPECT_TRUE(s.thread_alive);
  EXPECT_TRUE(s.output_open);
  EXPECT_FALSE(s.device);
  EXPECT_EQ(s.sample_rate, 48000);
  // Heard at once: the sound goes into the very first buffer of the stopped stream (nothing queued ahead of
  // it) and the stream starts right after, with no wait in between (the order of the calls, not a time).
  {
    const std::vector<std::string> calls = log->Get();
    const auto start = std::find(calls.begin(), calls.end(), "start");
    ASSERT_NE(start, calls.end());
    ASSERT_NE(start, calls.begin());
    EXPECT_EQ(calls.front(), "open");
    EXPECT_EQ(std::find(calls.begin(), start, "wait"), start) << "the player waited before the first sound";
    EXPECT_EQ(*(start - 1), "write+@0") << "the stream did not start with the sound in its first buffer";
    EXPECT_EQ(std::count_if(calls.begin(), start, [](const std::string& c) { return c.rfind("write", 0) == 0; }), 1);
  }
  // The latency figure is measured from Play() to that write (here: no device buffer ahead), so it can never
  // be more than the time this thread saw pass.
  EXPECT_GE(s.last_latency_ms, 0.0);
  EXPECT_LE(s.last_latency_ms, elapsed_ms + 1.0);
  // The sound ends, the stream stops (no wake-ups), the thread waits.
  ASSERT_TRUE(WaitFor([&] { return !player.stats().running; }, kWaitMs));
  s = player.stats();
  EXPECT_GT(s.frames, 4000u);
  EXPECT_GT(s.peak, 0.01f);
  EXPECT_EQ(s.non_finite, 0u);
  EXPECT_EQ(s.starts, 1u);
  EXPECT_TRUE(s.thread_alive);
  {
    const std::vector<std::string> calls = log->Get();
    EXPECT_EQ(std::count(calls.begin(), calls.end(), "stop"), 1);
    EXPECT_EQ(std::count(calls.begin(), calls.end(), "close"), 0);
  }
  // Another sound uses the same thread and output.
  EXPECT_TRUE(player.Play(Event::kTabClose, Pack::kSoft, 0.5f));
  ASSERT_TRUE(WaitFor([&] { return player.stats().starts == 2; }, kWaitMs));
  EXPECT_EQ(player.stats().opens, 1u);
  {
    // The second sound also starts a stopped stream with itself in the first buffer.
    const std::vector<std::string> calls = log->Get();
    const auto stop = std::find(calls.begin(), calls.end(), "stop");
    const auto start2 = std::find(stop, calls.end(), "start");
    ASSERT_NE(start2, calls.end());
    EXPECT_EQ(*(start2 - 1), "write+@0");
  }
}

TEST(SoundsPlayer, IdleReleasesTheOutputAndASoundOpensItAgain) {
  Player player([] { return CreateNullOutput(44100); });
  player.SetIdleCloseMs(150);
  ASSERT_TRUE(player.Play(Event::kClick, Pack::kWood, 0.5f));
  ASSERT_TRUE(WaitFor([&] { return player.stats().triggers == 1; }, kWaitMs));
  // The thread marks itself ended (under the lock Play() checks) just before it closes the output, so wait
  // for both: a check between the two steps saw output_open still true under load.
  ASSERT_TRUE(WaitFor([&] { return !player.stats().thread_alive && !player.stats().output_open; }, kWaitMs));
  ASSERT_TRUE(player.Play(Event::kClick, Pack::kWood, 0.5f));
  ASSERT_TRUE(WaitFor([&] { return player.stats().triggers == 2; }, kWaitMs));
  EXPECT_EQ(player.stats().opens, 2u);
}

TEST(SoundsPlayer, WarmOpensWithoutSoundAndCloseReleases) {
  Player player([] { return CreateNullOutput(48000); });
  player.Warm();
  ASSERT_TRUE(WaitFor([&] { return player.stats().output_open; }, kWaitMs));
  EXPECT_EQ(player.stats().frames, 0u);
  EXPECT_FALSE(player.stats().running);
  player.Close();
  EXPECT_FALSE(player.stats().thread_alive);
  EXPECT_FALSE(player.stats().output_open);
}

TEST(SoundsPlayer, ManySoundsAtOnceStayBounded) {
  Player player([] { return CreateNullOutput(48000); });
  int accepted = 0;
  for (int i = 0; i < 40; ++i) accepted += player.Play(static_cast<Event>(i % kEventCount), Pack::kGlass, 1.0f) ? 1 : 0;
  EXPECT_GE(accepted, Player::kQueueSize);  // The thread may drain while we push.
  ASSERT_TRUE(WaitFor([&] { return player.stats().triggers >= static_cast<uint64_t>(accepted); }, kWaitMs));
  ASSERT_TRUE(WaitFor([&] { return player.stats().starts >= 1 && !player.stats().running; }, kWaitMs));
  const Player::Stats s = player.stats();
  EXPECT_LE(s.max_voices, Synth::kSlots);
  EXPECT_LE(s.peak, 1.0f);
  EXPECT_EQ(s.non_finite, 0u);
}

class FailingOutput final : public Output {
 public:
  bool Open(std::string* error) override {
    *error = "no device";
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

TEST(SoundsPlayer, AFailingOutputIsNotRetriedAtOnce) {
  Player player([] { return std::make_unique<FailingOutput>(); });
  EXPECT_TRUE(player.Play(Event::kError, Pack::kSoft, 0.5f));
  ASSERT_TRUE(WaitFor([&] { return player.stats().open_failures == 1 && !player.stats().thread_alive; }, kWaitMs));
  EXPECT_EQ(player.error(), "no device");
  EXPECT_FALSE(player.Play(Event::kError, Pack::kSoft, 0.5f));  // Within 5 s.
  EXPECT_EQ(player.stats().open_failures, 1u);
}

}  // namespace
}  // namespace veyra::sounds
