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
    // Favorites (tools_bookmarks.cc).
    "bookmarks.add", "bookmarks.deleted", "bookmarks.lookup", "bookmarks.move", "bookmarks.open", "bookmarks.remove",
    "bookmarks.restore", "bookmarks.search", "bookmarks.tree", "bookmarks.update",
    // History and downloads (tools_history.cc); history.getSettings: the retention setting.
    "history.delete", "history.deleteHost", "history.deleteRange", "history.deleteVisits", "history.getSettings",
    "history.search", "history.setRetention", "history.topSites",
    "downloads.cancel", "downloads.list", "downloads.pause", "downloads.remove", "downloads.resume", "downloads.retry",
    // Reading list and reader view (tools_readinglist.cc, tools_other.cc).
    "readinglist.add", "readinglist.list", "readinglist.open", "readinglist.remove", "readinglist.setRead",
    "readinglist.tabState", "readinglist.toggleReader",
    // Vault and Stash (tools_vault.cc); vault.settings / stash.status: their settings.
    "stash.addText", "stash.delete", "stash.list", "stash.open", "stash.setTtl", "stash.status", "stash.toVault",
    "vault.createFolder", "vault.createLink", "vault.createNote", "vault.folders", "vault.get", "vault.list",
    "vault.move", "vault.note", "vault.open", "vault.rename", "vault.restore", "vault.search", "vault.setSettings",
    "vault.setTags", "vault.settings", "vault.status", "vault.trash",
    // Workspace documents (tools_workspace.cc).
    "workspace.create", "workspace.delete", "workspace.get", "workspace.list", "workspace.openDoc",
    "workspace.restore", "workspace.save",
    // Settings (tools_settings.cc, core/settings_catalog.cc): the getters and setters the Settings page uses.
    "ambient.setSettings", "clipshare.setOtherApps", "memory.getSettings", "memory.setSettings", "newtab.getConfig",
    "newtab.setConfig", "privacy.getDefaults", "privacy.getSettings", "privacy.setDefault", "privacy.setDns",
    "privacy.setSettings", "reliability.setHardwareAcceleration", "reliability.status", "search.setDefault",
    "search.setSuggest", "session.getStartup", "session.setStartup", "settings.set", "sounds.setSettings",
    "sync.setMeteredMode", "synctabs.setSidebar", "translate.getConfig", "translate.setConfig",
    "update.setAutoCheck", "update.setChannel", "update.status", "wheel.set",
    // Shields (tools_shields.cc).
    "shields.get", "shields.getSettings", "shields.setList", "shields.setSettings", "shields.setSite",
    // Sync and devices (tools_sync.cc). sync.status replies are reduced to plain fields before an agent sees them.
    "sync.status", "synctabs.devices", "synctabs.list", "synctabs.send",
    // Others (tools_other.cc); commands.run: run_palette_command, its ids limited by the tool's enum.
    "commands.run",
    "ambient.getLibrary", "ambient.getState", "ambient.pause", "ambient.play", "ambient.setTimer",
    "translate.showOriginal", "translate.tabState", "translate.translatePage", "wheel.get",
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
  // never approve, enable or configure itself), extensions management, quitting, the VPN (VPN-008: keys, and an
  // agent must not switch the owner's VPN or see its locations; a read-only status tool may come later).
  static constexpr std::array<std::string_view, 8> kForbiddenPrefixes = {
      "passwords.", "profiles.", "agent.", "extensions.", "app.", "events.", "ui.", "vpn.",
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
