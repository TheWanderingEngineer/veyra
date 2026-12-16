// Plain data types and URL rules shared by the session model, the session
// store and the session feature. CEF-free (unit tested).
// Covers: SES-001, SES-002, SES-003, STR-001, STR-002, PIN-002, GRP-001, MEM-006,
// WIN-004, TAB-014, TAB-005 (muted tabs, schema v8)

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
  bool pinned = false;
  int group_id = 0;     // Process-lifetime group id (0: none).
  std::string favicon;  // data:image/png;base64,... or empty.
  std::string custom_title;  // TAB-014: the tab's name, or empty.
  std::string mirror_id;     // Mirrored tab groups (veyra::TabInfo::mirror_id).
  // TAB-017 ghost tab (veyra::TabInfo::ghost*).
  bool ghost = false;
  int ghost_minutes = 0;
  int64_t ghost_last_used_ms = 0;
  bool muted = false;  // TAB-005 (veyra::TabInfo::muted).
  bool keep_awake = false;  // MEM-009 (veyra::TabInfo::keep_awake).
  // WS-001 (veyra::TabInfo::split*): the tab's split view pair (window-local number, 0: none), the
  // first pane's share in permille and top / bottom.
  int split = 0;
  int split_ratio = 500;
  bool split_vertical = false;
  std::string space;          // WS-002 (veyra::TabInfo::space).
  int64_t last_used_ms = 0;   // TAB-013 (veyra::TabInfo::last_used_ms).
};

// A tab group as the window code reports it (mirror of veyra::TabGroupInfo).
struct GroupState {
  int id = 0;  // Process-lifetime id.
  std::string title;
  std::string color;
  bool collapsed = false;
  std::string mirror_id;  // Mirrored tab groups (veyra::TabGroupInfo).

  bool operator==(const GroupState&) const = default;
};

struct SavedGroup {
  int id = 0;  // Window-local (1..n in a saved window); SavedTab::group.
  std::string title;
  std::string color;
  bool collapsed = false;
  // Mirrored on all devices (schema v6, app/features/sharedgroups): kept in
  // the session snapshot only, never in recently closed (a reopened copy is
  // a normal group).
  std::string mirror_id;

  bool operator==(const SavedGroup&) const = default;
};

struct SavedTab {
  std::string url;
  std::string title;
  bool pinned = false;
  int group = 0;        // SavedGroup::id in the same window, 0: none.
  std::string favicon;  // Placeholder icon for lazy restore (MEM-006).
  // TAB-014 (schema v5): the name the user gave the tab, or empty. Kept
  // across navigation and restarts; |title| stays the page's own title.
  std::string custom_title;
  // Mirrored tab groups (schema v6): the tab's ID in its mirrored group;
  // snapshot only, like SavedGroup::mirror_id.
  std::string mirror_id;
  // TAB-017 (schema v7): a ghost tab, its own duration (minutes, 0: the
  // profile's) and when it was last used (wall ms). Snapshot only: ghost
  // tabs are never listed as recently closed and never synced.
  bool ghost = false;
  int ghost_minutes = 0;
  int64_t ghost_last_used_ms = 0;
  // TAB-005 (schema v8): the user muted the tab; it comes back muted.
  bool muted = false;
  // MEM-009 (schema v11): "Never sleep this tab". Saved in the snapshot only
  // (recently closed tabs are stored without it).
  bool keep_awake = false;
  // WS-001 (schema v13): the split view pair the tab is in: a number shared by the two tabs of the pair
  // (1..n per window, 0: none), the first pane's share in permille and whether it is top / bottom.
  // Snapshot only (a recently closed tab comes back as a normal tab).
  int split = 0;
  int split_ratio = 500;
  bool split_vertical = false;
  // WS-002 (schema v12): the space the tab is in ("" = the profile's first space; rows from before spaces) and,
  // snapshot only, when it was last used (wall ms, 0 = unknown; TAB-013).
  std::string space;
  int64_t last_used_ms = 0;

  // What lists show for the tab (recently closed): its name, else |title|.
  const std::string& display_title() const { return custom_title.empty() ? title : custom_title; }
  bool operator==(const SavedTab&) const = default;
};

