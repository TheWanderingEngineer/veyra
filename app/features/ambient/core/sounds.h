// The ambient sound library (AMB-003): every sound is synthesized live from
// noise and simple physical models, so nothing is downloaded or bundled, and
// nothing loops (no seams): each generator is an endless, non-repeating
// stochastic process seeded per layer.
//
//   white / pink / brown  colored noise, partly decorrelated left/right
//   rain                  band-limited bed + dense noise-grain patter (two
//                         surface timbres) + sparse resonant drop "plinks"
//                         with a rising pitch + low body
//   storm                 heavy rain + thunder: brown-noise rumbles made of
//                         several rolls, a low-pass that sweeps down, an
//                         occasional close crack; every 18-50 s
//   wind                  pink noise through two band-passes whose center
//                         and Q follow slow gusts, a gust-driven whistle and
//                         a low rumble
//   waves                 swell events (approach, crash, wash) shaping a
//                         low-pass over brown/pink noise, foam fizz on the
//                         crash, a distant surf bed
//   stream                broadband water bed + jittering band-pass "babble"
//                         resonators + Minnaert-style bubbles (rising sine,
//                         decay from van den Doel's bubble model)
//   fire                  low roar and whoosh with flicker, faint hiss,
//                         power-law crackles in clusters with resonant
//                         bodies, rare pops
//   crickets              field crickets (pulsed 3.8-5.2 kHz chirps) and
//                         tree crickets (long trills) at different distances
//                         and positions, irregular rests, a distant chorus
//   fan                   airflow noise with the blade-pass tone and its
//                         amplitude modulation, slow speed wobble
//
// Not made here because synthesis does not sound convincing: birdsong and
// cafe murmur (they need CC0 recordings, docs/bridge/ambient.md).
//
// Levels: at volume 1 every sound has an RMS of roughly 0.07-0.16 (about
// -23..-16 dBFS), so a mix of a few layers stays below the master limiter.
// CEF-free, unit tested (tests/unit/ambient_dsp_test.cc).
//
// Covers: AMB-003

#pragma once

#include <cstdint>
#include <memory>
#include <string_view>
#include <vector>

namespace veyra::ambient {

struct SoundInfo {
  const char* id;     // Stable id used by mixes and the bridge.
  const char* name;   // English display name.
  const char* group;  // "nature", "noise" or "indoor".
};

// Every sound, in display order.
const std::vector<SoundInfo>& Catalog();
bool IsKnownSound(std::string_view id);

// One endless sound. Not thread-safe; used by one audio thread.
class Generator {
 public:
  virtual ~Generator() = default;
  // Writes (overwrites) |frames| <= dsp::kBlock stereo frames.
  virtual void Render(float* left, float* right, int frames) = 0;
};

// A new generator for |id| at |sample_rate| (8000..192000), or null for an
// unknown id. |seed| makes the random process reproducible (tests).
std::unique_ptr<Generator> CreateGenerator(std::string_view id, float sample_rate,
                                           uint64_t seed);

}  // namespace veyra::ambient
