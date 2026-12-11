// Windows custom title area (WIN-002, WIN-003, OSW-001, OSW-002): see
// app/platform/window_frame.h and docs/adr/0012-custom-window-frame.md.
//
// The Views window keeps WS_OVERLAPPEDWINDOW, so DWM still gives it the
// Windows 11 rounded corners, shadow, border, Aero Snap, Snap Layouts and the
// min/max animations. This subclass only:
//  - removes the caption from the non-client area (WM_NCCALCSIZE): the
//    client area starts at the window's top edge (a maximized window hangs
//    over the monitor edge by the frame size, so it keeps that inset);
//  - answers WM_NCHITTEST for the client area: the top resize band, then
//    whatever the window code says (caption buttons, drag areas, client);
//  - handles the non-client mouse messages over the caption buttons itself
//    (DefWindowProc would paint classic buttons): hover, press, click;
//  - shows the system menu on a right click in a drag area;
//  - while a sidebar menu is open, watches the UI thread's mouse presses
//    (a WH_GETMESSAGE hook, read-only) so a press in the page, on the frame
//    or in another window closes it: the page's native child windows never
//    tell the sidebar's document anything.
// Everything else goes to Chromium's own window procedure unchanged.

#include "app/platform/window_frame.h"

#include <windows.h>

#include <dwmapi.h>
#include <shellapi.h>
#include <windowsx.h>

#include <algorithm>
#include <cwchar>
#include <vector>

#pragma comment(lib, "dwmapi.lib")
#pragma comment(lib, "advapi32.lib")

namespace veyra::platform {
namespace {

using window::FrameHit;

constexpr wchar_t kFrameProp[] = L"VeyraWindowFrame";
// Chromium's window procedure, kept on the window in case somebody
// subclassed on top of this one and it cannot be unhooked.
constexpr wchar_t kOriginalProcProp[] = L"VeyraWindowFrameOriginal";
// Hover fallback: WM_NCMOUSELEAVE is not guaranteed (Chromium tracks the
// mouse on the same window), so a short timer re-checks while a caption
// button is hovered. The id is unlikely to collide with Chromium's timers.
constexpr UINT_PTR kHoverTimerId = 0x56455952;  // 'VEYR'
constexpr UINT kHoverTimerMs = 60;
// DWMWA_USE_IMMERSIVE_DARK_MODE (Windows 10 20H1+, SDK 19041).
constexpr DWORD kDwmUseImmersiveDarkMode = 20;

int ToHitCode(FrameHit hit) {
  switch (hit) {
    case FrameHit::kNowhere:
      return HTNOWHERE;
    case FrameHit::kClient:
      return HTCLIENT;
    case FrameHit::kCaption:
      return HTCAPTION;
    case FrameHit::kMinimize:
      return HTMINBUTTON;
    case FrameHit::kMaximize:
      return HTMAXBUTTON;
    case FrameHit::kClose:
      return HTCLOSE;
    case FrameHit::kTop:
      return HTTOP;
    case FrameHit::kTopLeft:
      return HTTOPLEFT;
    case FrameHit::kTopRight:
      return HTTOPRIGHT;
  }
  return HTCLIENT;
}

FrameHit ButtonFromCode(WPARAM code) {
  switch (code) {
    case HTMINBUTTON:
      return FrameHit::kMinimize;
    case HTMAXBUTTON:
      return FrameHit::kMaximize;
    case HTCLOSE:
      return FrameHit::kClose;
    default:
      return FrameHit::kClient;
  }
}

class WindowFrameWin : public WindowFrame {
 public:
  WindowFrameWin(HWND hwnd, WindowFrameDelegate* delegate)
      : hwnd_(hwnd), delegate_(delegate) {
    SetPropW(hwnd_, kFrameProp, this);
    original_ = reinterpret_cast<WNDPROC>(SetWindowLongPtrW(
        hwnd_, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&WindowFrameWin::Proc)));
    SetPropW(hwnd_, kOriginalProcProp, reinterpret_cast<HANDLE>(original_));
    // Recompute the non-client area with the caption removed.
    SetWindowPos(hwnd_, nullptr, 0, 0, 0, 0,
                 SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER |
                     SWP_NOACTIVATE | SWP_NOOWNERZORDER);
  }

  ~WindowFrameWin() override { Uninstall(/*restore_frame=*/true); }

