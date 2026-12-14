#include "app/platform/tab_host.h"

#include <windows.h>

#include <objbase.h>
#include <propidl.h>
#include <propsys.h>
#include <shellapi.h>
#include <shobjidl.h>

#include <cstring>
#include <vector>

#include "app/platform/win/tab_close_guard_win.h"
#include "include/views/cef_display.h"

namespace veyra::platform {
namespace {

constexpr wchar_t kContainerClass[] = L"VeyraTabContainer";

LRESULT CALLBACK ContainerProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
  if (msg == WM_ERASEBKGND) return 1;  // Tabs cover the whole area.
  return DefWindowProcW(hwnd, msg, wp, lp);
}

bool RegisterContainerClass() {
  static const bool registered = [] {
    WNDCLASSEXW wc = {sizeof(wc)};
    wc.lpfnWndProc = ContainerProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    // The dark theme's --bg (#111016, ui/src/styles/tokens.css): visible only
    // before the first tab paints.
    wc.hbrBackground = CreateSolidBrush(RGB(0x11, 0x10, 0x16));
    wc.lpszClassName = kContainerClass;
    return RegisterClassExW(&wc) != 0;
  }();
  return registered;
}

class TabContainerWin : public TabContainer {
 public:
  TabContainerWin(HWND top_level, HWND hwnd) : top_level_(top_level), hwnd_(hwnd) {}
  ~TabContainerWin() override {
    if (IsWindow(hwnd_)) DestroyWindow(hwnd_);
  }

  CefWindowHandle handle() const override { return hwnd_; }

  void SetBounds(const CefRect& client_px) override {
    SetWindowPos(hwnd_, nullptr, client_px.x, client_px.y, client_px.width,
                 client_px.height, SWP_NOZORDER | SWP_NOACTIVATE);
  }

  CefSize size() const override {
    RECT rc = {};
    GetClientRect(hwnd_, &rc);
    return CefSize(rc.right - rc.left, rc.bottom - rc.top);
  }

  bool Contains(CefWindowHandle browser_window) const override {
    // CEF may insert its own intermediate window, so check any ancestor.
    return browser_window && IsChild(hwnd_, browser_window);
  }

 private:
  HWND top_level_;
  HWND hwnd_;
};

}  // namespace

// static
std::unique_ptr<TabContainer> TabContainer::Create(CefWindowHandle top_level) {
  if (!top_level || !RegisterContainerClass()) return nullptr;
  HWND hwnd = CreateWindowExW(
      0, kContainerClass, L"", WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN | WS_CLIPSIBLINGS,
      0, 0, 0, 0, top_level, nullptr, GetModuleHandleW(nullptr), nullptr);
  if (!hwnd) return nullptr;
  return std::make_unique<TabContainerWin>(top_level, hwnd);
}

bool TabWindowsCanBeChromeStyle() { return true; }

// CEF makes SetAsChild browsers Chrome style itself here (tab_host.h).
bool TabsAreOwnWindows() { return false; }
void AdoptTabWindow(CefWindowHandle, CefRefPtr<CefWindow>) {}
void ForgetTabWindow(CefRefPtr<CefWindow>) {}
CefRect TabContainerScreenRect(CefWindowHandle) { return CefRect(); }
bool TabWindowHasKeys(CefWindowHandle) { return false; }
void FocusTabWindow(CefWindowHandle) {}
int OwnTabWindowCount(CefWindowHandle) { return 0; }

// Chrome-style tabs have Chromium's own find bar; --veyra-alloy-tabs test
// runs have none (VeyraWindow::FindInActiveTab returns false, as before).
// static
std::unique_ptr<PageOverlay> PageOverlay::Create(const TabContainer&) { return nullptr; }

void ConfigureTabWindow(CefWindowInfo& info,
                        const TabContainer& container,
                        bool visible) {
  const CefSize size = container.size();
  info.SetAsChild(container.handle(), CefRect(0, 0, size.width, size.height));
  if (visible) return;
  // A background tab. SetAsChild adds WS_VISIBLE; Alloy-style tabs are then
  // created hidden. Chrome-style tabs ignore it: CEF shows the new window
  // right after OnAfterCreated (which hid it) and activates and focuses it
  // (chrome_child_window.cc), which raises it over the active tab: the new
  // page flashed up and kept the keyboard focus. With WS_EX_NOACTIVATE CEF
  // shows it without activating or focusing it, so it stays below the active
  // tab (new tab windows start at the bottom) until VeyraWindow hides it
  // again; SetTabWindowVisible clears the style when the tab is activated.
  info.style &= ~WS_VISIBLE;
  info.ex_style |= WS_EX_NOACTIVATE;
}

void SetTabWindowVisible(CefWindowHandle browser_window,
                         bool visible,
                         const CefSize& size,
                         int x_offset) {
  if (!browser_window || !IsWindow(browser_window)) return;
  if (visible) {
    // Created as a background tab (ConfigureTabWindow): clicks must activate
    // and focus it like any other tab. CEF clears it for Chrome-style tabs.
    const LONG_PTR ex_style = GetWindowLongPtrW(browser_window, GWL_EXSTYLE);
    if (ex_style & WS_EX_NOACTIVATE) {
      SetWindowLongPtrW(browser_window, GWL_EXSTYLE, ex_style & ~WS_EX_NOACTIVATE);
    }
    SetWindowPos(browser_window, HWND_TOP, x_offset, 0, size.width, size.height,
                 SWP_NOACTIVATE | SWP_SHOWWINDOW);
  } else if (IsWindowVisible(browser_window)) {
    ShowWindow(browser_window, SW_HIDE);
  }
}

