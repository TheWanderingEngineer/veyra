#include "app/services/commands/recent_commands.h"

#include <algorithm>

#include "app/services/commands/command_registry.h"

namespace veyra::commands {

// static
RecentCommands RecentCommands::Parse(std::string_view stored) {
  RecentCommands out;
  size_t pos = 0;
  while (pos <= stored.size() && out.ids_.size() < kMaxRecentCommands) {
    const size_t end = std::min(stored.find(',', pos), stored.size());
    const std::string_view id = stored.substr(pos, end - pos);
    if (Registry::IsValidId(id) &&
        std::find(out.ids_.begin(), out.ids_.end(), id) == out.ids_.end()) {
      out.ids_.emplace_back(id);
    }
    pos = end + 1;
  }
  return out;
}

bool RecentCommands::Push(std::string_view id) {
  if (!Registry::IsValidId(id)) return false;
  Remove(id);
  ids_.insert(ids_.begin(), std::string(id));
  if (ids_.size() > kMaxRecentCommands) ids_.resize(kMaxRecentCommands);
  return true;
}

void RecentCommands::Remove(std::string_view id) {
  ids_.erase(std::remove(ids_.begin(), ids_.end(), id), ids_.end());
}

std::string RecentCommands::Serialize() const {
  std::string out;
  for (const std::string& id : ids_) {
    if (!out.empty()) out += ',';
    out += id;
  }
  return out;
}

}  // namespace veyra::commands
