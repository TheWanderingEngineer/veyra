#include "app/features/ambient/core/dsp.h"

#include <algorithm>
#include <cmath>

namespace veyra::ambient::dsp {

void Biquad::Design(int type, float fs, float f, float q, float gain_db) {
  // Keep the corner inside (0, Nyquist) and Q sane, whatever the caller asks.
  const double nyquist = static_cast<double>(fs) * 0.5;
  const double freq = std::clamp(static_cast<double>(f), 5.0, nyquist * 0.98);
  const double qq = std::clamp(static_cast<double>(q), 0.05, 60.0);
  const double w0 = 2.0 * 3.14159265358979323846 * freq / static_cast<double>(fs);
  const double cw = std::cos(w0);
  const double sw = std::sin(w0);
  const double alpha = sw / (2.0 * qq);
  // Only the peaking and shelf filters use the gain.
  const double big_a = type >= 3 ? std::pow(10.0, static_cast<double>(gain_db) / 40.0) : 1.0;
  double b0 = 1, b1 = 0, b2 = 0, a0 = 1, a1 = 0, a2 = 0;
  switch (type) {
    case 0:  // Low-pass.
      b0 = (1 - cw) / 2;
      b1 = 1 - cw;
      b2 = (1 - cw) / 2;
      a0 = 1 + alpha;
      a1 = -2 * cw;
      a2 = 1 - alpha;
      break;
    case 1:  // High-pass.
      b0 = (1 + cw) / 2;
      b1 = -(1 + cw);
      b2 = (1 + cw) / 2;
      a0 = 1 + alpha;
      a1 = -2 * cw;
      a2 = 1 - alpha;
      break;
    case 2:  // Band-pass, 0 dB peak.
      b0 = alpha;
      b1 = 0;
      b2 = -alpha;
      a0 = 1 + alpha;
      a1 = -2 * cw;
      a2 = 1 - alpha;
      break;
    case 3:  // Peaking EQ.
      b0 = 1 + alpha * big_a;
      b1 = -2 * cw;
      b2 = 1 - alpha * big_a;
      a0 = 1 + alpha / big_a;
      a1 = -2 * cw;
      a2 = 1 - alpha / big_a;
      break;
    default: {  // Low shelf.
      const double sq = 2 * std::sqrt(big_a) * alpha;
      b0 = big_a * ((big_a + 1) - (big_a - 1) * cw + sq);
      b1 = 2 * big_a * ((big_a - 1) - (big_a + 1) * cw);
      b2 = big_a * ((big_a + 1) - (big_a - 1) * cw - sq);
      a0 = (big_a + 1) + (big_a - 1) * cw + sq;
      a1 = -2 * ((big_a - 1) + (big_a + 1) * cw);
      a2 = (big_a + 1) + (big_a - 1) * cw - sq;
      break;
    }
  }
  b0_ = static_cast<float>(b0 / a0);
  b1_ = static_cast<float>(b1 / a0);
  b2_ = static_cast<float>(b2 / a0);
  a1_ = static_cast<float>(a1 / a0);
  a2_ = static_cast<float>(a2 / a0);
}

}  // namespace veyra::ambient::dsp