// Where a window was (WIN-004, schema v3): normal bounds in screen DIP and
// its show state (0 normal, 1 maximized, 2 full screen). width/height 0:
// unknown (older snapshots); the window then opens like a new one.
// Schema v8 (SES-001, "same everything"): |sidebar_hidden| (the window's
// sidebar hidden with Ctrl/Cmd+Shift+E) and |system_fullscreen| (state 2
// entered by the system, e.g. the macOS green button, with the sidebar
// still shown; false: Veyra's own full screen, F11 / Ctrl+Cmd+F).
struct SavedPlacement {
  int x = 0;
  int y = 0;
  int width = 0;
  int height = 0;
  int state = 0;
  bool sidebar_hidden = false;
  bool system_fullscreen = false;

  bool valid() const;
  bool operator==(const SavedPlacement&) const = default;
};

struct SavedWindow {
  std::vector<SavedTab> tabs;  // In tab order.
  int active_index = 0;        // Index into |tabs|.
  std::vector<SavedGroup> groups;  // Groups used by |tabs|, in tab order.
  SavedPlacement placement;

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
  // SES-001 (0.2.10): Veyra continues where it left off unless the user
  // chose otherwise; a profile that never chose (nothing stored) gets it too.
  StartupMode mode = StartupMode::kRestore;
  std::vector<std::string> pages;           // For kPages.

  bool operator==(const StartupSettings&) const = default;
};

inline constexpr size_t kMaxClosedItems = 25;
inline constexpr size_t kMaxStartupPages = 20;
inline constexpr size_t kMaxStartupPageLength = 2048;
// Longer tab URLs (huge data: URLs) are not saved.
inline constexpr size_t kMaxSavedUrlLength = 64 * 1024;
inline constexpr size_t kMaxSavedTitleLength = 1024;
// Favicons are kept only as small PNG data URLs (16/32 px).
inline constexpr size_t kMaxSavedFaviconLength = 8 * 1024;
inline constexpr size_t kMaxSavedGroupTitleLength = 128;
// Window bounds beyond this are corrupt data (placement is then dropped).
inline constexpr int kMaxPlacementExtent = 100000;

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
// A favicon worth saving: a PNG data URL of at most kMaxSavedFaviconLength.
bool IsSavableFavicon(std::string_view favicon);
// Group colors the sidebar knows (veyra::tabs::kGroupColors or a custom
// "#rrggbb", veyra::tabs::IsValidGroupColor); others are
// stored as given and replaced by the default when restored.
bool IsKnownGroupColor(std::string_view color);
// WS-002: a stored space id as read back ("default" or 32 lowercase hex; anything else: "").
std::string SanitizeSpaceRef(std::string_view id);
// Keeps only groups referenced by |window|'s tabs, renumbers them 1..n in
// tab order and drops references to unknown groups. Pinned tabs never keep
// a group.
void NormalizeGroups(SavedWindow& window);
// Clears every mirror ID: recently closed items reopen as normal groups and
// tabs (the mirrored group itself lives on in the sync account).
void ClearMirrorIds(SavedWindow& window);
// TAB-017: |window| without its ghost tabs (active index remapped, unused
// groups dropped); for recently closed and for sync.
void DropGhostTabs(SavedWindow& window);
void DropGhostTabs(SessionData& session);
// SES-007/SES-012, the restore after a crash loop: |window| with its
// unpinned new tab pages dropped and one new tab page added at the end as
// the active tab, so every saved tab comes back asleep (none loads by
// itself). Empty (no tabs) if nothing but new tab pages was left.
SavedWindow AsleepWindow(const SavedWindow& window);
// A short name of |tab| for a notice: the name the user gave it, else the
// host of a web address ("www." dropped), else its title, else the address
// (at most 60 characters, never a cut UTF-8 sequence).
std::string PageNameForNotice(const SavedTab& tab);
// Keeps a placement only if it is plausible (positive size, coordinates and
// size within kMaxPlacementExtent, known state); else resets it to unknown.
SavedPlacement SanitizePlacement(const SavedPlacement& placement);

}  // namespace veyra::session
