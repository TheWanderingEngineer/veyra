// Covers: SFX-002 (the Veyra pack, the default style: a soft felt tap, measured
// against the sound direction in docs/design/REDESIGN.md section 6: warm, no
// click, short tails, no louder than Soft clicks; one key for every gesture).
// Measurements: tools/sounds/sfx_measure.h (the same code as veyra_sfx_render).

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include "app/features/sounds/core/sfx_model.h"
#include "app/features/sounds/core/sfx_synth.h"
#include "tests/gtest/include/gtest/gtest.h"
#include "tools/sounds/sfx_measure.h"

namespace veyra::sounds {
namespace {

constexpr uint64_t kSeeds[] = {1, 2, 3, 0x5eed, 0xC0FFEE, 987654321};

bool SingleTap(Event e) {
  return e == Event::kClick || e == Event::kTabSwitch || e == Event::kMenuOpen ||
         e == Event::kMenuClose || e == Event::kDrop || e == Event::kToggle;
}

bool Finished(Event e) {
  return e == Event::kBookmark || e == Event::kDownload || e == Event::kError;
}

std::string Name(Event e, uint64_t seed) {
  return std::string(EventId(e)) + " seed " + std::to_string(seed);
}

TEST(SoundsVeyra, TheTimbreIsAFeltTapOnD5) {
  const Timbre& t = TimbreOf(Pack::kVeyra);
  EXPECT_NEAR(t.base_hz, 587.33f, 0.01f);  // D5.
  EXPECT_EQ(t.attack, Attack::kSmooth);
  EXPECT_GE(t.attack_ms, 4.0f);
  EXPECT_LE(t.attack_ms, 8.0f);
  EXPECT_GT(t.lowpass_hz, 0.0f);
  EXPECT_LE(t.lowpass_hz, 3500.0f);
  // The other packs keep their linear attack (they sound exactly as before).
  for (Pack p : {Pack::kSoft, Pack::kGlass, Pack::kWood, Pack::kTones}) {
    EXPECT_EQ(TimbreOf(p).attack, Attack::kLinear);
  }
}

TEST(SoundsVeyra, EveryGestureIsInOneKey) {
  // Major pentatonic over the base (D major pentatonic in Veyra): 0, 2, 4, 7, 9 and octaves.
  for (int i = 0; i < kEventCount; ++i) {
    const Gesture& g = GestureOf(static_cast<Event>(i));
    ASSERT_GE(g.note_count, 1);
    ASSERT_LE(g.note_count, 3);
    for (int k = 0; k < g.note_count; ++k) {
      const float st = g.notes[k].semitones;
      ASSERT_EQ(st, std::round(st)) << EventId(static_cast<Event>(i));
      const int pc = ((static_cast<int>(st) % 12) + 12) % 12;
      EXPECT_TRUE(pc == 0 || pc == 2 || pc == 4 || pc == 7 || pc == 9)
          << EventId(static_cast<Event>(i)) << " " << st;
    }
  }
  // Unpin is pin mirrored; drop lands low, toggle is a tiny pair.
  EXPECT_EQ(GestureOf(Event::kUnpin).notes[0].semitones, GestureOf(Event::kPin).notes[1].semitones);
  EXPECT_EQ(GestureOf(Event::kUnpin).notes[1].semitones, GestureOf(Event::kPin).notes[0].semitones);
  EXPECT_EQ(GestureOf(Event::kDrop).note_count, 1);
  EXPECT_LT(GestureOf(Event::kDrop).notes[0].semitones, 0.0f);
  EXPECT_EQ(GestureOf(Event::kToggle).note_count, 2);
}

TEST(SoundsVeyra, WarmNothingBright) {
  for (int i = 0; i < kEventCount; ++i) {
    const Event e = static_cast<Event>(i);
    for (uint64_t seed : kSeeds) {
      const measure::Measurement m =
          measure::Analyze(measure::RenderEvent(e, Pack::kVeyra, 1.0f, seed));
      SCOPED_TRACE(Name(e, seed));
      EXPECT_LT(m.hf_share, 0.05);  // Less than 5 % of the energy above 3 kHz.
      EXPECT_LT(m.centroid_hz, 2200.0);
    }
  }
}

TEST(SoundsVeyra, SoftAttackWithoutAClick) {
  for (int i = 0; i < kEventCount; ++i) {
    const Event e = static_cast<Event>(i);
    for (uint64_t seed : kSeeds) {
      const std::vector<float> x = measure::RenderEvent(e, Pack::kVeyra, 1.0f, seed);
      const measure::Measurement m = measure::Analyze(x);
      SCOPED_TRACE(Name(e, seed));
      // The first millisecond stays 40 dB under the peak (no click) ...
      EXPECT_LT(m.onset_db, -40.0);
      // ... yet the sound starts at once (above -60 dBFS within 1 ms) ...
      EXPECT_GE(m.audible_ms, 0.0);
      EXPECT_LT(m.audible_ms, 1.0);
      // ... and rises over several milliseconds (a 4-8 ms attack, not a tick).
      double early = 0;
      for (int k = 0; k < static_cast<int>(measure::kRate * 0.003f); ++k) {
        early = std::max(early, static_cast<double>(std::fabs(x[static_cast<size_t>(k)])));
      }
      EXPECT_LT(measure::Db(early / m.peak), -8.0);
    }
  }
}

TEST(SoundsVeyra, TailsAreShort) {
  for (int i = 0; i < kEventCount; ++i) {
    const Event e = static_cast<Event>(i);
    const Gesture& g = GestureOf(e);
    const double last_note_ms = g.notes[g.note_count - 1].delay_ms;
    for (uint64_t seed : kSeeds) {
      const measure::Measurement m =
          measure::Analyze(measure::RenderEvent(e, Pack::kVeyra, 1.0f, seed));
      SCOPED_TRACE(Name(e, seed));
      if (SingleTap(e)) {
        EXPECT_LE(m.length_ms, 220.0);  // At -60 dB within 220 ms.
      } else if (Finished(e)) {
        EXPECT_LE(m.length_ms, 500.0);  // "Something finished": within 500 ms.
      } else {
        EXPECT_LE(m.length_ms - last_note_ms, 220.0);  // Two-note gestures: each tail under 220 ms.
      }
    }
  }
}

TEST(SoundsVeyra, NoLouderThanSoftClicks) {
  const Settings defaults = DefaultSettings();
  for (int i = 0; i < kEventCount; ++i) {
    const Event e = static_cast<Event>(i);
    for (uint64_t seed : kSeeds) {
      // The same seed: the same small random detune and level in both packs.
      const measure::Measurement v =
          measure::Analyze(measure::RenderEvent(e, Pack::kVeyra, 1.0f, seed));
      const measure::Measurement s =
          measure::Analyze(measure::RenderEvent(e, Pack::kSoft, 1.0f, seed));
      SCOPED_TRACE(Name(e, seed));
      EXPECT_LE(v.peak, s.peak);
      // At 100 / 100: quiet, but there (about -16 to -8 dBFS).
      EXPECT_GE(v.peak_dbfs, -16.5);
      EXPECT_LE(v.peak_dbfs, -8.0);
      if (seed == kSeeds[0]) {
        std::printf(
            "  veyra %-10s peak %6.1f dBFS (soft %6.1f) length %4.0f ms >3k %.2f %% onset %5.1f dB"
            " loud %6.1f (soft %6.1f)\n",
            EventId(e), v.peak_dbfs, s.peak_dbfs, v.length_ms, 100 * v.hf_share, v.onset_db,
            v.loudness_db, s.loudness_db);
      }
    }
    // At the default volumes (master 70, the event's own): well under full scale.
    const measure::Measurement d =
        measure::Analyze(measure::RenderEvent(e, Pack::kVeyra, EventGain(defaults, e), kSeeds[0]));
    SCOPED_TRACE(EventId(e));
    EXPECT_GE(d.peak_dbfs, -37.0);
    EXPECT_LE(d.peak_dbfs, -14.0);
  }
}

}  // namespace
}  // namespace veyra::sounds