  void SetDarkMode(bool dark) override {
    if (!hwnd_) return;
    const BOOL value = dark ? TRUE : FALSE;
    DwmSetWindowAttribute(hwnd_, kDwmUseImmersiveDarkMode, &value, sizeof(value));
  }

#if VEYRA_TEST_HOOKS
  int HitTestForTest(const CefPoint& screen_px) override {
    if (!hwnd_) return HTNOWHERE;
    // Route like the OS: the deepest visible, enabled child under the point
    // gets WM_NCHITTEST first; HTTRANSPARENT passes it to the parent.
    HWND target = hwnd_;
    for (;;) {
      POINT client = {screen_px.x, screen_px.y};
      ScreenToClient(target, &client);
      HWND child = ChildWindowFromPointEx(
          target, client, CWP_SKIPINVISIBLE | CWP_SKIPDISABLED | CWP_SKIPTRANSPARENT);
      if (!child || child == target) break;
      target = child;
    }
    const LPARAM lp = MAKELPARAM(static_cast<SHORT>(screen_px.x),
                                 static_cast<SHORT>(screen_px.y));
    for (;;) {
      DWORD_PTR result = HTNOWHERE;
      if (!SendMessageTimeoutW(target, WM_NCHITTEST, 0, lp, SMTO_ABORTIFHUNG, 1000,
                               &result)) {
        return HTERROR;
      }
      if (static_cast<LONG_PTR>(result) != HTTRANSPARENT || target == hwnd_) {
        return static_cast<int>(static_cast<LONG_PTR>(result));
      }
      target = GetParent(target);
      if (!target) return HTTRANSPARENT;
    }
  }
#endif  // VEYRA_TEST_HOOKS

  CefRect WindowRectPx() override {
    RECT r = {};
    if (hwnd_) GetWindowRect(hwnd_, &r);
    return CefRect(r.left, r.top, r.right - r.left, r.bottom - r.top);
  }

  CefPoint ClientOriginPx() override {
    POINT p = {0, 0};
    if (hwnd_) ClientToScreen(hwnd_, &p);
    return CefPoint(p.x, p.y);
  }

  int TopResizeBandPx() override { return ResizeBand(); }

#if VEYRA_TEST_HOOKS
  // Sends a synthetic non-client click at |screen_px| to this window only
  // (tests). Not a drag: a single press on the caption would start the
  // system move loop, so only caption buttons get press/release; a double
  // click sends the second press (WM_NCLBUTTONDBLCLK) like Windows does.
  void ClickForTest(const CefPoint& screen_px, bool double_click) override {
    const LPARAM lp = MAKELPARAM(static_cast<SHORT>(screen_px.x),
                                 static_cast<SHORT>(screen_px.y));
    const WPARAM code = static_cast<WPARAM>(SendMessageW(hwnd_, WM_NCHITTEST, 0, lp));
    SendMessageW(hwnd_, WM_NCMOUSEMOVE, code, lp);
    if (double_click) {
      SendMessageW(hwnd_, WM_NCLBUTTONDBLCLK, code, lp);
      if (IsWindow(hwnd_)) SendMessageW(hwnd_, WM_NCLBUTTONUP, code, lp);
      return;
    }
    if (ButtonFromCode(code) == FrameHit::kClient) return;
    SendMessageW(hwnd_, WM_NCLBUTTONDOWN, code, lp);
    if (IsWindow(hwnd_)) SendMessageW(hwnd_, WM_NCLBUTTONUP, code, lp);
  }

  void ClientMouseUpForTest(const CefPoint& client_px, int button) override {
    const LPARAM lp = MAKELPARAM(static_cast<SHORT>(client_px.x), static_cast<SHORT>(client_px.y));
    SendMessageW(hwnd_, button == 1 ? WM_MBUTTONUP : WM_RBUTTONUP, 0, lp);
  }
#endif  // VEYRA_TEST_HOOKS

