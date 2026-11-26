// Which Chromium popups must be gone before a tab's browser closes (Windows,
// CEF-free; platform::PagePopupsOpen in tab_host_win.cc uses it, unit tested
// in tests/unit/tab_close_guard_win_test.cc).
//
// Why (the 2026-11-26 crash, autofill::PopupBaseView::RemoveWidgetObservers
// on 0xef-filled memory): a tab is a Chrome-style CEF browser in a native
// child window (WS_CHILD) of the Veyra window, hosted by a views::Widget that
// CEF owns. Chromium's autofill-style popups (the <datalist> dropdown, form
// suggestions, password and passkey lists: autofill::PopupViewViews) are
// widgets whose views parent is that tab widget, but Windows cannot make a
// child window the owner of a popup, so their HWND is owned by the top-level
// Veyra window instead and does not go away with the tab. When the tab's
// browser closes, its WebContents goes first: the popup hides
// (PopupBaseView::DoHide stops observing the tab widget but keeps a raw
// pointer to it) and starts a ~150 ms fade-out before its own posted
// HWNDMessageHandler::CloseNow. Meanwhile CEF closes the tab's widget
// (ChromeBrowserHostImpl::DestroyBrowser -> CloseHostWindow), which is freed
// first; the popup's destructor then calls RemoveObserver on it. Chrome never
// hits this: there the parent widget is the top-level browser window, whose
// destruction destroys its owned popups first. So Veyra makes such a popup
// close (hides the tab's window, moves the focus out of it) and waits until
// CountPopupsThatMayOutliveTab() is 0 before it closes a tab's browser or a
// window (VeyraWindow::CloseTabBrowser / CanClose).

#pragma once

#include <windows.h>

namespace veyra::platform::win {

// True for a top-level Chromium widget window (class "Chrome_WidgetWin_*")
// that is always on top: Chromium gives autofill-style popups the security
// surface z-order (WS_EX_TOPMOST on Windows). Veyra itself makes no topmost
// windows. (Chromium's menus are topmost too; waiting for one is harmless.)
bool IsChromiumTopmostPopup(HWND hwnd);

// The number of IsChromiumTopmostPopup() windows of the calling thread that
// are owned by |window|'s top-level window (where Windows puts the popups of
// a page in a tab's child window). |window|: a tab window, any other child of
// the top-level window, or the top-level window itself. 0 for an invalid
// |window|.
int CountPopupsThatMayOutliveTab(HWND window);

}  // namespace veyra::platform::win
