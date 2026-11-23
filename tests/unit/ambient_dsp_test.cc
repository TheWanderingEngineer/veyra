// Covers: AMB-003 (procedural sounds: bounded, finite, seamless, calibrated
// levels), AMB-007 (fade curve), AMB-010 (block-based DSP cost)
//
// Set VEYRA_AMBIENT_WAV_DIR=<folder> to also write 20 s of every sound as
// 16-bit WAV files there (to listen to them; nothing is written otherwise).

#include "app/features/ambient/core/dsp.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <string>
#include <vector>

#include "app/features/ambient/core/sounds.h"
#include "tests/gtest/include/gtest/gtest.h"

#if defined(_M_X64) || defined(__x86_64__)
#include <xmmintrin.h>
#endif

namespace veyra::ambient {
namespace {

constexpr float kRate = 48000.0f;

struct Analysis {
  double rms = 0;
  double peak = 0;
  double dc = 0;
  bool finite = true;
  // RMS of each 1 s window (the sound keeps going, never stops dead).
  std::vector<double> window_rms;
  // Left/right correlation (1: mono, 0: unrelated).
  double correlation = 0;
};

Analysis Analyze(Generator& gen, int seconds, std::vector<float>* keep = nullptr) {
  Analysis a;
  const int total = static_cast<int>(kRate) * seconds;
  float l[dsp::kBlock], r[dsp::kBlock];
  double sum2 = 0, sum = 0, window2 = 0, lr = 0, ll = 0, rr = 0;
  int window_n = 0;
  for (int done = 0; done < total;) {
    const int n = std::min(dsp::kBlock, total - done);
    gen.Render(l, r, n);
    for (int i = 0; i < n; ++i) {
      if (!std::isfinite(l[i]) || !std::isfinite(r[i])) a.finite = false;
      const double m = 0.5 * (static_cast<double>(l[i]) + r[i]);
      sum += m;
      sum2 += 0.5 * (static_cast<double>(l[i]) * l[i] + static_cast<double>(r[i]) * r[i]);
      window2 += 0.5 * (static_cast<double>(l[i]) * l[i] + static_cast<double>(r[i]) * r[i]);
      lr += static_cast<double>(l[i]) * r[i];
      ll += static_cast<double>(l[i]) * l[i];
      rr += static_cast<double>(r[i]) * r[i];
      a.peak = std::max(a.peak, static_cast<double>(std::max(std::fabs(l[i]), std::fabs(r[i]))));
      if (++window_n == static_cast<int>(kRate)) {
        a.window_rms.push_back(std::sqrt(window2 / window_n));
        window2 = 0;
        window_n = 0;
      }
      if (keep) {
        keep->push_back(l[i]);
        keep->push_back(r[i]);
      }
    }
    done += n;
  }
  a.rms = std::sqrt(sum2 / total);
  a.dc = sum / total;
  a.correlation = lr / std::sqrt(std::max(1e-30, ll * rr));
  return a;
}

void WriteWav(const std::string& path, const std::vector<float>& stereo) {
  std::ofstream out(path, std::ios::binary);
  auto u32 = [&](uint32_t v) { out.write(reinterpret_cast<const char*>(&v), 4); };
  auto u16 = [&](uint16_t v) { out.write(reinterpret_cast<const char*>(&v), 2); };
  const uint32_t bytes = static_cast<uint32_t>(stereo.size() * 2);
  out.write("RIFF", 4);
  u32(36 + bytes);
  out.write("WAVEfmt ", 8);
  u32(16);
  u16(1);
  u16(2);
  u32(48000);
  u32(48000 * 4);
  u16(4);
  u16(16);
  out.write("data", 4);
  u32(bytes);
  for (float v : stereo) {
    const float c = std::clamp(v, -1.0f, 1.0f);
    u16(static_cast<uint16_t>(static_cast<int16_t>(std::lround(c * 32767.0f))));
  }
}

TEST(AmbientDsp, RngIsUniformAndReproducible) {
  dsp::Rng a(42), b(42), c(43);
  double sum = 0;
  float lo = 1, hi = 0;
  bool differs = false;
  for (int i = 0; i < 100000; ++i) {
    const float u = a.Unit();
    EXPECT_EQ(u, b.Unit());
    if (u != c.Unit()) differs = true;
    sum += u;
    lo = std::min(lo, u);
    hi = std::max(hi, u);
  }
  EXPECT_TRUE(differs);
  EXPECT_NEAR(sum / 100000, 0.5, 0.01);
  EXPECT_GE(lo, 0.0f);
  EXPECT_LT(hi, 1.0f);
  dsp::Rng e(7);
  double mean = 0;
  for (int i = 0; i < 100000; ++i) mean += e.Exponential(2.0f);
  EXPECT_NEAR(mean / 100000, 2.0, 0.05);
}

TEST(AmbientDsp, BiquadLowPassPassesLowAndCutsHigh) {
  auto gain_at = [](float freq) {
    dsp::Biquad f;
    f.LowPass(kRate, 1000.0f, 0.707f);
    double in2 = 0, out2 = 0;
    for (int i = 0; i < 48000; ++i) {
      const float x = std::sin(dsp::kTwoPi * freq * static_cast<float>(i) / kRate);
      const float y = f.Process(x);
      if (i > 4800) {
        in2 += static_cast<double>(x) * x;
        out2 += static_cast<double>(y) * y;
      }
    }
    return std::sqrt(out2 / in2);
  };
  EXPECT_NEAR(gain_at(100.0f), 1.0, 0.02);
  EXPECT_NEAR(gain_at(1000.0f), 0.707, 0.03);
  EXPECT_LT(gain_at(8000.0f), 0.02);
}

TEST(AmbientDsp, FadeCurveIsSmoothAndMonotonic) {
  EXPECT_EQ(dsp::Fader::Curve(0), 0.0f);
  EXPECT_EQ(dsp::Fader::Curve(1), 1.0f);
  EXPECT_EQ(dsp::Fader::Curve(-1), 0.0f);
  EXPECT_EQ(dsp::Fader::Curve(2), 1.0f);
  EXPECT_NEAR(dsp::Fader::Curve(0.5f), 0.5f, 1e-6);
  float last = 0;
  for (int i = 1; i <= 1000; ++i) {
    const float v = dsp::Fader::Curve(static_cast<float>(i) / 1000.0f);
    EXPECT_GE(v, last);
    last = v;
  }
  // Zero slope at both ends: no click when a fade starts or ends.
  EXPECT_LT(dsp::Fader::Curve(0.001f), 1e-4f);
  EXPECT_GT(dsp::Fader::Curve(0.999f), 1.0f - 1e-4f);

  dsp::Fader fader;
  fader.Set(0);
  fader.Start(1, 480);
  float prev = 0;
  for (int i = 0; i < 480; ++i) {
    const float g = fader.Next();
    EXPECT_GE(g, prev);
    EXPECT_LE(g - prev, 0.01f);  // No jumps.
    prev = g;
  }
  EXPECT_FALSE(fader.active());
  EXPECT_EQ(fader.gain(), 1.0f);
  fader.Start(0, 0);
  EXPECT_EQ(fader.gain(), 0.0f);
}

TEST(AmbientDsp, SoftClipNeverExceedsOneAndIsLinearWhenQuiet) {
  for (float x = -50; x <= 50; x += 0.01f) {
    const float y = dsp::SoftClip(x);
    EXPECT_LE(std::fabs(y), 1.0f);
    if (std::fabs(x) <= 0.5f) EXPECT_EQ(y, x);
  }
  EXPECT_GT(dsp::SoftClip(2.0f), dsp::SoftClip(1.0f));  // Monotonic.
  EXPECT_EQ(dsp::SliderGain(0), 0.0f);
  EXPECT_EQ(dsp::SliderGain(1), 1.0f);
  EXPECT_NEAR(dsp::SliderGain(0.5f), 0.25f, 1e-6);
  EXPECT_EQ(dsp::SliderGain(std::nanf("")), 0.0f);
}

TEST(AmbientDsp, CatalogIdsAreUniqueAndCreatable) {
  std::vector<std::string> ids;
  for (const SoundInfo& s : Catalog()) {
    ids.push_back(s.id);
    EXPECT_TRUE(IsKnownSound(s.id));
    EXPECT_NE(CreateGenerator(s.id, kRate, 1), nullptr) << s.id;
  }
  std::sort(ids.begin(), ids.end());
  EXPECT_EQ(std::adjacent_find(ids.begin(), ids.end()), ids.end());
  EXPECT_GE(ids.size(), 11u);
  EXPECT_FALSE(IsKnownSound("birds"));  // Needs a CC0 recording.
  EXPECT_EQ(CreateGenerator("birds", kRate, 1), nullptr);
}

// Every sound: finite, bounded, no DC, calibrated level, never silent for
// a whole second, stereo, and the same seed gives the same sound.
TEST(AmbientDsp, EverySoundIsBoundedFiniteAndCalibrated) {
  const char* wav_dir = std::getenv("VEYRA_AMBIENT_WAV_DIR");
  for (const SoundInfo& s : Catalog()) {
    SCOPED_TRACE(s.id);
    auto gen = CreateGenerator(s.id, kRate, 1234);
    std::vector<float> samples;
    const Analysis a = Analyze(*gen, 20, wav_dir ? &samples : nullptr);
    EXPECT_TRUE(a.finite);
    EXPECT_LT(a.peak, 1.0) << "peak " << a.peak;
    EXPECT_GT(a.rms, 0.06) << "rms " << a.rms;
    EXPECT_LT(a.rms, 0.19) << "rms " << a.rms;
    EXPECT_LT(std::fabs(a.dc), 0.01) << "dc " << a.dc;
    // Two independent channels or a panned field: never plain mono.
    EXPECT_LT(a.correlation, 0.98) << "correlation " << a.correlation;
    const double quietest = *std::min_element(a.window_rms.begin(), a.window_rms.end());
    EXPECT_GT(quietest, 0.01) << "a silent second";
    std::printf("[ambient] %-9s rms %.3f (%.1f dBFS)  peak %.3f  quietest-second %.3f  corr %.2f\n", s.id,
                a.rms, 20 * std::log10(a.rms), a.peak, quietest, a.correlation);
    if (wav_dir) WriteWav(std::string(wav_dir) + "/" + s.id + ".wav", samples);

    // Reproducible from the seed (tests), different with another seed.
    auto first = CreateGenerator(s.id, kRate, 1234);
    auto second = CreateGenerator(s.id, kRate, 1234);
    auto other = CreateGenerator(s.id, kRate, 99);
    float l1[256], r1[256], l2[256], r2[256], l3[256], r3[256];
    bool same = true, differs = false;
    for (int b = 0; b < 400; ++b) {
      first->Render(l1, r1, 256);
      second->Render(l2, r2, 256);
      other->Render(l3, r3, 256);
      for (int i = 0; i < 256; ++i) {
        if (l1[i] != l2[i] || r1[i] != r2[i]) same = false;
        if (l3[i] != l1[i]) differs = true;
      }
    }
    EXPECT_TRUE(same);
    EXPECT_TRUE(differs);
  }
}

TEST(AmbientDsp, WorksAtOtherSampleRates) {
  for (float rate : {22050.0f, 44100.0f, 96000.0f}) {
    for (const SoundInfo& s : Catalog()) {
      auto gen = CreateGenerator(s.id, rate, 5);
      float l[dsp::kBlock], r[dsp::kBlock];
      bool finite = true;
      float peak = 0;
      for (int b = 0; b < static_cast<int>(rate) * 4 / dsp::kBlock; ++b) {
        gen->Render(l, r, dsp::kBlock);
        for (int i = 0; i < dsp::kBlock; ++i) {
          finite = finite && std::isfinite(l[i]) && std::isfinite(r[i]);
          peak = std::max(peak, std::max(std::fabs(l[i]), std::fabs(r[i])));
        }
      }
      EXPECT_TRUE(finite) << s.id << " @" << rate;
      // Tuned at 48 kHz (the player always renders at 48 kHz); other rates
      // stay sane, the master limiter keeps the output within [-1, 1].
      EXPECT_LT(peak, 1.5f) << s.id << " @" << rate;
      EXPECT_GT(peak, 0.01f) << s.id << " @" << rate;
    }
  }
}

// AMB-010: rendering costs a tiny fraction of real time. A 3-sound mix of
// the heaviest sounds must render much faster than real time (budget: <1 %
// of one core; this generous bound only catches regressions, measured
// numbers are in docs/bridge/ambient.md).
TEST(AmbientDsp, RendersFarFasterThanRealTime) {
#if defined(_M_X64) || defined(__x86_64__)
  // Like the audio thread (player.cc): denormals flushed to zero.
  const unsigned int csr = _mm_getcsr();
  _mm_setcsr(csr | 0x8040);
#endif
  // Per sound, for the record (docs/bridge/ambient.md).
  for (const SoundInfo& s : Catalog()) {
    auto gen = CreateGenerator(s.id, kRate, 3);
    float l[dsp::kBlock], r[dsp::kBlock];
    const int blocks = static_cast<int>(kRate) * 10 / dsp::kBlock;
    const auto t0 = std::chrono::steady_clock::now();
    for (int b = 0; b < blocks; ++b) gen->Render(l, r, dsp::kBlock);
    const double sec = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    std::printf("[ambient] cost %-9s %.3f %% of one core\n", s.id, sec / 10 * 100);
  }
  std::vector<std::unique_ptr<Generator>> gens;
  for (const char* id : {"storm", "stream", "crickets"}) gens.push_back(CreateGenerator(id, kRate, 3));
  float l[dsp::kBlock], r[dsp::kBlock];
  const int blocks = static_cast<int>(kRate) * 10 / dsp::kBlock;  // 10 s of audio.
  const auto start = std::chrono::steady_clock::now();
  for (int b = 0; b < blocks; ++b) {
    for (auto& g : gens) g->Render(l, r, dsp::kBlock);
  }
  const double seconds =
      std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
  std::printf("[ambient] 10 s of storm+stream+crickets rendered in %.1f ms (%.2f %% of real time)\n",
              seconds * 1000, seconds / 10 * 100);
  // Wall time, so a loaded machine inflates it (1.0 s seen while other builds ran; ~0.1 s idle). The budget
  // (AMB-010, ≤ 1 % CPU) is measured by tests/ambient/ambient_e2e.ps1 -Measure; this only guards against
  // a generator becoming grossly slower than real time.
  EXPECT_LT(seconds / 10, 0.25);
#if defined(_M_X64) || defined(__x86_64__)
  _mm_setcsr(csr);
#endif
}

}  // namespace
}  // namespace veyra::ambient