  void WatchOutsidePresses(bool on) override {
    auto& list = Watchers();
    const auto it = std::find(list.begin(), list.end(), this);
    if (on && it == list.end() && hwnd_) {
      list.push_back(this);
    } else if (!on && it != list.end()) {
      list.erase(it);
    }
    // One hook for the UI thread (every Veyra window and every tab's
    // Chromium window live on it), only while somebody listens: it sees each
    // message the thread removes from its queue, input and posted alike.
    if (!list.empty() && !g_press_hook) {
      g_press_hook = SetWindowsHookExW(WH_GETMESSAGE, &WindowFrameWin::PressHook, nullptr,
                                       GetCurrentThreadId());
    } else if (list.empty() && g_press_hook) {
      UnhookWindowsHookEx(g_press_hook);
      g_press_hook = nullptr;
    }
  }

#if VEYRA_TEST_HOOKS
  void PostPressForTest(CefWindowHandle target, const CefPoint& screen_px) override {
    if (!target || !IsWindow(target)) return;
    // The deepest Chromium widget window under the point (the one that turns
    // mouse messages into page input; the accessibility-only legacy window
    // below it does not).
    for (HWND at = target;;) {
      POINT c = {screen_px.x, screen_px.y};
      ScreenToClient(at, &c);
      HWND child = ChildWindowFromPointEx(at, c, CWP_SKIPINVISIBLE | CWP_SKIPDISABLED | CWP_SKIPTRANSPARENT);
      if (!child || child == at) break;
      at = child;
      wchar_t name[64] = {};
      GetClassNameW(at, name, 64);
      if (wcsncmp(name, L"Chrome_WidgetWin", 16) == 0) target = at;
    }
    POINT p = {screen_px.x, screen_px.y};
    ScreenToClient(target, &p);
    const LPARAM lp = MAKELPARAM(static_cast<SHORT>(p.x), static_cast<SHORT>(p.y));
    PostMessageW(target, WM_MOUSEMOVE, 0, lp);
    PostMessageW(target, WM_LBUTTONDOWN, MK_LBUTTON, lp);
    PostMessageW(target, WM_LBUTTONUP, 0, lp);
  }
#endif  // VEYRA_TEST_HOOKS

 private:
  static std::vector<WindowFrameWin*>& Watchers() {
    static std::vector<WindowFrameWin*> watchers;
    return watchers;
  }
  static inline HHOOK g_press_hook = nullptr;

  static bool IsClientPress(UINT msg) {
    switch (msg) {
      case WM_LBUTTONDOWN:
      case WM_LBUTTONDBLCLK:
      case WM_RBUTTONDOWN:
      case WM_RBUTTONDBLCLK:
      case WM_MBUTTONDOWN:
      case WM_MBUTTONDBLCLK:
      case WM_XBUTTONDOWN:
      case WM_XBUTTONDBLCLK:
        return true;
      default:
        return false;
    }
  }
  // Coordinates in screen pixels (non-client mouse and pointer messages).
  static bool IsScreenPress(UINT msg) {
    switch (msg) {
      case WM_NCLBUTTONDOWN:
      case WM_NCLBUTTONDBLCLK:
      case WM_NCRBUTTONDOWN:
      case WM_NCRBUTTONDBLCLK:
      case WM_NCMBUTTONDOWN:
      case WM_NCMBUTTONDBLCLK:
      case WM_NCXBUTTONDOWN:
      case WM_NCXBUTTONDBLCLK:
      case WM_NCPOINTERDOWN:
      case WM_POINTERDOWN:
        return true;
      default:
        return false;
    }
  }

  static LRESULT CALLBACK PressHook(int code, WPARAM wp, LPARAM lp) {
    if (code == HC_ACTION && wp == PM_REMOVE) {
      const MSG* m = reinterpret_cast<const MSG*>(lp);
      if (m && m->hwnd && (IsClientPress(m->message) || IsScreenPress(m->message))) {
        // A copy: a delegate may stop watching while this runs.
        const std::vector<WindowFrameWin*> watchers = Watchers();
        for (WindowFrameWin* w : watchers) {
          auto& live = Watchers();
          if (std::find(live.begin(), live.end(), w) != live.end()) w->OnPress(*m);
        }
      }
    }
    return CallNextHookEx(nullptr, code, wp, lp);
  }

  void OnPress(const MSG& m) {
    if (!hwnd_) return;
    const HWND root = GetAncestor(m.hwnd, GA_ROOT);
    if (root != hwnd_) {
      // Popups this window owns (a <select> list of the sidebar, an
      // extension popup, the palette) are part of what the user is doing.
      if (root && GetWindow(root, GW_OWNER) == hwnd_) return;
      return delegate_->OnOutsidePress();
    }
    // Caption, title strip buttons, resize borders, the sidebar's drag areas
    // (all non-client), touch and pen contacts anywhere but the sidebar.
    POINT p = {GET_X_LPARAM(m.lParam), GET_Y_LPARAM(m.lParam)};
    if (IsScreenPress(m.message)) {
      if (m.message != WM_POINTERDOWN) return delegate_->OnOutsidePress();
      ScreenToClient(hwnd_, &p);
    } else {
      MapWindowPoints(m.hwnd, hwnd_, &p, 1);
    }
    if (!delegate_->IsSidebarPress(m.hwnd, CefPoint(p.x, p.y))) delegate_->OnOutsidePress();
  }

