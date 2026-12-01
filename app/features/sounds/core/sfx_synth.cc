#include "app/features/sounds/core/sfx_synth.h"

#include <algorithm>
#include <cmath>

namespace veyra::sounds {

namespace dsp = ambient::dsp;

namespace {

// Order = Pack values. Decays are time constants (63 %), so a 0.2 s partial
// is at -60 dB after ~1.4 s (cut at kMaxSeconds, faded).
constexpr Timbre kTimbres[kPackCount] = {
    // Soft clicks: a muted noise tap over a short, low body.
    {520.0f,
     {{1.0f, 1.0f, 0.016f}, {2.03f, 0.30f, 0.007f}},
     2,
     0.4f,
     0.9f,
     2600.0f,
     0.9f,
     0.0035f,
     4500.0f,
     1.0f},
    // Glass: free-bar (glass harmonica) partials, a tiny bright "tink".
    {1320.0f,
     {{1.0f, 1.0f, 0.16f}, {2.32f, 0.42f, 0.09f}, {4.25f, 0.20f, 0.05f}, {6.63f, 0.09f, 0.03f}},
     4,
     0.8f,
     0.12f,
     6500.0f,
     1.5f,
     0.002f,
     0.0f,
     0.7f},
    // Wood: a tuned bar (marimba-like 1 : 4 : 9) and a mallet knock.
    {700.0f,
     {{1.0f, 1.0f, 0.075f}, {3.98f, 0.32f, 0.022f}, {9.1f, 0.08f, 0.008f}},
     3,
     0.5f,
     0.35f,
     1800.0f,
     1.6f,
     0.004f,
     7000.0f,
     1.0f},
    // Minimal tones: a pure sine with a faint octave and a soft attack.
    {880.0f,
     {{1.0f, 1.0f, 0.11f}, {2.0f, 0.06f, 0.05f}},
     2,
     5.0f,
     0.0f,
     1000.0f,
     1.0f,
     0.001f,
     0.0f,
     0.75f},
    // Veyra: a soft felt tap, "a fingertip on a wooden desk": a short, warm,
    // nearly sine body on D5 with two quick harmonics, a quiet low tap of
    // noise, no click (smooth attack) and nothing bright (low-pass). Tuned by
    // measurement (tools/sounds/, tests/unit/sounds_veyra_test.cc).
    {587.33f,
     {{1.0f, 1.0f, 0.042f}, {2.0f, 0.22f, 0.020f}, {3.0f, 0.06f, 0.010f}},
     3,
     6.0f,
     0.3f,
     1800.0f,
     0.8f,
     0.004f,
     3200.0f,
     0.60f,
     Attack::kSmooth},
};

// Order = Event values. {delay ms, semitones, gain, decay scale, glide}.
// One key: every pitch is in the major pentatonic over the base (0, 2, 4, 7,
// 9, 12 semitones and their octaves; D major pentatonic in Veyra), so two
// sounds that overlap are consonant. Opening rises, closing falls.
constexpr Gesture kGestures[kEventCount] = {
    /* click     */ {{{0, 9.0f, 0.50f, 0.30f, 0.0f}}, 1},
    /* tabOpen   */ {{{0, 0.0f, 0.72f, 0.7f, -2.0f}, {40, 7.0f, 0.62f, 0.75f, 0.0f}}, 2},
    /* tabClose  */ {{{0, 7.0f, 0.64f, 0.7f, 0.0f}, {40, 0.0f, 0.60f, 0.7f, 2.0f}}, 2},
    /* tabSwitch */ {{{0, 4.0f, 0.50f, 0.45f, -1.0f}}, 1},
    /* menuOpen  */ {{{0, 2.0f, 0.55f, 0.55f, -3.0f}}, 1},
    /* menuClose */ {{{0, 0.0f, 0.45f, 0.50f, 3.0f}}, 1},
    /* pin       */ {{{0, 0.0f, 0.60f, 0.6f, 0.0f}, {65, 12.0f, 0.60f, 0.7f, 0.0f}}, 2},
    /* unpin     */ {{{0, 12.0f, 0.55f, 0.6f, 0.0f}, {65, 0.0f, 0.60f, 0.7f, 0.0f}}, 2},
    /* bookmark  */
    {{{0, 0.0f, 0.55f, 0.7f, 0.0f}, {60, 4.0f, 0.55f, 0.8f, 0.0f}, {120, 7.0f, 0.65f, 1.3f, 0.0f}},
     3},
    /* download  */ {{{0, 7.0f, 0.60f, 0.9f, 0.0f}, {100, 12.0f, 0.70f, 1.35f, 0.0f}}, 2},
    /* error     */ {{{0, -3.0f, 0.70f, 0.9f, 0.0f}, {130, -5.0f, 0.75f, 1.2f, 0.0f}}, 2},
    /* drop      */ {{{0, -5.0f, 0.66f, 0.5f, 2.0f}}, 1},
    /* toggle    */ {{{0, 4.0f, 0.50f, 0.3f, 0.0f}, {34, 9.0f, 0.41f, 0.3f, 0.0f}}, 2},
};

constexpr float kGlideSeconds = 0.025f;
constexpr float kEndFadeSeconds = 0.03f;
constexpr float kChokeMs = 6.0f;
constexpr float kSilent = 1e-5f;  // About -100 dB: a note below this has ended.
// Attack::kSmooth: the toe's level (-43.5 dB) and how fast it is reached.
constexpr float kSmoothToe = 0.0067f;
constexpr float kSmoothToeSeconds = 0.00025f;

}  // namespace

const Timbre& TimbreOf(Pack p) {
  const int i = static_cast<int>(p);
  return kTimbres[i >= 0 && i < kPackCount ? i : 0];
}

const Gesture& GestureOf(Event e) {
  const int i = static_cast<int>(e);
  return kGestures[i >= 0 && i < kEventCount ? i : 0];
}

Synth::Synth(float sample_rate, uint64_t seed) : fs_(std::clamp(sample_rate, 8000.0f, 384000.0f)), rng_(seed) {}

bool Synth::active() const {
  for (const Voice& v : voices_) {
    if (v.active) return true;
  }
  return false;
}

int Synth::live_voices() const {
  int n = 0;
  for (const Voice& v : voices_) n += v.active && v.release_step == 0 ? 1 : 0;
  return n;
}

int Synth::sounding_voices() const {
  int n = 0;
  for (const Voice& v : voices_) n += v.active ? 1 : 0;
  return n;
}

void Synth::Choke(Voice& v, float ms) {
  if (!v.active || v.release_step > 0) return;
  v.release_step = 1.0f / std::max(1.0f, ms * fs_ / 1000.0f);
  ++choked_;
}

void Synth::ReleaseAll() {
  for (Voice& v : voices_) Choke(v, kChokeMs);
}

void Synth::Trigger(Event e, Pack pack, float gain) {
  if (!(gain > 0) || !std::isfinite(gain)) return;
  gain = std::min(gain, 1.0f);
  // A still-sounding instance of the same event gives way (no pile-up).
  for (Voice& v : voices_) {
    if (v.active && v.event == e) Choke(v, kChokeMs);
  }
  // All busy: the oldest one is released.
  if (live_voices() >= kMaxLive) {
    Voice* oldest = nullptr;
    for (Voice& v : voices_) {
      if (v.active && v.release_step == 0 && (!oldest || v.order < oldest->order)) oldest = &v;
    }
    if (oldest) {
      Choke(*oldest, kChokeMs);
      ++stolen_;
    }
  }
  Voice* slot = nullptr;
  for (Voice& v : voices_) {
    if (!v.active) {
      slot = &v;
      break;
    }
  }
  if (!slot) {
    // Every slot is releasing: reuse the one closest to silence.
    for (Voice& v : voices_) {
      if (!slot || v.release < slot->release) slot = &v;
    }
  }
  StartVoice(*slot, e, pack, gain);
}

void Synth::UpdateRotations(NoteState& n) {
  const float factor = n.glide != 0 ? std::exp2(n.glide / 12.0f) : 1.0f;
  for (int k = 0; k < n.osc_count; ++k) {
    Osc& o = n.osc[k];
    const float w = dsp::kTwoPi * n.hz * o.ratio * factor / fs_;
    o.c = std::cos(w);
    o.s = std::sin(w);
  }
}

void Synth::StartVoice(Voice& v, Event e, Pack pack, float gain) {
  const Timbre& tb = TimbreOf(pack);
  const Gesture& g = GestureOf(e);
  v = Voice{};
  v.active = true;
  v.event = e;
  v.order = ++order_;
  v.rng.Seed(static_cast<uint64_t>(rng_.Next()) << 32 | rng_.Next());
  // A little life: up to 12 cents and +-0.5 dB per trigger.
  const float detune = v.rng.Range(-0.12f, 0.12f);
  const float level = gain * v.rng.Range(0.944f, 1.059f);
  float amp_sum = tb.noise_amp;
  for (int k = 0; k < tb.partial_count; ++k) amp_sum += tb.partials[k].amp;
  const float norm = tb.level / std::max(amp_sum, 0.001f);
  const float nyquist_guard = 0.45f * fs_;

  int64_t longest = 0;
  v.note_count = g.note_count;
  for (int i = 0; i < g.note_count; ++i) {
    const Note& note = g.notes[i];
    NoteState& n = v.notes[i];
    n.start = static_cast<int64_t>(note.delay_ms) * static_cast<int64_t>(fs_) / 1000;
    n.hz = tb.base_hz * std::exp2((note.semitones + detune) / 12.0f);
    n.glide = note.glide;
    n.gliding = std::fabs(note.glide) > 0.001f;
    n.glide_mul = std::exp(-static_cast<float>(kSubBlock) / (fs_ * kGlideSeconds));
    n.attack_frames = std::max(1, static_cast<int>(tb.attack_ms * fs_ / 1000.0f));
    n.smooth_attack = tb.attack == Attack::kSmooth;
    n.toe_frames = std::max(1, static_cast<int>(kSmoothToeSeconds * fs_));
    const float amp = note.gain * level * norm;
    const float peak_factor = std::exp2(std::max(0.0f, note.glide) / 12.0f);
    float tau_max = 0;
    n.osc_count = 0;
    for (int k = 0; k < tb.partial_count; ++k) {
      const Partial& p = tb.partials[k];
      if (n.hz * p.ratio * peak_factor >= nyquist_guard) continue;  // No aliasing.
      Osc& o = n.osc[n.osc_count++];
      o.ratio = p.ratio;
      o.amp = p.amp * amp;
      const float tau = std::max(0.001f, p.decay_s * note.decay_scale);
      o.mul = std::exp(-1.0f / (fs_ * tau));
      tau_max = std::max(tau_max, tau);
    }
    if (tb.noise_amp > 0) {
      n.noise_amp = tb.noise_amp * amp;
      const float tau = std::max(0.0005f, tb.noise_decay_s * std::sqrt(note.decay_scale));
      n.noise_mul = std::exp(-1.0f / (fs_ * tau));
      tau_max = std::max(tau_max, tau);
      // The tick follows the note's pitch, half as much (it stays a tick).
      const float fc = std::min(tb.noise_hz * std::exp2(note.semitones / 24.0f), 0.4f * fs_);
      n.noise_bp.BandPass(fs_, fc, tb.noise_q);
    }
    UpdateRotations(n);
    const float held = n.smooth_attack ? tb.attack_ms / 1000.0f : 0.0f;  // No decay during it.
    const float seconds = std::min(held + 6.9f * tau_max, kMaxSeconds);  // -60 dB.
    longest = std::max(longest, n.start + static_cast<int64_t>(seconds * fs_));
  }
  v.max_frames = longest;
  v.use_lowpass = tb.lowpass_hz > 0 && tb.lowpass_hz < 0.45f * fs_;
  if (v.use_lowpass) v.lowpass.LowPass(fs_, tb.lowpass_hz);
}

void Synth::RenderVoice(Voice& v, float* mono, int frames) {
  float buf[kSubBlock] = {};
  bool all_done = true;
  for (int i = 0; i < v.note_count; ++i) {
    NoteState& n = v.notes[i];
    if (n.done) continue;
    all_done = false;
    const int64_t rel = v.t - n.start;  // Frames since the note's start.
    const int begin = rel < 0 ? static_cast<int>(-rel) : 0;
    if (begin >= frames) continue;  // Not started yet.
    if (n.gliding && rel >= 0) {
      n.glide *= n.glide_mul;
      if (std::fabs(n.glide) < 0.005f) {
        n.glide = 0;
        n.gliding = false;
      }
      UpdateRotations(n);
    }
    for (int f = begin; f < frames; ++f) {
      const int64_t tn = rel + f;
      // A smooth attack holds the decay until it is complete (energy goes in
      // while the felt touches, then rings out), so short notes keep their peak.
      const bool hold = n.smooth_attack && tn < n.attack_frames;
      float s = 0;
      for (int k = 0; k < n.osc_count; ++k) {
        Osc& o = n.osc[k];
        const float nx = o.x * o.c - o.y * o.s;
        o.y = o.x * o.s + o.y * o.c;
        o.x = nx;
        s += o.amp * o.y;
        if (!hold) o.amp *= o.mul;
      }
      if (n.noise_amp > kSilent) {
        s += n.noise_amp * n.noise_bp.Process(v.rng.Bipolar());
        if (!hold) n.noise_amp *= n.noise_mul;
      }
      if (tn < n.attack_frames) {
        const float x = static_cast<float>(tn + 1) / static_cast<float>(n.attack_frames);
        if (n.smooth_attack) {
          // A faint toe (kSmoothToe, reached in 0.25 ms: the sound starts at
          // once), then smoothstep cubed: flat at both ends, no click.
          const float toe = kSmoothToe * std::min(1.0f, static_cast<float>(tn + 1) /
                                                            static_cast<float>(n.toe_frames));
          const float g = x * x * (3.0f - 2.0f * x);
          s *= toe + (1.0f - kSmoothToe) * g * g * g;
        } else {
          s *= x;
        }
      }
      buf[f] += s;
    }
    // Keep the oscillators on the unit circle (first-order 1/sqrt near 1).
    bool loud = n.noise_amp > kSilent;
    for (int k = 0; k < n.osc_count; ++k) {
      Osc& o = n.osc[k];
      const float r = 0.5f * (3.0f - (o.x * o.x + o.y * o.y));
      o.x *= r;
      o.y *= r;
      loud = loud || o.amp > kSilent;
    }
    if (!loud && rel + frames > n.attack_frames) n.done = true;
  }

  const float fade_frames = kEndFadeSeconds * fs_;
  for (int f = 0; f < frames; ++f) {
    float s = v.use_lowpass ? v.lowpass.Process(buf[f]) : buf[f];
    const int64_t t = v.t + f;
    const float left = static_cast<float>(v.max_frames - t);
    if (left < fade_frames) s *= std::max(0.0f, left / fade_frames);
    if (v.release_step > 0) {
      v.release = std::max(0.0f, v.release - v.release_step);
      s *= v.release;
    }
    mono[f] += s;
  }
  v.t += frames;
  if (all_done || v.t >= v.max_frames || (v.release_step > 0 && v.release <= 0)) v.active = false;
}

void Synth::Render(float* stereo, int frames) {
  while (frames > 0) {
    const int n = std::min(frames, kSubBlock);
    std::fill(mono_, mono_ + n, 0.0f);
    for (Voice& v : voices_) {
      if (v.active) RenderVoice(v, mono_, n);
    }
    for (int i = 0; i < n; ++i) {
      float s = mono_[i];
      if (!std::isfinite(s)) {
        s = 0;
        ++non_finite_;
      }
      s = dsp::SoftClip(s);
      peak_ = std::max(peak_, std::fabs(s));
      stereo[2 * i] = s;
      stereo[2 * i + 1] = s;
    }
    stereo += 2 * n;
    frames -= n;
  }
}

}  // namespace veyra::sounds
