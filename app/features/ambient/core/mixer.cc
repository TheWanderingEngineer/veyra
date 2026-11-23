#include "app/features/ambient/core/mixer.h"

#include <algorithm>
#include <cmath>

namespace veyra::ambient {

namespace {
// Volume changes glide with this time constant (no clicks, still direct).
constexpr float kVolumeSeconds = 0.08f;
// A removed layer is freed once its gain is below this.
constexpr float kSilent = 1e-4f;
// Every layer at volume 1 plays at about -16..-12 dBFS RMS (the generators are
// calibrated to -24..-18 dBFS); the soft limiter catches loud full mixes.
constexpr float kLayerGain = 1.8f;
}  // namespace

Mixer::Mixer(float sample_rate, uint64_t seed)
    : fs_(std::clamp(sample_rate, 8000.0f, 192000.0f)), seed_(seed) {
  const float block_rate = fs_ / static_cast<float>(dsp::kBlock);
  master_smooth_.TimeConstant(block_rate, kVolumeSeconds);
  fade_.Set(0);
  duck_.Set(1);
}

void Mixer::SetMix(const Mix& mix) {
  master_target_ = dsp::SliderGain(mix.master);
  for (Layer& layer : layers_) layer.target = 0;
  const float block_rate = fs_ / static_cast<float>(dsp::kBlock);
  for (const MixLayer& want : mix.layers) {
    const float gain = dsp::SliderGain(want.volume);
    auto it = std::find_if(layers_.begin(), layers_.end(),
                           [&](const Layer& l) { return l.sound == want.sound; });
    if (it != layers_.end()) {
      it->target = gain;
      continue;
    }
    if (gain <= 0) continue;
    Layer layer;
    // Each layer gets its own random stream (two layers of one sound in a
    // future mix would not be identical either).
    seed_ = seed_ * 6364136223846793005ULL + 1442695040888963407ULL;
    layer.gen = CreateGenerator(want.sound, fs_, seed_);
    if (!layer.gen) continue;
    layer.sound = want.sound;
    layer.target = gain;
    layer.smooth.TimeConstant(block_rate, kVolumeSeconds);
    layer.smooth.Set(0);
    layer.ramp.Set(0);
    layers_.push_back(std::move(layer));
  }
}

void Mixer::FadeTo(float gain, int ms) {
  fade_.Start(std::clamp(gain, 0.0f, 1.0f),
              static_cast<int64_t>(std::max(0, ms)) * static_cast<int64_t>(fs_) / 1000);
}

void Mixer::DuckTo(float gain, int ms) {
  const float g = std::clamp(gain, 0.0f, 1.0f);
  if (g == duck_.target() && (duck_.active() || duck_.gain() == g)) return;
  duck_.Start(g, static_cast<int64_t>(std::max(0, ms)) * static_cast<int64_t>(fs_) / 1000);
}

void Mixer::Render(float* out, int frames, int channels) {
  const int ch = std::max(1, channels);
  while (frames > 0) {
    const int n = std::min(frames, dsp::kBlock);
    RenderBlock(out, n, ch);
    out += static_cast<size_t>(n) * static_cast<size_t>(ch);
    frames -= n;
  }
}

void Mixer::RenderBlock(float* out, int frames, int channels) {
  std::fill(bus_l_, bus_l_ + frames, 0.0f);
  std::fill(bus_r_, bus_r_ + frames, 0.0f);
  for (Layer& layer : layers_) {
    layer.ramp.Start(layer.smooth.Process(layer.target) * kLayerGain, frames);
    // A silent layer still runs its generator: its random process keeps
    // going, so turning it back up never restarts it audibly.
    layer.gen->Render(tmp_l_, tmp_r_, frames);
    for (int i = 0; i < frames; ++i) {
      const float g = layer.ramp.Next();
      bus_l_[i] += tmp_l_[i] * g;
      bus_r_[i] += tmp_r_[i] * g;
    }
  }
  // Free layers that were removed and have faded out.
  layers_.erase(std::remove_if(layers_.begin(), layers_.end(),
                               [](const Layer& l) {
                                 return l.target <= 0 && l.smooth.value() < kSilent;
                               }),
                layers_.end());
  master_ramp_.Start(master_smooth_.Process(master_target_), frames);
  for (int i = 0; i < frames; ++i) {
    const float g = master_ramp_.Next() * fade_.Next() * duck_.Next();
    float l = bus_l_[i] * g;
    float r = bus_r_[i] * g;
    if (!std::isfinite(l)) {
      l = 0;
      ++non_finite_;
    }
    if (!std::isfinite(r)) {
      r = 0;
      ++non_finite_;
    }
    l = dsp::SoftClip(l);
    r = dsp::SoftClip(r);
    peak_ = std::max(peak_, std::max(std::fabs(l), std::fabs(r)));
    float* frame = out + static_cast<size_t>(i) * static_cast<size_t>(channels);
    if (channels == 1) {
      frame[0] = 0.5f * (l + r);
    } else {
      frame[0] = l;
      frame[1] = r;
      for (int c = 2; c < channels; ++c) frame[c] = 0;
    }
  }
}

}  // namespace veyra::ambient