  static LRESULT CALLBACK Proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto* self = static_cast<WindowFrameWin*>(GetPropW(hwnd, kFrameProp));
    if (!self) {
      // Uninstalled but still in the chain: pass everything through.
      auto original = reinterpret_cast<WNDPROC>(GetPropW(hwnd, kOriginalProcProp));
      return original ? CallWindowProcW(original, hwnd, msg, wp, lp)
                      : DefWindowProcW(hwnd, msg, wp, lp);
    }
    return self->Handle(msg, wp, lp);
  }

  // Full screen (Chromium drops WS_THICKFRAME/WS_CAPTION): no caption to
  // remove and no resize band; Chromium's own handling applies.
  bool IsFullscreen() const {
    return (GetWindowLongW(hwnd_, GWL_STYLE) & WS_THICKFRAME) == 0;
  }

  // The width of the resize frame Windows puts left/right/bottom, which is
  // also how far a maximized window hangs over the monitor edge.
  int FrameThickness() const {
    const UINT dpi = GetDpiForWindow(hwnd_);
    return GetSystemMetricsForDpi(SM_CYSIZEFRAME, dpi) +
           GetSystemMetricsForDpi(SM_CXPADDEDBORDER, dpi);
  }

  int ResizeBand() const { return FrameThickness(); }

  LRESULT OnNcCalcSize(WPARAM wp, LPARAM lp) {
    auto* params = reinterpret_cast<NCCALCSIZE_PARAMS*>(lp);
    const LONG top = params->rgrc[0].top;
    // The standard frame (borders left/right/bottom) from Windows itself...
    const LRESULT result = DefWindowProcW(hwnd_, WM_NCCALCSIZE, wp, lp);
    if (result != 0) return result;
    // ...without the caption: the top edge belongs to the client area.
    RECT& client = params->rgrc[0];
    client.top = top;
    if (IsZoomed(hwnd_)) {
      client.top += FrameThickness();
      // An auto-hide taskbar only appears when the mouse reaches the screen
      // edge: leave that edge one pixel free.
      APPBARDATA state = {sizeof(state)};
      if (SHAppBarMessage(ABM_GETSTATE, &state) & ABS_AUTOHIDE) {
        MONITORINFO mi = {sizeof(mi)};
        GetMonitorInfoW(MonitorFromWindow(hwnd_, MONITOR_DEFAULTTONEAREST), &mi);
        auto has_bar = [&](UINT edge) {
          APPBARDATA bar = {sizeof(bar)};
          bar.uEdge = edge;
          bar.rc = mi.rcMonitor;
          return SHAppBarMessage(ABM_GETAUTOHIDEBAREX, &bar) != 0;
        };
        if (has_bar(ABE_BOTTOM)) {
          client.bottom -= 1;
        } else if (has_bar(ABE_LEFT)) {
          client.left += 1;
        } else if (has_bar(ABE_TOP)) {
          client.top += 1;
        } else if (has_bar(ABE_RIGHT)) {
          client.right -= 1;
        }
      }
    }
    return 0;
  }

