#include "app/features/sync/core/hlc.h"

#include <algorithm>

namespace veyra::sync {

uint64_t Hlc::Tick() {
  const uint64_t pt = Wall();
  const uint64_t lp = last_ >> 16, lc = last_ & 0xffff;
  if (pt > lp) {
    last_ = pt << 16;
  } else if (lc < 0xffff) {
    last_ = (lp << 16) | (lc + 1);
  } else {
    last_ = (lp + 1) << 16;  // Counter overflow: borrow from the next millisecond.
  }
  return last_;
}

bool Hlc::Observe(uint64_t r) {
  const uint64_t pt = Wall();
  const uint64_t rp = r >> 16;
  if (rp > pt + 24ull * 3600 * 1000) return false;
  const uint64_t lp = last_ >> 16, lc = last_ & 0xffff, rc = r & 0xffff;
  const uint64_t np = std::max({lp, rp, pt});
  uint64_t nc = 0;
  if (np == lp && np == rp) {
    nc = std::max(lc, rc) + 1;
  } else if (np == lp) {
    nc = lc + 1;
  } else if (np == rp) {
    nc = rc + 1;
  }
  if (nc > 0xffff) {
    last_ = (np + 1) << 16;
  } else {
    last_ = (np << 16) | nc;
  }
  return true;
}

}  // namespace veyra::sync
