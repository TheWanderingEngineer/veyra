// Offline rendering and measurement of the UI sounds (tools/sounds/README.md):
// renders one event of one pack through the real synthesizer
// (app/features/sounds/core/sfx_synth.h) and measures what the sound
// direction asks for (docs/design/REDESIGN.md section 6): peak, tail length,
// brightness (share of energy above 3 kHz, spectral centroid), the onset
// (a click shows as a loud first millisecond) and a short-term loudness.
// Header-only, CEF-free, never part of the shipped app: used by
// tools/sounds/sfx_render.cc and tests/unit/sounds_veyra_test.cc.

#pragma once

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

#include "app/features/sounds/core/sfx_synth.h"

namespace veyra::sounds::measure {

constexpr float kRate = 48000.0f;

// Renders |e| in |pack| at linear |gain| until the synthesizer is silent (at
// most |max_seconds|). Mono (the synthesizer's left == right).
inline std::vector<float> RenderEvent(Event e,
                                      Pack pack,
                                      float gain,
                                      uint64_t seed,
                                      float rate = kRate,
                                      float max_seconds = 1.5f) {
  Synth synth(rate, seed);
  synth.Trigger(e, pack, gain);
  const int max_frames = static_cast<int>(rate * max_seconds);
  constexpr int kBlock = 480;
  std::vector<float> stereo(2 * kBlock);
  std::vector<float> out;
  out.reserve(static_cast<size_t>(max_frames));
  while (static_cast<int>(out.size()) < max_frames && (synth.active() || out.empty())) {
    synth.Render(stereo.data(), kBlock);
    for (int i = 0; i < kBlock; ++i) out.push_back(stereo[2 * i]);
  }
  // Trailing exact zeros (the rest of the last block) carry nothing.
  while (!out.empty() && out.back() == 0.0f) out.pop_back();
  return out;
}

// In-place radix-2 FFT (|x|.size() a power of two).
inline void Fft(std::vector<std::complex<double>>& x) {
  const size_t n = x.size();
  for (size_t i = 1, j = 0; i < n; ++i) {
    size_t bit = n >> 1;
    for (; j & bit; bit >>= 1) j ^= bit;
    j ^= bit;
    if (i < j) std::swap(x[i], x[j]);
  }
  for (size_t len = 2; len <= n; len <<= 1) {
    const double a = -2.0 * 3.14159265358979323846 / static_cast<double>(len);
    const std::complex<double> wl(std::cos(a), std::sin(a));
    for (size_t i = 0; i < n; i += len) {
      std::complex<double> w(1, 0);
      for (size_t k = 0; k < len / 2; ++k) {
        const std::complex<double> u = x[i + k], v = x[i + k + len / 2] * w;
        x[i + k] = u + v;
        x[i + k + len / 2] = u - v;
        w *= wl;
      }
    }
  }
}

inline double Db(double ratio) { return ratio > 0 ? 20.0 * std::log10(ratio) : -200.0; }

struct Measurement {
  double peak = 0;  // Largest |sample| (linear).
  double peak_dbfs = -200;
  double length_ms = 0;      // Until the last sample above -60 dB of the peak.
  double hf_share = 0;       // Energy above |hf_hz| / all energy, 0..1.
  double centroid_hz = 0;    // Magnitude-weighted spectral centroid.
  double onset_db = -200;    // Largest |sample| in the first 1 ms, dB under the peak.
  double audible_ms = -1;    // First sample above -60 dBFS (how soon it starts).
  double rms50_dbfs = -200;  // Loudest 50 ms (RMS).
  // Loudness: K-weighted (ITU-R BS.1770 filters, 48 kHz) RMS of the loudest
  // 100 ms, in dB (LUFS-like: -0.691 + 10 log10(mean square)). Weighs a
  // bright click and a warm tap the way ears roughly do.
  double loudness_db = -200;
  double energy = 0;  // Sum of squares.
  int frames = 0;
};

// ITU-R BS.1770 K-weighting at 48 kHz: the head shelf, then the RLB high-pass.
inline std::vector<double> KWeight(const std::vector<float>& x) {
  struct Bq {
    double b0, b1, b2, a1, a2, z1 = 0, z2 = 0;
    double Run(double v) {
      const double y = b0 * v + z1;
      z1 = b1 * v - a1 * y + z2;
      z2 = b2 * v - a2 * y;
      return y;
    }
  };
  Bq shelf{1.53512485958697, -2.69169618940638, 1.19839281085285, -1.69065929318241,
           0.73248077421585};
  Bq rlb{1.0, -2.0, 1.0, -1.99004745483398, 0.99007225036621};
  std::vector<double> y(x.size());
  for (size_t i = 0; i < x.size(); ++i) y[i] = rlb.Run(shelf.Run(x[i]));
  return y;
}

inline Measurement Analyze(const std::vector<float>& x, float rate = kRate, double hf_hz = 3000.0) {
  Measurement m;
  m.frames = static_cast<int>(x.size());
  if (x.empty()) return m;
  for (float v : x) {
    m.peak = std::max(m.peak, static_cast<double>(std::fabs(v)));
    m.energy += static_cast<double>(v) * v;
  }
  m.peak_dbfs = Db(m.peak);
  if (m.peak <= 0) return m;

  int last = 0;
  for (int i = 0; i < m.frames; ++i) {
    if (std::fabs(x[static_cast<size_t>(i)]) > m.peak * 1e-3) last = i + 1;
  }
  m.length_ms = 1000.0 * last / rate;

  const int onset_frames = std::min(m.frames, static_cast<int>(rate / 1000.0f));
  double onset = 0;
  for (int i = 0; i < onset_frames; ++i)
    onset = std::max(onset, static_cast<double>(std::fabs(x[static_cast<size_t>(i)])));
  m.onset_db = Db(onset / m.peak);
  for (int i = 0; i < m.frames; ++i) {
    if (std::fabs(x[static_cast<size_t>(i)]) > 1e-3f) {
      m.audible_ms = 1000.0 * i / rate;
      break;
    }
  }

  // Short-term loudness: the loudest 50 ms window (sliding, 1 ms hop).
  const int win = static_cast<int>(rate * 0.05f), hop = static_cast<int>(rate / 1000.0f);
  double best = 0;
  for (int start = 0; start < m.frames; start += hop) {
    double sum = 0;
    for (int i = start; i < std::min(m.frames, start + win); ++i)
      sum += static_cast<double>(x[i]) * x[i];
    best = std::max(best, sum / win);
    if (start + win >= m.frames) break;
  }
  m.rms50_dbfs = Db(std::sqrt(best));

  // Loudness (rate must be 48 kHz for these filter coefficients): the
  // loudest 100 ms of the K-weighted sound, silence after it counted.
  {
    const std::vector<double> k = KWeight(x);
    const int w = static_cast<int>(rate * 0.1f);
    double sum = 0, loudest = 0;
    for (int i = 0; i < m.frames + w; ++i) {
      if (i < m.frames) sum += k[static_cast<size_t>(i)] * k[static_cast<size_t>(i)];
      if (i - w >= 0 && i - w < m.frames)
        sum -= k[static_cast<size_t>(i - w)] * k[static_cast<size_t>(i - w)];
      loudest = std::max(loudest, sum);
    }
    m.loudness_db = loudest > 0 ? -0.691 + 10.0 * std::log10(loudest / w) : -200;
  }

  size_t n = 1;
  while (n < x.size()) n <<= 1;
  std::vector<std::complex<double>> spec(n);
  for (size_t i = 0; i < x.size(); ++i) spec[i] = x[i];
  Fft(spec);
  double total = 0, high = 0, mag_sum = 0, mag_f = 0;
  for (size_t k = 1; k <= n / 2; ++k) {
    const double f = static_cast<double>(k) * rate / static_cast<double>(n);
    const double p = std::norm(spec[k]);
    const double mag = std::sqrt(p);
    total += p;
    if (f > hf_hz) high += p;
    mag_sum += mag;
    mag_f += mag * f;
  }
  m.hf_share = total > 0 ? high / total : 0;
  m.centroid_hz = mag_sum > 0 ? mag_f / mag_sum : 0;
  return m;
}

}  // namespace veyra::sounds::measure
