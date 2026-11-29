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
// Unit tested in tests/unit/alloy_menu_test.cc.
//
// Covers: CTX-001 (macOS), PRF-005, INC-001, UI-032, KNOWN_GAPS #14

#pragma once

#include <string>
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
};

// CEF's own commands used here (cef_menu_id_t; CEF runs them).
inline constexpr int kCefBack = 100;
inline constexpr int kCefForward = 101;
inline constexpr int kCefReload = 102;
inline constexpr int kCefCopy = 113;
inline constexpr int kCefPrint = 131;

enum class Media { kNone, kImage, kVideo, kAudio };

struct Input {
  bool editable = false;          // A text field: CEF's edit menu stays.
  std::string selection;          // Selected text (empty: none).
  std::string engine_name;        // For "Search <engine> for ...".
  std::string link_url;           // Empty: not on a link.
  Media media = Media::kNone;
  std::string media_url;          // The image / video / audio source.
  bool can_go_back = false;
  bool can_go_forward = false;
  bool in_frame = false;          // Inside a subframe.
  bool is_private = false;
  std::vector<page_basics::ProfileChoice> profiles;  // PRF-005.
  bool page_had_dialog = false;   // UI-032.
  bool dialogs_blocked = false;
  std::string feature_menu_label;  // SYNC-012 ("Send page / link to device").
  std::vector<std::string> feature_menu_items;
};

struct Item {
  enum class Kind { kCommand, kSeparator, kSubMenu };
  Kind kind = Kind::kCommand;
  int id = 0;
  std::string label;  // "&" marks a mnemonic, "&&" is a literal "&".
  bool enabled = true;
  std::vector<Item> items;  // kSubMenu.
};

// Veyra's menu for |input|. False: keep CEF's own menu (text fields).
// Never a leading, trailing or doubled separator.
bool Build(const Input& input, std::vector<Item>* out);

}  // namespace veyra::alloy_menu
