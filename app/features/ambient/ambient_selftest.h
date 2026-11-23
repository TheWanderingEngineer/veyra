// --veyra-ambient-test[=measure]: end-to-end check of the ambient player
// (app/features/ambient/ambient_selftest.cc, run by
// tests/ambient/ambient_e2e.ps1).

#pragma once

namespace veyra {

class AmbientFeature;

class AmbientSelfTest {
 public:
  // Called from AmbientFeature::Start when the switch is present.
  static void Begin(AmbientFeature* feature);

 private:
  static void Step(AmbientFeature* f, int step);
  static void Measure(AmbientFeature* f, int step);
  static void Later(AmbientFeature* f, int step, int delay_ms, bool measure = false);
  static void Finish(AmbientFeature* f);
};

}  // namespace veyra
