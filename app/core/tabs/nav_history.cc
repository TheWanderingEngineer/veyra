#include "app/core/tabs/nav_history.h"

#include <cstdlib>

namespace veyra::tabs {
namespace {

std::string MenuUrl(const std::string& url) { return url.size() > kNavMaxUrl ? url.substr(0, kNavMaxUrl) : url; }

}  // namespace

std::vector<NavStep> NavSteps(const std::vector<NavEntry>& entries, int current, bool forward,
                              size_t limit) {
  std::vector<NavStep> out;
  const int count = static_cast<int>(entries.size());
  if (current < 0 || current >= count) return out;
  const int step = forward ? 1 : -1;
  for (int i = current + step; i >= 0 && i < count && out.size() < limit; i += step) {
    out.push_back({i - current, MenuUrl(entries[i].url), entries[i].title});
  }
  return out;
}

std::optional<int> ResolveNavJump(const std::vector<NavEntry>& entries, int current, int offset,
                                  const std::string& url) {
  const int count = static_cast<int>(entries.size());
  if (url.empty() || offset == 0 || std::abs(offset) > kNavMaxOffset || current < 0 ||
      current >= count) {
    return std::nullopt;
  }
  const int target = current + offset;
  if (target >= 0 && target < count && MenuUrl(entries[target].url) == url) return target;
  // The entry showing |url| in the same direction, nearest to |target|.
  std::optional<int> best;
  const int step = offset > 0 ? 1 : -1;
  for (int i = current + step; i >= 0 && i < count; i += step) {
    if (MenuUrl(entries[i].url) != url) continue;
    if (!best || std::abs(i - target) < std::abs(*best - target)) best = i;
  }
  return best;
}

}  // namespace veyra::tabs