  LRESULT OnNcHitTest(LPARAM lp) {
    // Borders left/right/bottom are still the system frame.
    const LRESULT system = DefWindowProcW(hwnd_, WM_NCHITTEST, 0, lp);
    if (system != HTCLIENT) return system;
    const POINT screen = {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
    POINT client = screen;
    ScreenToClient(hwnd_, &client);
    RECT rc = {};
    GetClientRect(hwnd_, &rc);
    const int band = ResizeBand();
    const FrameHit top = window::TopResizeHit(
        client.x, client.y, rc.right - rc.left, band, band * 2,
        IsZoomed(hwnd_) || IsFullscreen());
    if (top != FrameHit::kClient) return ToHitCode(top);
    return ToHitCode(delegate_->FrameHitTest(CefPoint(client.x, client.y)));
  }

  void SetButtons(FrameHit hovered, FrameHit pressed) {
    if (hovered == hovered_ && pressed == pressed_) return;
    hovered_ = hovered;
    pressed_ = pressed;
    if (hovered_ != FrameHit::kClient || pressed_ != FrameHit::kClient) {
      SetTimer(hwnd_, kHoverTimerId, kHoverTimerMs, nullptr);
    } else {
      KillTimer(hwnd_, kHoverTimerId);
    }
    delegate_->OnCaptionButtonsChanged(hovered_, pressed_);
  }

  // The button under the cursor right now (kClient if none).
  FrameHit ButtonUnderCursor() {
    POINT p = {};
    if (!GetCursorPos(&p) || WindowFromPoint(p) != hwnd_) return FrameHit::kClient;
    return ButtonFromCode(
        static_cast<WPARAM>(OnNcHitTest(MAKELPARAM(static_cast<SHORT>(p.x),
                                                   static_cast<SHORT>(p.y)))));
  }

  void ShowSystemMenu(int x, int y) {
    HMENU menu = GetSystemMenu(hwnd_, FALSE);
    if (!menu) return;
    const bool zoomed = IsZoomed(hwnd_) != FALSE;
    auto enable = [&](UINT item, bool on) {
      EnableMenuItem(menu, item, MF_BYCOMMAND | (on ? MF_ENABLED : MF_GRAYED));
    };
    enable(SC_RESTORE, zoomed);
    enable(SC_MOVE, !zoomed);
    enable(SC_SIZE, !zoomed);
    enable(SC_MINIMIZE, true);
    enable(SC_MAXIMIZE, !zoomed);
    enable(SC_CLOSE, true);
    SetMenuDefaultItem(menu, SC_CLOSE, FALSE);
    const UINT flags = TPM_RETURNCMD | TPM_RIGHTBUTTON |
                       (GetSystemMetrics(SM_MENUDROPALIGNMENT) ? TPM_RIGHTALIGN
                                                               : TPM_LEFTALIGN);
    const int command = TrackPopupMenu(menu, flags, x, y, 0, hwnd_, nullptr);
    if (command) PostMessageW(hwnd_, WM_SYSCOMMAND, static_cast<WPARAM>(command), 0);
  }

  LRESULT Handle(UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
      case WM_NCCALCSIZE:
        if (wp && !IsFullscreen()) return OnNcCalcSize(wp, lp);
        break;
      case WM_NCHITTEST:
        return OnNcHitTest(lp);
      case WM_NCMOUSEMOVE: {
        const FrameHit button = ButtonFromCode(wp);
        if (button != FrameHit::kClient) {
          SetButtons(button, pressed_ == button ? button : FrameHit::kClient);
          return 0;
        }
        SetButtons(FrameHit::kClient, FrameHit::kClient);
        break;
      }
      case WM_MOUSEMOVE:
      case WM_NCMOUSELEAVE:
      case WM_MOUSELEAVE:
        SetButtons(FrameHit::kClient, FrameHit::kClient);
        break;  // Chromium tracks the mouse too.
      case WM_TIMER:
        if (wp == kHoverTimerId) {
          const FrameHit now = ButtonUnderCursor();
          if (now != hovered_) {
            SetButtons(now, pressed_ == now ? now : FrameHit::kClient);
          }
          return 0;
        }
        break;
      case WM_NCLBUTTONDOWN:
      case WM_NCLBUTTONDBLCLK: {
        const FrameHit button = ButtonFromCode(wp);
        if (button != FrameHit::kClient) {
          SetButtons(button, button);
          return 0;
        }
        // Drag, double-click maximize and top-edge resizing are the system's
        // (Aero Snap included); Chromium would end up calling it anyway.
        if (wp == HTCAPTION || wp == HTTOP || wp == HTTOPLEFT || wp == HTTOPRIGHT) {
          return DefWindowProcW(hwnd_, msg, wp, lp);
        }
        break;
      }
      case WM_NCLBUTTONUP: {
        const FrameHit button = ButtonFromCode(wp);
        if (button != FrameHit::kClient) {
          const bool click = pressed_ == button;
          SetButtons(button, FrameHit::kClient);
          // May close the window: nothing after this touches |this|.
          if (click) delegate_->OnCaptionButtonClicked(button);
          return 0;
        }
        SetButtons(FrameHit::kClient, FrameHit::kClient);
        break;
      }
      case WM_NCRBUTTONDOWN:
        if (wp == HTCAPTION) return 0;
        break;
      case WM_NCRBUTTONUP:
        if (wp == HTCAPTION) {
          ShowSystemMenu(GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
          return 0;
        }
        break;
      // Middle / right clicks in the client area (bookmarks bar items): the
      // press went to Chromium, which ignores it on a Views button.
      case WM_MBUTTONUP:
      case WM_RBUTTONUP:
        if (delegate_->OnClientMouseUp(msg == WM_MBUTTONUP ? 1 : 2,
                                       CefPoint(GET_X_LPARAM(lp), GET_Y_LPARAM(lp)))) {
          return 0;
        }
        break;
      case WM_NCDESTROY: {
        // The window goes away before the window code drops this object.
        WNDPROC original = original_;
        HWND hwnd = hwnd_;
        Uninstall(/*restore_frame=*/false);
        return CallWindowProcW(original, hwnd, msg, wp, lp);
      }
      default:
        break;
    }
    return CallWindowProcW(original_, hwnd_, msg, wp, lp);
  }

  void Uninstall(bool restore_frame) {
    if (!hwnd_) return;
    WatchOutsidePresses(false);
    KillTimer(hwnd_, kHoverTimerId);
    // Only unhook if nobody subclassed on top of this since.
    if (GetWindowLongPtrW(hwnd_, GWLP_WNDPROC) ==
        reinterpret_cast<LONG_PTR>(&WindowFrameWin::Proc)) {
      SetWindowLongPtrW(hwnd_, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(original_));
      RemovePropW(hwnd_, kOriginalProcProp);
    }
    RemovePropW(hwnd_, kFrameProp);
    if (restore_frame && IsWindow(hwnd_)) {
      SetWindowPos(hwnd_, nullptr, 0, 0, 0, 0,
                   SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER |
                       SWP_NOACTIVATE | SWP_NOOWNERZORDER);
    }
    hwnd_ = nullptr;
  }

  HWND hwnd_;
  WindowFrameDelegate* delegate_;
  WNDPROC original_ = nullptr;
  FrameHit hovered_ = FrameHit::kClient;
  FrameHit pressed_ = FrameHit::kClient;

  friend class WindowFrame;
};

}  // namespace

