// app/platform/win/tab_close_guard_win.h: which popups keep a closing tab's
// window alive (Windows only). The windows are never shown.

#if defined(_WIN32)

#include "app/platform/win/tab_close_guard_win.h"

#include <windows.h>

#include "tests/gtest/include/gtest/gtest.h"

namespace veyra::platform::win {
namespace {

constexpr wchar_t kChromiumClass[] = L"Chrome_WidgetWin_1";
constexpr wchar_t kOtherClass[] = L"VeyraTabCloseGuardTestOther";

void RegisterTestClass(const wchar_t* name) {
  WNDCLASSEXW wc = {sizeof(wc)};
  wc.lpfnWndProc = DefWindowProcW;
  wc.hInstance = GetModuleHandleW(nullptr);
  wc.lpszClassName = name;
  RegisterClassExW(&wc);  // Already registered by an earlier test: fine.
}

HWND Create(const wchar_t* cls, DWORD style, DWORD ex_style, HWND parent) {
  return CreateWindowExW(ex_style, cls, L"", style, 0, 0, 100, 100, parent, nullptr,
                         GetModuleHandleW(nullptr), nullptr);
}

// The Veyra window layout: top-level window > tab container > tab window
// (WS_CHILD, the Chrome-style browser's widget).
class TabCloseGuardTest : public ::testing::Test {
 protected:
  void SetUp() override {
    RegisterTestClass(kChromiumClass);
    RegisterTestClass(kOtherClass);
    root_ = Create(kOtherClass, WS_OVERLAPPEDWINDOW, 0, nullptr);
    container_ = Create(kOtherClass, WS_CHILD, 0, root_);
    tab_ = Create(kChromiumClass, WS_CHILD, 0, container_);
    ASSERT_TRUE(root_ && container_ && tab_);
  }
  void TearDown() override {
    if (IsWindow(root_)) DestroyWindow(root_);
    if (IsWindow(other_root_)) DestroyWindow(other_root_);
  }
  // An autofill-style popup as Chromium makes it: a topmost, non-activating
  // tool window whose parent is the tab's widget.
  HWND Popup(HWND parent, const wchar_t* cls = kChromiumClass, bool topmost = true) {
    return Create(cls, WS_POPUP,
                  WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | (topmost ? WS_EX_TOPMOST : 0), parent);
  }

  HWND root_ = nullptr;
  HWND container_ = nullptr;
  HWND tab_ = nullptr;
  HWND other_root_ = nullptr;
};

TEST_F(TabCloseGuardTest, PopupOfTheTabIsOwnedByTheTopLevelWindow) {
  // The root cause: Windows cannot make a child window an owner, so the
  // popup's owner is the top-level window...
  HWND popup = Popup(tab_);
  ASSERT_TRUE(popup);
  EXPECT_EQ(GetWindow(popup, GW_OWNER), root_);
  EXPECT_TRUE(IsChromiumTopmostPopup(popup));
  EXPECT_EQ(CountPopupsThatMayOutliveTab(tab_), 1);
  // ...and destroying the tab's window leaves the popup alive.
  DestroyWindow(tab_);
  EXPECT_TRUE(IsWindow(popup));
  EXPECT_EQ(CountPopupsThatMayOutliveTab(tab_), 0);  // Invalid tab window.
}

TEST_F(TabCloseGuardTest, CountDropsToZeroWhenThePopupIsGone) {
  HWND a = Popup(tab_);
  HWND b = Popup(tab_);
  ASSERT_TRUE(a && b);
  EXPECT_EQ(CountPopupsThatMayOutliveTab(tab_), 2);
  ShowWindow(a, SW_HIDE);  // Hidden but not destroyed yet (CloseNow pending).
  EXPECT_EQ(CountPopupsThatMayOutliveTab(tab_), 2);
  DestroyWindow(a);
  EXPECT_EQ(CountPopupsThatMayOutliveTab(tab_), 1);
  DestroyWindow(b);
  EXPECT_EQ(CountPopupsThatMayOutliveTab(tab_), 0);
}

TEST_F(TabCloseGuardTest, OtherWindowsDoNotCount) {
  // Not topmost (e.g. the command palette, an extension popup): no wait.
  ASSERT_TRUE(Popup(tab_, kChromiumClass, /*topmost=*/false));
  // Topmost but not a Chromium widget.
  ASSERT_TRUE(Popup(tab_, kOtherClass, /*topmost=*/true));
  // A Chromium child window inside the tab.
  ASSERT_TRUE(Create(kChromiumClass, WS_CHILD, WS_EX_TOPMOST, tab_));
  // A popup of another Veyra window.
  other_root_ = Create(kOtherClass, WS_OVERLAPPEDWINDOW, 0, nullptr);
  ASSERT_TRUE(Popup(other_root_));
  EXPECT_EQ(CountPopupsThatMayOutliveTab(tab_), 0);
  EXPECT_FALSE(IsChromiumTopmostPopup(nullptr));
}

TEST_F(TabCloseGuardTest, AnyWindowOfTheTopLevelWindowCounts) {
  ASSERT_TRUE(Popup(tab_));
  EXPECT_EQ(CountPopupsThatMayOutliveTab(nullptr), 0);
  EXPECT_EQ(CountPopupsThatMayOutliveTab(root_), 1);       // Window close.
  EXPECT_EQ(CountPopupsThatMayOutliveTab(container_), 1);  // Any child of the window.
  // A popup of the popup (a sub-popup) is owned by the popup, not counted:
  // Windows destroys it with its owner.
  HWND popup = Popup(tab_);
  ASSERT_TRUE(Popup(popup));
  EXPECT_EQ(CountPopupsThatMayOutliveTab(tab_), 2);
}

}  // namespace
}  // namespace veyra::platform::win

#endif  // defined(_WIN32)