bool IsTabWindowVisible(CefWindowHandle browser_window) {
  return browser_window && IsWindowVisible(browser_window);
}

bool IsTabWindowOnTop(CefWindowHandle browser_window) {
  if (!IsTabWindowVisible(browser_window)) return false;
  for (HWND above = GetWindow(browser_window, GW_HWNDPREV); above;
       above = GetWindow(above, GW_HWNDPREV)) {
    if (IsWindowVisible(above)) return false;
  }
  return true;
}

CefSize TabWindowSize(CefWindowHandle browser_window) {
  RECT rc = {};
  if (browser_window) GetClientRect(browser_window, &rc);
  return CefSize(rc.right - rc.left, rc.bottom - rc.top);
}

int TabWindowX(CefWindowHandle browser_window) {
  if (!browser_window || !IsWindow(browser_window)) return 0;
  RECT rc = {};
  GetWindowRect(browser_window, &rc);
  POINT p = {rc.left, rc.top};
  ScreenToClient(GetParent(browser_window), &p);
  return p.x;
}

bool CanReparentTabWindows() { return true; }

bool ReparentTabWindow(CefWindowHandle browser_window,
                       const TabContainer& container) {
  if (!browser_window || !IsWindow(browser_window) || !container.handle()) {
    return false;
  }
  // Hidden while it moves; the new window shows and sizes it when it is
  // activated there. The child keeps WS_CHILD, so only the parent changes.
  ShowWindow(browser_window, SW_HIDE);
  if (!SetParent(browser_window, container.handle())) return false;
  return GetParent(browser_window) == container.handle();
}

void DestroyTabWindow(CefWindowHandle browser_window) {
  if (browser_window && IsWindow(browser_window)) DestroyWindow(browser_window);
}

bool PagePopupsOpen(CefWindowHandle window) {
  return win::CountPopupsThatMayOutliveTab(window) > 0;
}

void HideTabWindowForClose(CefWindowHandle browser_window) {
  if (!browser_window || !IsWindow(browser_window)) return;
  // The container is Veyra's own plain window; the window code focuses the
  // next tab or the sidebar as usual.
  if (KeyboardFocusIsWithin(browser_window)) SetFocus(GetParent(browser_window));
  if (IsWindowVisible(browser_window)) ShowWindow(browser_window, SW_HIDE);
}

void SetWindowAppUserModelId(CefWindowHandle window, const std::string& id) {
  if (!window || id.empty() || id.size() > 127) return;
  const int len = MultiByteToWideChar(CP_UTF8, 0, id.data(), static_cast<int>(id.size()), nullptr, 0);
  if (len <= 0) return;
  IPropertyStore* store = nullptr;
  if (FAILED(SHGetPropertyStoreForWindow(window, IID_PPV_ARGS(&store))) || !store) return;
  // PKEY_AppUserModel_ID (propkey.h), spelled out to avoid propsys.lib.
  static const PROPERTYKEY kAppUserModelId = {
      {0x9F4C2855, 0x9F79, 0x4B39, {0xA8, 0xD0, 0xE1, 0xD4, 0x2D, 0xE1, 0xD5, 0xF3}}, 5};
  PROPVARIANT value;
  PropVariantInit(&value);
  value.vt = VT_LPWSTR;
  value.pwszVal = static_cast<wchar_t*>(CoTaskMemAlloc((len + 1) * sizeof(wchar_t)));
  if (value.pwszVal) {
    MultiByteToWideChar(CP_UTF8, 0, id.data(), static_cast<int>(id.size()), value.pwszVal, len);
    value.pwszVal[len] = 0;
    store->SetValue(kAppUserModelId, value);
    store->Commit();
  }
  PropVariantClear(&value);
  store->Release();
}

void FocusNativeWindow(CefWindowHandle window) {
  if (window && IsWindow(window) && GetFocus() != window) SetFocus(window);
}

bool KeyboardFocusIsWithin(CefWindowHandle window) {
  if (!window || !IsWindow(window)) return false;
  GUITHREADINFO info = {sizeof(info)};
  if (!GetGUIThreadInfo(GetWindowThreadProcessId(window, nullptr), &info)) return false;
  return info.hwndFocus && (info.hwndFocus == window || IsChild(window, info.hwndFocus));
}

bool PostTestInputToTabWindow(CefWindowHandle browser_window) {
  if (!browser_window || !IsWindow(browser_window)) return false;
  // Chromium's Views/Aura windows of the page (the tab window itself and its
  // Chrome_WidgetWin_* descendants) turn these into page input.
  std::vector<HWND> targets{browser_window};
  EnumChildWindows(
      browser_window,
      [](HWND hwnd, LPARAM out) -> BOOL {
        wchar_t name[64] = {};
        GetClassNameW(hwnd, name, 64);
        if (wcsncmp(name, L"Chrome_WidgetWin", 16) == 0) {
          reinterpret_cast<std::vector<HWND>*>(out)->push_back(hwnd);
        }
        return TRUE;
      },
      reinterpret_cast<LPARAM>(&targets));
  // Messages to this process's own windows only (never system-wide input).
  const LPARAM at = MAKELPARAM(40, 40);
  for (HWND target : targets) {
    PostMessageW(target, WM_MOUSEMOVE, 0, at);
    PostMessageW(target, WM_LBUTTONDOWN, MK_LBUTTON, at);
    PostMessageW(target, WM_LBUTTONUP, 0, at);
    PostMessageW(target, WM_KEYDOWN, 'X', 0x002D0001);
    PostMessageW(target, WM_CHAR, 'x', 0x002D0001);
    PostMessageW(target, WM_KEYUP, 'X', 0xC02D0001);
  }
  return true;
}

}  // namespace veyra::platform
