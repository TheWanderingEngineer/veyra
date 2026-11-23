// DSP building blocks of the ambient player (AMB-003, AMB-007, AMB-010):
// a fast random generator, colored noise, RBJ biquads, one-pole filters,
// smoothed parameters, slow random modulators and fade curves. Everything is
// float, allocation-free and block friendly: the generators
// (app/features/ambient/core/sounds.h) render blocks of up to kBlock frames.
// CEF-free, unit tested (tests/unit/ambient_dsp_test.cc).
//
// Covers: AMB-003, AMB-007, AMB-010

#pragma once

#include <cmath>
#include <cstdint>

namespace veyra::ambient::dsp {

constexpr float kPi = 3.14159265358979323846f;
constexpr float kTwoPi = 2.0f * kPi;
// Frames per internal block. Generators never render more at once.
constexpr int kBlock = 256;

// PCG32 (O'Neill): small state, good statistics, a few cycles per number.
class Rng {
 public:
  explicit Rng(uint64_t seed = 0x853c49e6748fea9bULL) { Seed(seed); }
  void Seed(uint64_t seed) {
    state_ = 0;
    Next();
    state_ += seed;
    Next();
  }
  uint32_t Next() {
    const uint64_t old = state_;
    state_ = old * 6364136223846793005ULL + 1442695040888963407ULL;
    const uint32_t xorshifted = static_cast<uint32_t>(((old >> 18u) ^ old) >> 27u);
    const uint32_t rot = static_cast<uint32_t>(old >> 59u);
    return (xorshifted >> rot) | (xorshifted << ((0u - rot) & 31u));
  }
  // [0, 1)
  float Unit() { return static_cast<float>(Next() >> 8) * (1.0f / 16777216.0f); }
  // [-1, 1)
  float Bipolar() { return Unit() * 2.0f - 1.0f; }
  float Range(float lo, float hi) { return lo + (hi - lo) * Unit(); }
  // Log-uniform in [lo, hi] (frequencies, durations).
  float LogRange(float lo, float hi) { return lo * std::exp(std::log(hi / lo) * Unit()); }
  bool Chance(float p) { return Unit() < p; }
  // Exponential distribution with |mean| (Poisson inter-arrival times).
  float Exponential(float mean) { return -mean * std::log(1.0f - Unit() * 0.9999999f); }
  // Roughly normal, mean 0, deviation 1 (Irwin-Hall of 4).
  float Gauss() { return (Unit() + Unit() + Unit() + Unit() - 2.0f) * 1.7320508f; }

 private:
  uint64_t state_ = 0;
};

// Pink noise (-3 dB/octave) from white: Paul Kellet's refined filter
// (accurate to +-0.05 dB above 9.2 Hz). Input: white noise in [-1, 1).
class PinkFilter {
 public:
  float Process(float white) {
    b0_ = 0.99886f * b0_ + white * 0.0555179f;
    b1_ = 0.99332f * b1_ + white * 0.0750759f;
    b2_ = 0.96900f * b2_ + white * 0.1538520f;
    b3_ = 0.86650f * b3_ + white * 0.3104856f;
    b4_ = 0.55000f * b4_ + white * 0.5329522f;
    b5_ = -0.7616f * b5_ - white * 0.0168980f;
    const float pink = b0_ + b1_ + b2_ + b3_ + b4_ + b5_ + b6_ + white * 0.5362f;
    b6_ = white * 0.115926f;
    return pink * 0.2f;  // About the RMS of the input.
  }

 private:
  float b0_ = 0, b1_ = 0, b2_ = 0, b3_ = 0, b4_ = 0, b5_ = 0, b6_ = 0;
};

// Brown (red) noise (-6 dB/octave above ~150 Hz): a leaky integrator of
// white noise. The leak keeps it bounded; callers high-pass it to remove
// subsonic drift. Configure() keeps the same spectrum at any sample rate
// (the defaults are the 48 kHz values).
class BrownFilter {
 public:
  void Configure(float fs) {
    r_ = std::exp(-kTwoPi * 151.0f / fs);
    const float r48 = std::exp(-kTwoPi * 151.0f / 48000.0f);
    g_ = (0.02f / 1.02f) * (1.0f - r_) / (1.0f - r48) * std::sqrt(fs / 48000.0f);
  }
  float Process(float white) {
    state_ = state_ * r_ + g_ * white;
    return state_ * 5.0f;
  }

 private:
  float r_ = 1.0f / 1.02f;
  float g_ = 0.02f / 1.02f;
  float state_ = 0;
};

// Second-order IIR section (RBJ Audio EQ Cookbook), transposed direct form
// II. Coefficients are computed in double and stored as float.
class Biquad {
 public:
  void LowPass(float fs, float f, float q) { Design(0, fs, f, q, 0); }
  void HighPass(float fs, float f, float q) { Design(1, fs, f, q, 0); }
  // Constant 0 dB peak gain band-pass.
  void BandPass(float fs, float f, float q) { Design(2, fs, f, q, 0); }
  void Peaking(float fs, float f, float q, float gain_db) { Design(3, fs, f, q, gain_db); }
  void LowShelf(float fs, float f, float q, float gain_db) { Design(4, fs, f, q, gain_db); }
  float Process(float x) {
    const float y = b0_ * x + z1_;
    z1_ = b1_ * x - a1_ * y + z2_;
    z2_ = b2_ * x - a2_ * y;
    return y;
  }
  void Reset() { z1_ = z2_ = 0; }

