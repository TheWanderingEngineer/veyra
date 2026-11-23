// The ambient mixer (AMB-004, AMB-007, AMB-008): layers of generated sounds
// (app/features/ambient/core/sounds.h), each with its own smoothed volume,
// a master volume, a fade gain (fade in/out, sleep timer) and a ducking gain,
// summed into a soft-limited stereo bus. Lives on the audio thread
// (app/features/ambient/core/player.h); renders in dsp::kBlock blocks.
// CEF-free, unit tested (tests/unit/ambient_mixer_test.cc).
//
// Covers: AMB-004, AMB-007, AMB-008, AMB-010

#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "app/features/ambient/core/ambient_model.h"
#include "app/features/ambient/core/dsp.h"
#include "app/features/ambient/core/sounds.h"

namespace veyra::ambient {

class Mixer {
 public:
  explicit Mixer(float sample_rate, uint64_t seed = 0x5eed);
  Mixer(const Mixer&) = delete;
  Mixer& operator=(const Mixer&) = delete;

  // Sets the layers and master volume. New sounds start (fading in with
  // their volume), removed ones fade out over ~80 ms and are then freed.
  void SetMix(const Mix& mix);
  // Moves the fade gain to |gain| over |ms| (S-curve).
  void FadeTo(float gain, int ms);
  // Sets the fade gain at once (a new device after a device change).
  void SetFade(float gain) { fade_.Set(gain); }
  // Moves the ducking gain to |gain| over |ms| (S-curve).
  void DuckTo(float gain, int ms);

  // Renders |frames| interleaved frames of |channels| (1 = mono downmix;
  // more than 2: the rest silent). Always finite, within [-1, 1].
  void Render(float* out, int frames, int channels);

  float sample_rate() const { return fs_; }
  float fade_gain() const { return fade_.gain(); }
  float fade_target() const { return fade_.target(); }
  bool fading() const { return fade_.active(); }
  float duck_gain() const { return duck_.gain(); }
  // Layers with a generator (including ones still fading out).
  size_t layer_count() const { return layers_.size(); }
  // Largest |sample| since the last ResetPeak(), and non-finite samples
  // replaced by silence (should stay 0).
  float peak() const { return peak_; }
  void ResetPeak() { peak_ = 0; }
  uint64_t non_finite() const { return non_finite_; }

 private:
  struct Layer {
    std::string sound;
    std::unique_ptr<Generator> gen;
    float target = 0;  // Linear gain.
    dsp::OnePole smooth;
    dsp::BlockRamp ramp;
  };
  void RenderBlock(float* out, int frames, int channels);

  const float fs_;
  uint64_t seed_;
  std::vector<Layer> layers_;
  dsp::OnePole master_smooth_;
  dsp::BlockRamp master_ramp_;
  float master_target_ = 0;
  dsp::Fader fade_;
  dsp::Fader duck_;
  float bus_l_[dsp::kBlock];
  float bus_r_[dsp::kBlock];
  float tmp_l_[dsp::kBlock];
  float tmp_r_[dsp::kBlock];
  float peak_ = 0;
  uint64_t non_finite_ = 0;
};

}  // namespace veyra::ambient
