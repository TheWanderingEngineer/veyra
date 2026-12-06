#include "app/core/tabs/tab_preview.h"

namespace veyra::tabs {

CropRect ThumbnailCrop(int width, int height) {
  if (width < 64 || height < 40) return {};
  // width / height <= 16 / 10: the top of the page, full width.
  if (int64_t{width} * 10 <= int64_t{height} * 16) {
    return {0, 0, width, static_cast<int>(int64_t{width} * 10 / 16)};
  }
  const int w = static_cast<int>(int64_t{height} * 16 / 10);
  return {(width - w) / 2, 0, w, height};
}

bool ThumbnailWanted(const ThumbnailState& state, int64_t now_ms, int64_t min_age_ms) {
  if (!state.enabled || !state.visible || state.loading) return false;
  return state.last_ms == 0 || now_ms - state.last_ms >= min_age_ms;
}

}  // namespace veyra::tabs
