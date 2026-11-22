// Recently run commands, most recent first (KEY-003: the command palette
// shows them first for an empty query). Kept per profile in the profile's
// prefs as one string ("palette.recentCommands": ids joined by ','), never
// for private windows (the caller decides).
//
// CEF-free (unit tested in tests/unit/commands_recent_test.cc).

#pragma once

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace veyra::commands {

inline constexpr char kRecentCommandsPref[] = "palette.recentCommands";
inline constexpr size_t kMaxRecentCommands = 12;

class RecentCommands {
 public:
  RecentCommands() = default;
  // Parses a stored value; invalid ids and duplicates are dropped, at most
  // kMaxRecentCommands are kept.
  static RecentCommands Parse(std::string_view stored);

  // Moves |id| to the front (adds it if new); drops the oldest beyond the
  // limit. Invalid ids are ignored (returns false).
  bool Push(std::string_view id);
  // Removes |id| (e.g. a command that no longer exists).
  void Remove(std::string_view id);

  std::string Serialize() const;
  const std::vector<std::string>& ids() const { return ids_; }

 private:
  std::vector<std::string> ids_;
};

}  // namespace veyra::commands
