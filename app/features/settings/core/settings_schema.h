// What veyra://settings may edit, and how each value is validated (UI-020).
// Pure C++ (no CEF): unit tested in tests/unit/settings_schema_test.cc.
//
// The prefs store (app/services/prefs/prefs.h) holds every registered key;
// this allow-list decides which of them the settings bridge may change and
// which values are acceptable. A registered key that is not listed here is
// shown read-only; a listed key nobody registered is unknown.
//
// Covers: THM-001 (appearance.theme), THM-013 (appearance.finish), GRP-001
// (appearance.groupTitleSize / .groupTitleWeight), UI-020, TB-004 (bookmarks.showBar),
// TAB-015 (tabs.linkClick). Search engines and their prefs
// (search.*) belong to the search feature (app/features/search/core/
// search_engines.h): custom engines make the engine list dynamic, so it is
// edited through search.* commands, not settings.set.

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "app/services/prefs/prefs.h"

namespace veyra::settings {

// ----------------------------------------------------------------- keys

inline constexpr char kThemeKey[] = "appearance.theme";
// THM-013: the finish of every surface Veyra draws, combined with the theme.
inline constexpr char kFinishKey[] = "appearance.finish";
// GRP-001: the size and weight of tab group names in the sidebar (the
// sidebar reads them with settings.getTheme; ui/src/lib/theme.ts).
inline constexpr char kGroupTitleSizeKey[] = "appearance.groupTitleSize";
inline constexpr char kGroupTitleWeightKey[] = "appearance.groupTitleWeight";
inline constexpr char kDefaultGroupTitleSize[] = "default";
inline constexpr char kDefaultGroupTitleWeight[] = "semibold";
// The choices, smallest / lightest first.
inline constexpr std::string_view kGroupTitleSizes[] = {"small", "default", "large", "larger"};
inline constexpr std::string_view kGroupTitleWeights[] = {"regular", "semibold", "bold"};
// VT-001: the sidebar's "New tab" row stays in view while the tab list
// scrolls (sticky); false: it scrolls away with the list.
inline constexpr char kStickyNewTabKey[] = "appearance.stickyNewTab";
// TAB-015: what a plain click on a link does (app/core/link_open_rules.h):
// open it in a new tab next to the current one and switch there (default),
// keep it in the same tab, or a new tab only for links to other sites.
inline constexpr char kLinkClickKey[] = "tabs.linkClick";
inline constexpr char kDefaultLinkClick[] = "new-tab";
inline constexpr std::string_view kLinkClickModes[] = {"new-tab", "same-tab", "other-sites"};
// WS-001: how a link opens in the link preview (app/core/link_preview.h):
// Shift+click (default), Alt+click, a long press, or never (Shift+click then
// opens a new window, as in Chrome).
inline constexpr char kLinkPreviewKey[] = "tabs.linkPreview";
inline constexpr char kDefaultLinkPreview[] = "shift";
inline constexpr std::string_view kLinkPreviewModes[] = {"shift", "alt", "longpress", "off"};
// Tabs pack (app/core/veyra_window_tabsplus.cc): hover cards over the tab
// list (TAB-008), their page thumbnails, and the notice when a page opens
// that is already open in another tab (TAB-012). All on by default.
inline constexpr char kHoverCardsKey[] = "tabs.hoverCards";
inline constexpr char kHoverThumbnailsKey[] = "tabs.hoverThumbnails";
inline constexpr char kDuplicateNoticeKey[] = "tabs.duplicateNotice";
// Tabs pack 2: how long a ghost tab may stay unused before it closes itself
// (TAB-017, app/core/tabs/ghost_tabs.h kGhostDurations) and shorter tab titles
// in the tab list (TAB-018, on by default).
inline constexpr char kGhostDurationKey[] = "tabs.ghostDuration";
inline constexpr char kDefaultGhostDuration[] = "1d";
inline constexpr std::string_view kGhostDurationIds[] = {"30m", "1h", "6h", "12h", "1d", "3d", "1w", "1mo"};
inline constexpr char kShortTitlesKey[] = "tabs.shortTitles";
// TAB-019: which tab shows when the active tab closes: the one used before
// it ("recent", the default) or the one next to it ("next").
inline constexpr char kAfterCloseKey[] = "tabs.afterClose";
inline constexpr char kDefaultAfterClose[] = "recent";
inline constexpr std::string_view kAfterCloseModes[] = {"recent", "next"};
// VT-006: the tab panel hides until the pointer reaches the window's left
// edge, then slides in over the page (app/core/veyra_window_autohide.cc).
// Off by default. How soon it comes ("instant" 0 ms, "quick" 120 ms,
// "normal" 300 ms, "relaxed" 600 ms at the edge), how wide the edge is
// (pixels, 1..16) and how long it stays after the pointer left (ms).
inline constexpr char kAutoHideSidebarKey[] = "appearance.autoHideSidebar";
inline constexpr char kAutoHideRevealKey[] = "appearance.autoHideReveal";
inline constexpr char kDefaultAutoHideReveal[] = "quick";
inline constexpr std::string_view kAutoHideReveals[] = {"instant", "quick", "normal", "relaxed"};
inline constexpr char kAutoHideEdgeKey[] = "appearance.autoHideEdge";
inline constexpr int kDefaultAutoHideEdge = 4;
inline constexpr int kMinAutoHideEdge = 1;
inline constexpr int kMaxAutoHideEdge = 16;
inline constexpr char kAutoHideLingerKey[] = "appearance.autoHideLinger";
inline constexpr char kDefaultAutoHideLinger[] = "300";
inline constexpr std::string_view kAutoHideLingers[] = {"150", "300", "600", "1000"};
// UI-008: density of the sidebar, menus and Veyra's pages. Compact (the default) or Comfortable (taller rows and
// buttons). Served with the look as data-fx-pdn="1" (public/palette.css), so pages paint in it from the first frame.
inline constexpr char kDensityKey[] = "appearance.density";
inline constexpr char kDefaultDensity[] = "compact";
inline constexpr std::string_view kDensities[] = {"compact", "comfortable"};
// Registered by the downloads feature; editable here once it exists.
inline constexpr char kDownloadsDirectoryKey[] = "downloads.directory";
inline constexpr char kDownloadsAskWhereKey[] = "downloads.askWhere";
// DL-010: hold risky downloads before saving (default on).
inline constexpr char kDownloadsWarnRiskyKey[] = "downloads.warnRisky";
// Registered by the bookmarks feature (TB-004, app/core/bookmarks_bar.h
// kShowBarPref): the bookmarks bar above the page.
inline constexpr char kBookmarksBarKey[] = "bookmarks.showBar";
// SEC-020: "Always use secure connections" (HTTPS-Only), registered by app/features/httpsonly (default off).
inline constexpr char kHttpsOnlyKey[] = "security.httpsOnly";

// ---------------------------------------------------------------- theme

enum class Theme { kSystem, kLight, kDark };

inline constexpr char kDefaultTheme[] = "system";

// "system" | "light" | "dark"; anything else is kSystem.
Theme ParseTheme(std::string_view name);
std::string_view ThemeName(Theme theme);

// ---------------------------------------------------------------- finish

// How every surface Veyra draws looks, combined with the theme
// (ui/public/finish.css): Matte (flat, calm, a fine grain; the default),
// Glossy (lit glass, specular sheen, deep soft shadows), Frosted (milky
// acrylic glass over soft color), Satin (soft luster, pearl undertone),
// Paper (warm fibrous stock, lifted sheets), Aurora (luminous color bands
// under clear glass).
enum class Finish { kMatte, kGlossy, kFrosted, kSatin, kPaper, kAurora };

inline constexpr char kDefaultFinish[] = "matte";

// Every finish, in the order of the settings page.
inline constexpr Finish kFinishes[] = {Finish::kMatte, Finish::kGlossy, Finish::kFrosted,
                                       Finish::kSatin, Finish::kPaper,  Finish::kAurora};

// "matte" | "glossy" | "frosted" | "satin" | "paper" | "aurora"; anything
// else is kMatte.
Finish ParseFinish(std::string_view name);
std::string_view FinishName(Finish finish);

// One adjustable parameter of a finish: an integer 0..100 stored in the
// pref "appearance.<finish>.<name>" (FinishParamKey), e.g.
// appearance.glossy.sheen. Pages get the active finish's values as
// <html data-fx-<name>="<value>">; ui/public/finish.css uses the same
// defaults as its attr() fallbacks (ui/tests/theme.test.mjs compares them).
struct FinishParam {
  std::string_view name;
  int64_t default_value = 50;
};

inline constexpr int64_t kFinishParamMin = 0;
inline constexpr int64_t kFinishParamMax = 100;

// The parameters of |finish|, in display order.
const std::vector<FinishParam>& FinishParams(Finish finish);
std::string FinishParamKey(Finish finish, std::string_view param);
// True for "appearance.<finish>.<param>" of a known finish and parameter.
bool IsFinishParamKey(std::string_view key);

// ----------------------------------------------------------- validation

// kPalette: appearance.palette (THM-014), checked by ParsePalette (palette_spec.h).
enum class Kind { kBool, kInt, kEnum, kPath, kPalette };

struct KeySpec {
  std::string_view key;
  Kind kind = Kind::kBool;
  std::vector<std::string_view> choices;  // kEnum
  int64_t min = 0;                        // kInt
  int64_t max = 0;                        // kInt
  size_t max_length = 0;                  // kPath (bytes)
};

// Every key the settings bridge may change, sorted by key.
const std::vector<KeySpec>& EditableKeys();
const KeySpec* FindKeySpec(std::string_view key);

struct Validation {
  bool ok = false;
  std::string error;  // Short message for the 400 reply when !ok.
  prefs::Value value;  // The value to store when ok (possibly normalized).
};

// Checks |value| for |key| against the allow-list. Does not look at the
// prefs store (the caller checks that the key is registered).
Validation ValidateSetting(std::string_view key, const prefs::Value& value);

// "" (the OS default) or an absolute path (Windows "C:\..." / "\\server\..."
// or POSIX "/..."): no control characters, no "..", at most |max_length|
// bytes of valid UTF-8. Trailing separators are removed (except a root).
std::optional<std::string> NormalizeDirectory(std::string_view path,
                                              size_t max_length);

// "bool" | "int" | "string": the JSON type name of a stored value.
std::string_view TypeName(const prefs::Value& value);

}  // namespace veyra::settings
