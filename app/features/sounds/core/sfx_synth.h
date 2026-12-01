// The UI sound synthesizer (SFX-002, SFX-003, SFX-004): every sound is made
// on the fly from a few decaying sine partials and a short filtered noise
// transient. No samples, no files, no allocation after construction.
//
//   Timbre   a pack's instrument: partial ratios, amplitudes and decays, the
//            attack, a noise "tick" and a gentle low-pass (Veyra, Soft
//            clicks, Glass, Wood, Minimal tones).
//   Gesture  an event's notes: when each starts, its pitch (semitones over
//            the pack's base), level, length and a short pitch glide (tab
//            open rises, tab close falls, a bookmark is a small arpeggio).
//   Voice    one playing gesture. At most kMaxLive voices sound at once: a
//            new instance of the same event chokes the old one (6 ms
//            release), the oldest voice is released when all are busy, and
//            every voice ends by itself (at most ~1 s; -60 dB).
//
// Sines are quadrature oscillators (a rotation per sample, renormalized per
// 32-frame sub-block), so a sounding voice costs a few multiplies per
// partial per frame and nothing at all once it ended. Output is mono
// duplicated to stereo, soft-limited (never beyond [-1, 1], never NaN).
// Lives on the audio thread (sfx_player.h). DSP blocks are the ambient
// player's (app/features/ambient/core/dsp.h).
// CEF-free, unit tested (tests/unit/sounds_synth_test.cc).
//
// Covers: SFX-002, SFX-003, SFX-004

#pragma once

#include <cstdint>

#include "app/features/ambient/core/dsp.h"
#include "app/features/sounds/core/sfx_model.h"

namespace veyra::sounds {

struct Partial {
  float ratio;    // Of the note's frequency.
  float amp;      // Relative.
  float decay_s;  // Time constant of the exponential decay.
};

// How a note's attack rises over attack_ms.
enum class Attack : int {
  kLinear = 0,  // A straight ramp: a crisp start (Soft, Glass, Wood, Tones).
  kSmooth,      // A faint toe (-45 dB within 0.25 ms, so the sound starts at once), then
                // smoothstep cubed: flat at both ends, so a 6 ms attack has no click
                // at all (Veyra's felt tap: the first 1 ms stays 40 dB under the peak).
};

struct Timbre {
  float base_hz;
  Partial partials[4];
  int partial_count;
  float attack_ms;
  float noise_amp;      // Relative to the partials.
  float noise_hz;       // Band-pass center at the base pitch.
  float noise_q;
  float noise_decay_s;
  float lowpass_hz;     // 0: none.
  float level;          // Trim between packs.
  Attack attack = Attack::kLinear;
};

struct Note {
  int delay_ms;
  float semitones;      // Over the pack's base pitch.
  float gain;
  float decay_scale;    // Scales every decay of the timbre.
  float glide;          // Starts this many semitones off and settles (~25 ms).
};

struct Gesture {
  Note notes[3];
  int note_count;
};

const Timbre& TimbreOf(Pack p);
const Gesture& GestureOf(Event e);

class Synth {
 public:
  static constexpr int kMaxLive = 4;       // Voices sounding (not releasing).
  static constexpr int kSlots = 6;         // Releasing voices need room too.
  static constexpr int kSubBlock = 32;
  static constexpr float kMaxSeconds = 1.0f;

  explicit Synth(float sample_rate, uint64_t seed = 0x5f3759df);
  Synth(const Synth&) = delete;
  Synth& operator=(const Synth&) = delete;

  // Starts |e| in |pack| at linear |gain| (EventGain x Gate gain); 0 or
  // less does nothing. Sounds from the next rendered frame on.
  void Trigger(Event e, Pack pack, float gain);
  // Writes |frames| interleaved stereo frames (silence when idle).
  void Render(float* stereo, int frames);
  // Releases every voice over ~6 ms.
  void ReleaseAll();

  bool active() const;
  int live_voices() const;
  int sounding_voices() const;
  float sample_rate() const { return fs_; }
  // Largest |sample| since ResetPeak(); non-finite samples replaced by 0.
  float peak() const { return peak_; }
  void ResetPeak() { peak_ = 0; }
  uint64_t non_finite() const { return non_finite_; }
  uint64_t voices_stolen() const { return stolen_; }
  uint64_t voices_choked() const { return choked_; }

 private:
  struct Osc {
    float x = 1, y = 0;  // cos / sin of the phase.
    float c = 1, s = 0;  // Rotation per frame.
    float amp = 0;       // Envelope.
    float mul = 1;       // Per-frame decay.
    float ratio = 1;
  };
  struct NoteState {
    int64_t start = 0;   // Frames after the voice started.
    float hz = 0;        // Settled frequency.
    float glide = 0;     // Current offset in semitones.
    float glide_mul = 1; // Per sub-block.
    bool gliding = false;
    Osc osc[4];
    int osc_count = 0;
    float noise_amp = 0, noise_mul = 1;
    ambient::dsp::Biquad noise_bp;
    int attack_frames = 1;
    bool smooth_attack = false;
    int toe_frames = 1;
    bool done = false;
  };
  struct Voice {
    bool active = false;
    Event event = Event::kClick;
    uint64_t order = 0;      // Trigger sequence (oldest = smallest).
    int64_t t = 0;           // Frames rendered.
    int64_t max_frames = 0;  // Ends here (faded over the last 30 ms).
    NoteState notes[3];
    int note_count = 0;
    float release = 1;       // 1 until choked, then ramps to 0.
    float release_step = 0;
    ambient::dsp::OnePole lowpass;
    bool use_lowpass = false;
    ambient::dsp::Rng rng{1};
  };

  void StartVoice(Voice& v, Event e, Pack pack, float gain);
  void Choke(Voice& v, float ms);
  void RenderVoice(Voice& v, float* mono, int frames);
  void UpdateRotations(NoteState& n);

  const float fs_;
  ambient::dsp::Rng rng_;
  Voice voices_[kSlots];
  uint64_t order_ = 0;
  float mono_[kSubBlock];
  float peak_ = 0;
  uint64_t non_finite_ = 0;
  uint64_t stolen_ = 0;
  uint64_t choked_ = 0;
};

}  // namespace veyra::sounds
