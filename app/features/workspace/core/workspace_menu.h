// The sidebar's "new" menu (WRK-001): right-click on the tab list's empty space (or the New tab row) shows
// "New browser tab", a Workspace section (Kanban board, Canvas, Mind map, Dashboard, Pomodoro) and a Utilities
// section (Vault, Stash). "Customize menu" hides, shows and reorders the items of the two sections; the choice is
// the pref kMenuPref (synced with the other appearance.* prefs): the item IDs in order, comma-separated, a hidden
// one prefixed with "!" ("kanban,!canvas,mindmap,..."). Items keep their section.
//
// CEF-free; unit tested in tests/unit/workspace_test.cc (the sidebar normalizes the same way,
// ui/src/components/workspace/menuModel.ts).

#pragma once

#include <string>
#include <string_view>

namespace veyra::workspace {

inline constexpr char kMenuPref[] = "appearance.workspaceMenu";
inline constexpr std::string_view kMenuItems[] = {"kanban", "canvas",   "mindmap", "dashboard",
                                                  "pomodoro", "vault", "stash"};
// The default: every item shown, in kMenuItems order.
std::string DefaultMenuPref();
// |stored| with unknown and repeated items dropped and missing items added (shown) after the others; at most 512
// bytes are read. Always a complete list.
std::string NormalizeMenuPref(std::string_view stored);

}  // namespace veyra::workspace