 private:
  void Design(int type, float fs, float f, float q, float gain_db);
  float b0_ = 1, b1_ = 0, b2_ = 0, a1_ = 0, a2_ = 0;
  float z1_ = 0, z2_ = 0;
};

// One-pole low-pass (also the "smoothing" filter for control signals).
class OnePole {
 public:
  void LowPass(float fs, float f) { a_ = 1.0f - std::exp(-kTwoPi * f / fs); }
  // Time constant in seconds (63 % of a step).
  void TimeConstant(float fs, float seconds) { a_ = 1.0f - std::exp(-1.0f / (fs * seconds)); }
  float Process(float x) { return y_ += a_ * (x - y_); }
  void Set(float y) { y_ = y; }
  float value() const { return y_; }

 private:
  float a_ = 1;
  float y_ = 0;
};

// One-pole DC blocker / gentle high-pass (removes subsonic drift).
class DcBlocker {
 public:
  void Configure(float fs, float f) { r_ = std::exp(-kTwoPi * f / fs); }
  float Process(float x) {
    const float y = x - x1_ + r_ * y1_;
    x1_ = x;
    y1_ = y;
    return y;
  }

 private:
  float r_ = 0.995f;
  float x1_ = 0, y1_ = 0;
};

// A smooth random modulator: moves to a new random target in [lo, hi] every
// |min_period|..|max_period| seconds with a cosine ease. Advanced per block
// (control rate); Next() returns the value at the end of the block.
class Drift {
 public:
  void Configure(Rng* rng, float lo, float hi, float min_period, float max_period) {
    rng_ = rng;
    lo_ = lo;
    hi_ = hi;
    min_period_ = min_period;
    max_period_ = max_period;
    from_ = to_ = value_ = rng_->Range(lo_, hi_);
    t_ = 1;
    step_ = 0;
  }
  // |seconds|: duration of the block just rendered.
  float Next(float seconds) {
    t_ += step_ * seconds;
    if (t_ >= 1) {
      from_ = to_;
      to_ = rng_->Range(lo_, hi_);
      t_ = 0;
      step_ = 1.0f / rng_->Range(min_period_, max_period_);
    }
    const float e = 0.5f - 0.5f * std::cos(kPi * t_);
    return value_ = from_ + (to_ - from_) * e;
  }
  float value() const { return value_; }

 private:
  Rng* rng_ = nullptr;
  float lo_ = 0, hi_ = 1, min_period_ = 1, max_period_ = 2;
  float from_ = 0, to_ = 0, t_ = 1, step_ = 0, value_ = 0;
};

// Linear interpolation of a control value across one block (no zipper
// noise): Start(new_target, frames), then Next() per frame.
class BlockRamp {
 public:
  void Start(float target, int frames) {
    step_ = frames > 0 ? (target - value_) / static_cast<float>(frames) : 0;
    if (frames <= 0) value_ = target;
  }
  float Next() { return value_ += step_; }
  void Set(float v) {
    value_ = v;
    step_ = 0;
  }
  float value() const { return value_; }

 private:
  float value_ = 0;
  float step_ = 0;
};

// Fade gain with an S-shaped (raised cosine) curve between two levels over
// a number of frames (AMB-007). Idle when done.
class Fader {
 public:
  void Set(float gain) {
    from_ = to_ = gain_ = gain;
    remaining_ = total_ = 0;
  }
  void Start(float target, int64_t frames) {
    from_ = gain_;
    to_ = target;
    total_ = remaining_ = frames > 0 ? frames : 0;
    if (total_ == 0) gain_ = to_;
  }
  float Next() {
    if (remaining_ <= 0) return gain_ = to_;
    --remaining_;
    const float p = 1.0f - static_cast<float>(remaining_) / static_cast<float>(total_);
    return gain_ = from_ + (to_ - from_) * Curve(p);
  }
  bool active() const { return remaining_ > 0; }
  float gain() const { return gain_; }
  float target() const { return to_; }
  // The S-curve used for fades, 0..1 -> 0..1 (monotonic, zero slope at the
  // ends: no click when a fade starts or ends).
  static float Curve(float p) {
    if (p <= 0) return 0;
    if (p >= 1) return 1;
    return 0.5f - 0.5f * std::cos(kPi * p);
  }

 private:
  float from_ = 0, to_ = 0, gain_ = 0;
  int64_t remaining_ = 0, total_ = 0;
};

// Soft limiter for the master bus: linear below |x| = 0.5, then a smooth
// knee that approaches +-1 and never exceeds it.
inline float SoftClip(float x) {
  const float a = std::fabs(x);
  if (a <= 0.5f) return x;
  const float over = a - 0.5f;
  const float y = 0.5f + over / (1.0f + 2.0f * over);  // -> 1 as over -> inf
  return x < 0 ? -y : y;
}

// Slider position (0..1) to linear gain: a perceptual (squared) taper.
inline float SliderGain(float v) {
  if (!(v > 0)) return 0;
  if (v >= 1) return 1;
  return v * v;
}

// Equal-power pan: |pan| in [-1, 1] -> left/right gains.
inline void PanGains(float pan, float* left, float* right) {
  const float p = (pan < -1 ? -1 : pan > 1 ? 1 : pan) * 0.25f * kPi + 0.25f * kPi;
  *left = std::cos(p);
  *right = std::sin(p);
}

}  // namespace veyra::ambient::dsp
