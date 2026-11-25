// Placeholder while the player protocol is explored (replaced below).
#include "app/features/ambient/ambient_youtube_selftest.h"

#include "app/features/ambient/ambient_feature.h"
#include "include/base/cef_logging.h"

namespace veyra {

void AmbientYoutubeSelfTest::Begin(AmbientFeature* f) {
  LOG(WARNING) << "AMBYTTEST start";
}

void AmbientYoutubeSelfTest::Step(AmbientFeature*, int) {}
void AmbientYoutubeSelfTest::Later(AmbientFeature*, int, int) {}
void AmbientYoutubeSelfTest::Finish(AmbientFeature*, bool) {}

}  // namespace veyra
