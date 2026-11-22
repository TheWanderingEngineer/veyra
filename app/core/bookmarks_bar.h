// CEF-free model of the bookmarks bar (TB-004, BMK-002; unit tested in
// tests/unit/bookmarks_bar_test.cc): the items the bookmarks feature hands
// to the windows (FeatureHost::SetBookmarksBar), how many of them fit in the
// bar's width before the overflow chevron takes the rest, the labels shown
// for them, favicon decoding and the small glyphs the native bar draws.
//
// The bar itself is native Views (app/core/bookmarks_bar_view.h): a row of
// label buttons in the window layout between the title strip and the page.
// A second (HTML) browser view would cost a renderer process per window;
// docs/adr/0001-browser-ui-technology.md, "Bookmarks bar".
//
// Covers: TB-004, BMK-002

#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace veyra::bookmarks_bar {

// One entry of the "Bookmarks bar" folder: a bookmark (url set) or a folder
// (url empty, |children| in order, nested up to kMaxDepth levels).
struct Item {
  int64_t id = 0;
  int64_t parent_id = 0;  // The folder it is in (1: the bar itself).
  std::string title;
  std::string url;
  bool folder = false;
  std::vector<Item> children;

  bool operator==(const Item&) const = default;
};

// The per-profile pref that shows the bar (Ctrl/Cmd+Shift+B, settings page).
inline constexpr char kShowBarPref[] = "bookmarks.showBar";

// Geometry in DIP.
inline constexpr int kBarHeight = 30;      // Row of buttons (28) + 1 px rule.
inline constexpr int kItemHeight = 26;
inline constexpr int kItemMaxWidth = 172;  // Longer titles are elided.
inline constexpr int kItemSpacing = 2;
inline constexpr int kIconSize = 16;
// What the feature hands over (deeper or longer folders are cut off; the
// bookmark manager shows everything).
inline constexpr int kMaxDepth = 8;
inline constexpr size_t kMaxChildren = 500;
inline constexpr size_t kMaxNodes = 5000;
// Menu labels are cut to this many characters (UTF-8 aware).
inline constexpr size_t kMaxLabelChars = 64;

// How many leading items fit in |available| DIP when item i is |widths[i]|
// wide with |spacing| between neighbours. If they do not all fit, room for
// the overflow chevron (|chevron| wide, plus spacing) is kept free too.
size_t FitCount(const std::vector<int>& widths, int available, int spacing, int chevron);

// "example.com" for "https://www.example.com/path" (lowercase, no "www.",
// no port); empty for URLs without a host.
std::string HostOf(std::string_view url);

// What a button or menu entry shows: the title with whitespace runs
// collapsed (control characters dropped), else the URL's host, else the URL,
// else "(untitled)"; at most |max_chars| characters, "…" appended when cut.
std::string Label(const Item& item, size_t max_chars = kMaxLabelChars);

// Total number of nodes in |items| (all levels).
size_t CountNodes(const std::vector<Item>& items);

// The PNG bytes of a "data:image/png;base64,..." URL (tab favicons), or
// nullopt if it is anything else or malformed.
std::optional<std::string> PngFromDataUrl(std::string_view data_url);
// Width in pixels from a PNG's IHDR chunk (0 if |png| is no PNG).
int PngWidth(std::string_view png);

// Glyphs drawn by the native bar (it has no icon font): a folder, a globe
// for pages without a known favicon (kPage) and the overflow chevron "»".
enum class Glyph { kFolder, kPage, kChevron };

// Premultiplied 0xAARRGGBB pixels, row-major, |size| x |size| (anti-aliased,
// 4 x 4 samples), tinted with |argb|. |size| is kIconSize * scale.
std::vector<uint32_t> DrawGlyph(Glyph glyph, int size, uint32_t argb);

}  // namespace veyra::bookmarks_bar
