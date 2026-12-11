#include "app/features/agent/core/allowlist.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <string>

namespace veyra::agent {
namespace {

// Keep each group's block sorted; the unit test checks there are no duplicates and nothing forbidden.
const std::vector<std::string_view> kAllowedCommands = {
    // ---- Tabs & windows (window commands, app/core/veyra_window_tabs.cc, veyra_window_tabsplus.cc).
    "groups.addTabs",
    "groups.create",
    "groups.move",
    "groups.removeTabs",
    "groups.ungroup",
    "groups.update",
    "tabs.closeMany",  // close_tabs: sensitive when more than one tab.
    "tabs.duplicate",
    "tabs.keepAwake",
    "tabs.move",
    "tabs.moveToNewWindow",
    "tabs.mute",
    "tabs.pin",
    "tabs.rename",
    "tabs.sleep",
    // ---- Session (app/features/session): recently closed tabs.
    "session.recentlyClosed",
    "session.reopen",

    // ---- Veyra features (bookmarks, history, downloads, reading list, Vault, Stash, workspace, settings,
    // shields, sync, ...): added by their tool groups below this line.
};

bool StartsWith(std::string_view s, std::string_view prefix) { return s.substr(0, prefix.size()) == prefix; }

std::string Lower(std::string_view s) {
  std::string out(s);
  for (char& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return out;
}

}  // namespace

bool IsForbiddenCommand(std::string_view cmd) {
  // Whole areas: the password manager, the profile list (process-wide), the connector itself (an agent must
  // never approve, enable or configure itself), extensions management, quitting.
  static constexpr std::array<std::string_view, 7> kForbiddenPrefixes = {
      "passwords.", "profiles.", "agent.", "extensions.", "app.", "events.", "ui.",
  };
  for (std::string_view p : kForbiddenPrefixes) {
    if (StartsWith(cmd, p)) return true;
  }
  // Words that mark secrets, keys and test hooks in any feature's command names.
  const std::string lower = Lower(cmd);
  static constexpr std::array<std::string_view, 12> kForbiddenWords = {
      "test",  "secret", "password", "recovery", "keystore", "privatekey",
      "token", "pairing", "export",  "import",   "credential", "cookie",
  };
  for (std::string_view w : kForbiddenWords) {
    if (lower.find(w) != std::string::npos) return true;
  }
  return false;
}

bool IsBridgeCommandAllowed(std::string_view cmd) {
  if (cmd.empty() || cmd.size() > 64 || IsForbiddenCommand(cmd)) return false;
  return std::find(kAllowedCommands.begin(), kAllowedCommands.end(), cmd) != kAllowedCommands.end();
}

bool IsWindowCommand(std::string_view cmd) {
  return StartsWith(cmd, "tabs.") || StartsWith(cmd, "groups.") || StartsWith(cmd, "nav.") ||
         StartsWith(cmd, "window.") || cmd == "commands.run";
}

const std::vector<std::string_view>& AllowedCommands() { return kAllowedCommands; }

}  // namespace veyra::agent
