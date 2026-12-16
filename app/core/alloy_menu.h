// The context menu of Alloy-style tabs (every tab on macOS, KNOWN_GAPS #14;
// Windows with --veyra-alloy-tabs). Without CEF.
//
// Chrome-style tabs get Chromium's full context menu (RenderViewContextMenu),
// which page_basics::AdjustContextMenu edits. Alloy-style browsers get CEF's
// own small default menu instead (CefMenuManager): Back, Forward, Print and
// View Page Source on pages, and the same on links, images and videos: no
// "Open Link in New Tab", no "Copy Link Address", no Reload (seen on macOS,
// 2026-11-29, --veyra-mac-input-test=menu). For those tabs Veyra builds the
// menu itself from the context (CefContextMenuParams), with Chrome's words
// and order; text fields keep CEF's edit menu (undo, cut, copy, paste,
// select all, spelling suggestions).
//
// Items Veyra already handles for Chrome-style tabs keep their ids
// (page_basics: search the selection, view source, open link in profile,
// a feature's submenu, block dialogs); the rest are new ids below or CEF's
// own MENU_ID_* commands, which CEF runs itself (back, forward, reload,
// print, copy).
//
// Media (2026-12-01), as Chrome: a video gets Loop, Show Controls and
// Picture in Picture (each only when the element supports it, ticked when
// on), then Open / Save / Copy Video Address when its source can be opened
// (so a blob: video such as YouTube's gets the first three); audio gets
// Loop (and Show Controls if supported), then its address items; an image
// gets Open Image in New Tab, Save Image As..., Copy Image and Copy Image
// Address. The player items and Copy Image run in media_commands.h.
//
// Unit tested in tests/unit/alloy_menu_test.cc.
//
// Covers: CTX-001 (macOS), PRF-005, INC-001, UI-032, KNOWN_GAPS #14

#pragma once

#include <string>
#include <string_view>
#include <vector>

#include "app/core/page_basics.h"

namespace veyra::alloy_menu {

// Veyra's commands of this menu (CEF's user range; page_basics uses
// 26500-26569).
enum Command : int {
  kOpenLinkInNewTab = 26600,
  kOpenLinkInNewWindow = 26601,
  kOpenLinkInPrivateWindow = 26602,
  kSaveLinkAs = 26603,
  kCopyLinkAddress = 26604,
  kOpenMediaInNewTab = 26605,
  kSaveMediaAs = 26606,
  kCopyMediaAddress = 26607,
  kInspect = 26608,
  // The media player's own items (Chrome's Loop, Show Controls, Picture in
  // Picture), run in the page (MediaScript), and Copy Image.
  kMediaLoop = 26609,
  kMediaShowControls = 26610,
  kMediaPictureInPicture = 26611,
  kCopyImage = 26612,
};

// CEF's own commands used here (cef_menu_id_t; CEF runs them).
inline constexpr int kCefBack = 100;
inline constexpr int kCefForward = 101;
inline constexpr int kCefReload = 102;
inline constexpr int kCefCopy = 113;
inline constexpr int kCefPrint = 131;

enum class Media { kNone, kImage, kVideo, kAudio };

// What the video / audio element under the pointer supports and its state
// (CefContextMenuParams::GetMediaStateFlags, CM_MEDIAFLAG_*). Chromium sets
// can_toggle_controls for videos with a video track only (never for audio:
// a hidden audio player could not be brought back).
struct MediaState {
  bool in_error = false;
  bool can_loop = false;
  bool loop = false;
  bool can_toggle_controls = false;
  bool controls = false;
  bool can_picture_in_picture = false;
  bool picture_in_picture = false;
};

struct Input {
  bool editable = false;          // A text field: CEF's edit menu stays.
  std::string selection;          // Selected text (empty: none).
  std::string engine_name;        // For "Search <engine> for ...".
  std::string link_url;           // Empty: not on a link.
  Media media = Media::kNone;
  std::string media_url;          // The image / video / audio source.
  MediaState media_state;         // Videos and audio.
  // An image whose pixels Veyra can fetch for "Copy Image" (it has contents
  // and an http(s), file, data: or blob: source; IsCopyableImageUrl).
  bool image_copyable = false;
  bool can_go_back = false;
  bool can_go_forward = false;
  bool in_frame = false;          // Inside a subframe.
  bool is_private = false;
  std::vector<page_basics::ProfileChoice> profiles;  // PRF-005.
  bool page_had_dialog = false;   // UI-032.
  bool dialogs_blocked = false;
  std::string feature_menu_label;  // SYNC-012 ("Send page / link to device").
  std::vector<std::string> feature_menu_items;
  std::vector<std::string> feature_items;  // RL-001 plain items, before the submenu.
  // Features' selection and page items (TRN-004/006), as page_basics::ContextMenuInput.
  std::vector<std::string> selection_items;
  std::vector<std::string> page_items;
  bool link_split = false;  // WS-001: "Open Link in Split View" (page_basics::kCmdOpenLinkInSplit).
};

struct Item {
  enum class Kind { kCommand, kSeparator, kSubMenu, kCheck };
  Kind kind = Kind::kCommand;
  int id = 0;
  std::string label;  // "&" marks a mnemonic, "&&" is a literal "&".
  bool enabled = true;
  bool checked = false;     // kCheck.
  std::vector<Item> items;  // kSubMenu.
};

// Veyra's menu for |input|. False: keep CEF's own menu (text fields).
// Never a leading, trailing or doubled separator.
bool Build(const Input& input, std::vector<Item>* out);

// A source "Copy Image" can fetch (CefBrowserHost::DownloadImage): http(s),
// file, data:image/... and blob:.
bool IsCopyableImageUrl(const std::string& url);

// What a media command does, from the item's checked state: Loop and Show
// Controls set the attribute to |on|, Picture in Picture enters (|on|) or
// leaves it. Setting, not toggling, so running it twice does no harm.
struct MediaAction {
  int command = 0;  // kMediaLoop, kMediaShowControls, kMediaPictureInPicture.
  bool on = false;
};
MediaAction MediaActionFor(int command, const MediaState& state);

// JavaScript (an expression) that runs |action| on the <video> / <audio>
// element at (css_x, css_y) in CSS pixels of the top document's viewport:
// the topmost media element among all elements at that point (an overlay
// above the video, as on YouTube, does not hide it), through open shadow
// roots and same-origin frames. When none is there: the element playing
// |source_url|, else the largest playing video (a video for Picture in
// Picture). Pass NaN coordinates to skip the point (a script run inside a
// cross-origin subframe). The value is a short report: "loop=true",
// "controls=false", "pip=enter", "pip=exit", "pip-failed:<error>",
// "none" (no element) or "frame" (the point is in a frame the top document
// cannot reach).
std::string MediaScript(const MediaAction& action, double css_x, double css_y, const std::string& source_url);
// The same for an |act| by name: "loop", "controls", "pip" (|on| as above), and for the Quick Wheel (UI-060)
// "speed" (the next playback rate of 1, 1.25, 1.5, 2, 0.75: "speed=<rate>") and "time" (the current position in
// whole seconds: "time=<s>"). |act| must be one of these literals.
std::string MediaScriptFor(std::string_view act, bool on, double css_x, double css_y, const std::string& source_url);

}  // namespace veyra::alloy_menu
