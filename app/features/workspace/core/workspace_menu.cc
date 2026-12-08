#include "app/features/workspace/core/workspace_menu.h"

#include <algorithm>
#include <vector>

namespace veyra::workspace {

std::string DefaultMenuPref() {
  std::string out;
  for (std::string_view item : kMenuItems) {
    if (!out.empty()) out += ',';
    out += item;
  }
  return out;
}

std::string NormalizeMenuPref(std::string_view stored) {
  if (stored.size() > 512) stored = stored.substr(0, 512);
  std::vector<std::string> out;
  std::vector<std::string_view> seen;
  size_t start = 0;
  while (start <= stored.size()) {
    const size_t comma = stored.find(',', start);
    std::string_view part = stored.substr(start, comma == std::string_view::npos ? std::string_view::npos : comma - start);
    const bool hidden = !part.empty() && part.front() == '!';
    if (hidden) part.remove_prefix(1);
    const auto known = std::find(std::begin(kMenuItems), std::end(kMenuItems), part);
    if (known != std::end(kMenuItems) && std::find(seen.begin(), seen.end(), *known) == seen.end()) {
      seen.push_back(*known);
      out.push_back((hidden ? "!" : "") + std::string(*known));
    }
    if (comma == std::string_view::npos) break;
    start = comma + 1;
  }
  for (std::string_view item : kMenuItems) {
    if (std::find(seen.begin(), seen.end(), item) == seen.end()) out.emplace_back(item);
  }
  std::string joined;
  for (const std::string& s : out) {
    if (!joined.empty()) joined += ',';
    joined += s;
  }
  return joined;
}

}  // namespace veyra::workspace
