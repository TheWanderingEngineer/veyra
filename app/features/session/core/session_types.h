// Plain data types and URL rules shared by the session model, the session
// store and the session feature. CEF-free (unit tested).
// Covers: SES-001, SES-002, SES-003, STR-001, STR-002

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace veyra::session {

// One tab event, as delivered by the window code (mirror of veyra::TabInfo
// without the CEF dependency).
struct TabState {
  int window_id = 0;
  int tab_id = 0;
  int index = 0;
  std::string url;
  std::string title;
  bool active = false;
};

struct SavedTab {
  std::string url;
  std::string title;

  bool operator==(const SavedTab&) const = default;
};

struct SavedWindow {
  std::vector<SavedTab> tabs;  // In tab order.
  int active_index = 0;        // Index into |tabs|.

  bool operator==(const SavedWindow&) const = default;
};

// Windows in the order they were opened.
struct SessionData {
  std::vector<SavedWindow> windows;

  int TabCount() const;
  bool operator==(const SessionData&) const = default;
};

enum class ClosedKind { kTab = 0, kWindow = 1 };

// One entry of the recently-closed list.
struct ClosedItem {
  // Stable for the process lifetime only (bridge "session.reopen {id}").
  // Assigned by SessionModel; not persisted.
  int64_t id = 0;
  ClosedKind kind = ClosedKind::kTab;
  int64_t closed_at_ms = 0;  // Wall clock, ms since the Unix epoch.
  // kTab: the window it was in (process-lifetime id, 0 after a restart) and
  // its position there.
  int window_id = 0;
  int index = 0;
  // kTab: exactly one tab. kWindow: every tab of the window.
  SavedWindow window;

  // The tab, or the window's active tab.
  const SavedTab& primary() const;
};

enum class StartupMode { kNewTab, kRestore, kPages };

struct StartupSettings {
  StartupMode mode = StartupMode::kNewTab;  // STR-001 default.
  std::vector<std::string> pages;           // For kPages.

  bool operator==(const StartupSettings&) const = default;
};

inline constexpr size_t kMaxClosedItems = 25;
inline constexpr size_t kMaxStartupPages = 20;
inline constexpr size_t kMaxStartupPageLength = 2048;
// Longer tab URLs (huge data: URLs) are not saved.
inline constexpr size_t kMaxSavedUrlLength = 64 * 1024;
inline constexpr size_t kMaxSavedTitleLength = 1024;

std::string_view StartupModeName(StartupMode mode);
std::optional<StartupMode> ParseStartupMode(std::string_view name);

// veyra://ui/... (the sidebar; never a tab page).
bool IsSidebarUrl(std::string_view url);
// veyra://newtab/...
bool IsNewTabPageUrl(std::string_view url);
// May this tab URL be saved and reopened? No for the sidebar, unknown
// veyra:// hosts, javascript: URLs, empty and oversized URLs.
bool IsRestorableUrl(std::string_view url);
// Restorable and worth restoring: not a new tab page or about:blank.
bool IsMeaningfulUrl(std::string_view url);
// At least one meaningful tab.
bool HasMeaningfulTab(const SavedWindow& window);
bool HasMeaningfulTab(const SessionData& session);
// Startup page entered on the settings page: http(s) or an internal tab page
// (veyra://newtab/ ...), at most kMaxStartupPageLength, no spaces/controls.
bool IsValidStartupPage(std::string_view url);

// Caps a title for storage (UTF-8 safe).
std::string TruncateTitle(std::string_view title);

}  // namespace veyra::session
