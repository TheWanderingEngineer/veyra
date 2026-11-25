// --veyra-ambient-yt-test[=<youtube url>]: end-to-end check of the ambient
// player's YouTube sources (app/features/ambient/ambient_youtube_selftest.cc,
// run by tests/ambient/ambient_youtube_e2e.ps1). Needs the network: it
// plays a real video in the hidden browser, muted at the OS level by
// nothing, so it keeps the volume at a whisper and lasts a few seconds.

#pragma once

namespace veyra {

class AmbientFeature;

class AmbientYoutubeSelfTest {
 public:
  // Called from AmbientFeature::Start when the switch is present.
  static void Begin(AmbientFeature* feature);

 private:
  static void Step(AmbientFeature* f, int step);
  static void Later(AmbientFeature* f, int step, int delay_ms);
  static void Finish(AmbientFeature* f, bool skipped);
};

}  // namespace veyra