// static
std::unique_ptr<WindowFrame> WindowFrame::Install(CefWindowHandle window,
                                                  WindowFrameDelegate* delegate) {
  if (!window || !IsWindow(window) || !delegate) return nullptr;
  return std::make_unique<WindowFrameWin>(window, delegate);
}

bool UseFramelessCefWindow() { return false; }

bool DrawsOwnCaptionButtons() { return true; }

int SystemButtonsInset() { return 0; }

window::TitleDoubleClick SystemTitleDoubleClick() { return window::TitleDoubleClick::kZoom; }

uint32_t CurrentEventModifiers() {
  // GetKeyState reflects the keyboard as of the message being handled.
  uint32_t flags = 0;
  if (GetKeyState(VK_CONTROL) < 0) flags |= EVENTFLAG_CONTROL_DOWN;
  if (GetKeyState(VK_SHIFT) < 0) flags |= EVENTFLAG_SHIFT_DOWN;
  if (GetKeyState(VK_MENU) < 0) flags |= EVENTFLAG_ALT_DOWN;
  return flags;
}

bool SystemPrefersDark() {
  DWORD light = 1;
  DWORD size = sizeof(light);
  if (RegGetValueW(HKEY_CURRENT_USER,
                   L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                   L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &light,
                   &size) != ERROR_SUCCESS) {
    return false;
  }
  return light == 0;
}

std::string DescribeDpiAwareness(CefWindowHandle window) {
  DPI_AWARENESS_CONTEXT context =
      window ? GetWindowDpiAwarenessContext(window) : GetThreadDpiAwarenessContext();
  std::string out;
  if (AreDpiAwarenessContextsEqual(context, DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2)) {
    out = "per-monitor-v2";
  } else {
    switch (GetAwarenessFromDpiAwarenessContext(context)) {
      case DPI_AWARENESS_PER_MONITOR_AWARE:
        out = "per-monitor";
        break;
      case DPI_AWARENESS_SYSTEM_AWARE:
        out = "system";
        break;
      case DPI_AWARENESS_UNAWARE:
        out = "unaware";
        break;
      default:
        out = "invalid";
        break;
    }
  }
  if (window) out += " dpi=" + std::to_string(GetDpiForWindow(window));
  return out;
}

void SetShowWithoutActivating(CefWindowHandle window, bool on) {
  HWND hwnd = window;
  if (!hwnd || !IsWindow(hwnd)) return;
  const LONG_PTR ex = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
  SetWindowLongPtrW(hwnd, GWL_EXSTYLE, on ? (ex | WS_EX_NOACTIVATE) : (ex & ~static_cast<LONG_PTR>(WS_EX_NOACTIVATE)));
}

}  // namespace veyra::platform
