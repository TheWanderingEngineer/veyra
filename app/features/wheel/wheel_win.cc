// Quick Wheel (UI-060), Windows: the overlay's layered window and the hold detection (wheel_platform.h).
#if defined(_WIN32)

#include <windows.h>
#include <windowsx.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <string>

#include "app/features/wheel/wheel_platform.h"
#include "include/base/cef_callback.h"
#include "include/base/cef_logging.h"
#include "include/views/cef_display.h"
#include "include/wrapper/cef_closure_task.h"
#include "include/cef_task.h"

namespace veyra::wheel {
namespace {

constexpr wchar_t kSurfaceClass[] = L"VeyraQuickWheel";

int64_t NowMs() {
  using namespace std::chrono;
  return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

CefPoint PxToDip(POINT p) { return CefDisplay::ConvertScreenPointFromPixels(CefPoint(p.x, p.y)); }

POINT DipToPx(double x, double y) {
  const CefPoint px = CefDisplay::ConvertScreenPointToPixels(
      CefPoint(static_cast<int>(std::lround(x)), static_cast<int>(std::lround(y))));
  return POINT{px.x, px.y};
}

// The logical right button's physical key (swapped buttons: the left one).
int RightButtonKey() { return GetSystemMetrics(SM_SWAPBUTTON) ? VK_LBUTTON : VK_RBUTTON; }

#if VEYRA_TEST_HOOKS
bool g_test_mode = false;
#endif

bool TestModeOn() {
#if VEYRA_TEST_HOOKS
  return g_test_mode;
#else
  return false;
#endif
}

}  // namespace

// ---------------------------------------------------------------------------------------------------------------
// Surface

namespace platform {
namespace {

class SurfaceWin : public Surface {
 public:
  explicit SurfaceWin(SurfaceEvents events) : events_(std::move(events)) {}
  ~SurfaceWin() override {
    if (hwnd_) DestroyWindow(hwnd_);
    if (bitmap_) DeleteObject(bitmap_);
    if (dc_) DeleteDC(dc_);
  }

  bool Init() {
    static bool registered = false;
    HINSTANCE instance = GetModuleHandleW(nullptr);
    if (!registered) {
      WNDCLASSEXW wc = {sizeof(wc)};
      wc.lpfnWndProc = &SurfaceWin::Proc;
      wc.hInstance = instance;
      wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
      wc.lpszClassName = kSurfaceClass;
      if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;
      registered = true;
    }
    hwnd_ = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, kSurfaceClass, L"", WS_POPUP, 0, 0,
                            1, 1, nullptr, nullptr, instance, this);
    if (!hwnd_) return false;
    SetWindowLongPtrW(hwnd_, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
    dc_ = CreateCompatibleDC(nullptr);
    return dc_ != nullptr;
  }

  void Place(CefWindowHandle owner, const CefRect& dip_bounds, float scale) override {
    HWND root = owner ? GetAncestor(owner, GA_ROOT) : nullptr;
    if (root && reinterpret_cast<HWND>(GetWindowLongPtrW(hwnd_, GWLP_HWNDPARENT)) != root) {
      SetWindowLongPtrW(hwnd_, GWLP_HWNDPARENT, reinterpret_cast<LONG_PTR>(root));
    }
    origin_ = DipToPx(dip_bounds.x, dip_bounds.y);
    scale_ = scale;
  }

  void Paint(const void* bgra, int width, int height) override {
    if (width <= 0 || height <= 0) return;
    if (width != width_ || height != height_ || !bitmap_) {
      if (bitmap_) DeleteObject(bitmap_);
      BITMAPINFO bi = {};
      bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
      bi.bmiHeader.biWidth = width;
      bi.bmiHeader.biHeight = -height;  // top-down
      bi.bmiHeader.biPlanes = 1;
      bi.bmiHeader.biBitCount = 32;
      bi.bmiHeader.biCompression = BI_RGB;
      bitmap_ = CreateDIBSection(dc_, &bi, DIB_RGB_COLORS, &bits_, nullptr, 0);
      if (!bitmap_) return;
      SelectObject(dc_, bitmap_);
      width_ = width;
      height_ = height;
    }
    std::memcpy(bits_, bgra, static_cast<size_t>(width) * height * 4);
    GdiFlush();
    POINT src = {0, 0};
    SIZE size = {width, height};
    BLENDFUNCTION blend = {AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
    POINT dst = origin_;
    UpdateLayeredWindow(hwnd_, nullptr, &dst, &size, dc_, &src, 0, &blend, ULW_ALPHA);
  }

  void Show() override {
    if (visible_) return;
    visible_ = true;
    SetWindowPos(hwnd_, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
  }

  void Hide() override {
    visible_ = false;
    ReleaseOurCapture();
    ShowWindow(hwnd_, SW_HIDE);
  }

  bool visible() const override { return visible_; }

  void TrackRightButton(bool on) override {
    tracking_ = on;
    UpdateCapture();
  }

  void SetClickMode(bool on) override {
    click_mode_ = on;
    UpdateCapture();
  }

 private:
  void UpdateCapture() {
    if (tracking_ || click_mode_) {
      if (GetCapture() != hwnd_) {
        own_capture_change_ = true;
        SetCapture(hwnd_);
        own_capture_change_ = false;
      }
    } else {
      ReleaseOurCapture();
    }
  }

  void ReleaseOurCapture() {
    if (GetCapture() == hwnd_) {
      own_capture_change_ = true;
      ReleaseCapture();
      own_capture_change_ = false;
    }
  }

  CefPoint ScreenDip(LPARAM lp) const {
    POINT p = {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
    ClientToScreen(hwnd_, &p);
    return PxToDip(p);
  }

  static LRESULT CALLBACK Proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto* self = reinterpret_cast<SurfaceWin*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (!self) return DefWindowProcW(hwnd, msg, wp, lp);
    switch (msg) {
      case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
      case WM_SETCURSOR:
        SetCursor(LoadCursorW(nullptr, IDC_ARROW));
        return TRUE;
      case WM_MOUSEMOVE: {
        const CefPoint p = self->ScreenDip(lp);
        if (self->events_.moved) self->events_.moved(p.x, p.y);
        return 0;
      }
      case WM_RBUTTONUP:
      case WM_LBUTTONUP: {
        // Swapped buttons arrive already swapped (logical buttons).
        const CefPoint p = self->ScreenDip(lp);
        if (msg == WM_RBUTTONUP && self->tracking_) {
          if (self->events_.released) self->events_.released(p.x, p.y);
        } else if (msg == WM_LBUTTONUP && self->click_mode_ && !self->tracking_) {
          if (self->events_.clicked) self->events_.clicked(p.x, p.y);
        }
        return 0;
      }
      case WM_LBUTTONDOWN:
      case WM_LBUTTONDBLCLK:
        return 0;  // Click mode decides on the release.
      case WM_RBUTTONDOWN:
      case WM_RBUTTONDBLCLK:
      case WM_MBUTTONDOWN:
      case WM_XBUTTONDOWN:
        if (!self->tracking_ && self->events_.dismissed) self->events_.dismissed();
        return 0;
      case WM_CAPTURECHANGED:
        if (!self->own_capture_change_ && (self->tracking_ || self->click_mode_)) {
          // Someone else took the mouse (a system menu, Alt+Tab): the wheel goes.
          self->tracking_ = false;
          self->click_mode_ = false;
          if (self->events_.dismissed) self->events_.dismissed();
        }
        return 0;
      case WM_NCHITTEST:
        return HTCLIENT;
      default:
        break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
  }

  SurfaceEvents events_;
  HWND hwnd_ = nullptr;
  HDC dc_ = nullptr;
  HBITMAP bitmap_ = nullptr;
  void* bits_ = nullptr;
  int width_ = 0, height_ = 0;
  POINT origin_ = {0, 0};
  float scale_ = 1;
  bool visible_ = false;
  bool tracking_ = false;
  bool click_mode_ = false;
  bool own_capture_change_ = false;
};

}  // namespace

// static
std::unique_ptr<Surface> Surface::Create(SurfaceEvents events) {
  auto surface = std::make_unique<SurfaceWin>(std::move(events));
  if (!surface->Init()) {
    LOG(ERROR) << "Quick Wheel: the overlay window could not be created (" << GetLastError() << ")";
    return nullptr;
  }
  return surface;
}

bool PointerPosition(double* x, double* y) {
  POINT p;
  if (!GetCursorPos(&p)) return false;
  const CefPoint d = PxToDip(p);
  *x = d.x;
  *y = d.y;
  return true;
}

float ScaleAt(double x, double y, CefRect* work_area) {
  CefRefPtr<CefDisplay> display = CefDisplay::GetDisplayNearestPoint(
      CefPoint(static_cast<int>(std::lround(x)), static_cast<int>(std::lround(y))), /*input_pixel_coords=*/false);
  if (!display) {
    if (work_area) *work_area = CefRect();
    return 1.0f;
  }
  if (work_area) *work_area = display->GetWorkArea();
  const float scale = display->GetDeviceScaleFactor();
  return scale > 0 ? scale : 1.0f;
}

bool RightButtonHeld() { return (GetAsyncKeyState(RightButtonKey()) & 0x8000) != 0; }

bool WindowContains(CefWindowHandle outer, CefWindowHandle inner) {
  return outer && inner && (outer == inner || IsChild(outer, inner));
}

}  // namespace platform

// ---------------------------------------------------------------------------------------------------------------
// Input: the hold detection (a WH_GETMESSAGE hook on this thread: Veyra's own windows only).

namespace input {
namespace {

// Marks the right release Veyra posts at the hold time (never set by the OS: mouse wParams use the low bits).
constexpr WPARAM kSyntheticBit = 0x40000000;
// A hold posted but no context menu within this: the page took the event (cancelled contextmenu).
constexpr int64_t kTakeWithinMs = 1500;

struct HoldState {
  bool pressed = false;      // A right press on a page, still within the hold time.
  bool posted = false;       // The hold time passed: the early release was posted.
  bool taken = false;        // RunContextMenu took it (the wheel or the normal menu).
  bool real_up = false;      // The user's own release came after |posted|.
  HWND hwnd = nullptr;
  int browser_id = 0;
  POINT down_px = {0, 0};
  int64_t down_ms = 0;
  int64_t posted_ms = 0;
  int hold_ms = 250;
  int seq = 0;
};

HHOOK g_hook = nullptr;
Resolver g_resolver;
HoldState g_hold;

int TolerancePx(POINT at) {
  // ~6 DIPs at the display's scale.
  const CefPoint dip = PxToDip(at);
  CefRefPtr<CefDisplay> d = CefDisplay::GetDisplayNearestPoint(dip, false);
  const float scale = d ? d->GetDeviceScaleFactor() : 1.0f;
  return std::max(3, static_cast<int>(std::lround(6 * (scale > 0 ? scale : 1))));
}

void Fire(int seq) {
  if (!g_hold.pressed || g_hold.seq != seq || g_hold.posted) return;
  if (!TestModeOn() && !platform::RightButtonHeld()) {
    g_hold.pressed = false;
    return;
  }
  if (!IsWindow(g_hold.hwnd)) {
    g_hold.pressed = false;
    return;
  }
  POINT client = g_hold.down_px;
  ScreenToClient(g_hold.hwnd, &client);
  WPARAM wp = kSyntheticBit;
  if (GetKeyState(VK_SHIFT) & 0x8000) wp |= MK_SHIFT;
  if (GetKeyState(VK_CONTROL) & 0x8000) wp |= MK_CONTROL;
  g_hold.posted = true;
  g_hold.posted_ms = NowMs();
  // Chromium raises the context menu on the right release (Windows): this one makes it come now, for the press.
  PostMessageW(g_hold.hwnd, WM_RBUTTONUP, wp, MAKELPARAM(client.x, client.y));
}

void StartHold(HWND hwnd, POINT screen_px) {
  int browser_id = 0;
  int hold_ms = 0;
  if (!g_resolver) return;
  if (!g_resolver(hwnd, &browser_id, &hold_ms) || browser_id <= 0 || hold_ms <= 0) return;
  g_hold = HoldState();
  g_hold.pressed = true;
  g_hold.hwnd = hwnd;
  g_hold.browser_id = browser_id;
  g_hold.down_px = screen_px;
  g_hold.down_ms = NowMs();
  g_hold.hold_ms = hold_ms;
  static int seq = 0;
  g_hold.seq = ++seq;
  CefPostDelayedTask(TID_UI, base::BindOnce(&Fire, g_hold.seq), hold_ms);
}

LRESULT CALLBACK GetMsgProc(int code, WPARAM wp, LPARAM lp) {
  if (code == HC_ACTION && wp == PM_REMOVE) {
    MSG* m = reinterpret_cast<MSG*>(lp);
    switch (m->message) {
      case WM_RBUTTONDOWN:
      case WM_RBUTTONDBLCLK: {
        // Only a plain right press: none of the other buttons held (a drag, a text selection, a video's control).
        const bool others = (m->wParam & (MK_LBUTTON | MK_MBUTTON | MK_XBUTTON1 | MK_XBUTTON2)) != 0;
        g_hold.pressed = false;
        if (!others) {
          POINT p = {GET_X_LPARAM(m->lParam), GET_Y_LPARAM(m->lParam)};
          ClientToScreen(m->hwnd, &p);
          StartHold(m->hwnd, p);
        }
        break;
      }
      case WM_MOUSEMOVE:
        if (g_hold.pressed && !g_hold.posted) {
          POINT p = {GET_X_LPARAM(m->lParam), GET_Y_LPARAM(m->lParam)};
          ClientToScreen(m->hwnd, &p);
          const int tol = TolerancePx(g_hold.down_px);
          const int dx = p.x - g_hold.down_px.x, dy = p.y - g_hold.down_px.y;
          if (dx * dx + dy * dy > tol * tol) g_hold.pressed = false;  // A right drag: the page's.
        }
        break;
      case WM_LBUTTONDOWN:
      case WM_MBUTTONDOWN:
      case WM_XBUTTONDOWN:
        if (g_hold.pressed && !g_hold.posted) g_hold.pressed = false;
        break;
      case WM_RBUTTONUP:
        if (m->wParam & kSyntheticBit) {
          m->wParam &= ~kSyntheticBit;  // Ours: let Chromium have it as a normal release.
        } else if (g_hold.posted && g_hold.pressed && IsWindow(g_hold.hwnd) &&
                   GetAncestor(m->hwnd, GA_ROOT) == GetAncestor(g_hold.hwnd, GA_ROOT)) {
          // The user's own release after the posted one: the page already had its release.
          g_hold.real_up = true;
          g_hold.pressed = false;
          m->message = WM_NULL;
        } else {
          g_hold.pressed = false;  // A quick click: everything as usual.
        }
        break;
      default:
        break;
    }
  }
  return CallNextHookEx(g_hook, code, wp, lp);
}

}  // namespace

void Install(Resolver resolver) {
  g_resolver = std::move(resolver);
  if (g_hook) return;
  g_hook = SetWindowsHookExW(WH_GETMESSAGE, &GetMsgProc, nullptr, GetCurrentThreadId());
  if (!g_hook) LOG(ERROR) << "Quick Wheel: input hook failed (" << GetLastError() << ")";
}

void Uninstall() {
  if (g_hook) UnhookWindowsHookEx(g_hook);
  g_hook = nullptr;
  g_resolver = nullptr;
  g_hold = HoldState();
}

bool TakeHold(int browser_id, double* x, double* y) {
  if (!g_hold.posted || g_hold.taken || g_hold.real_up || g_hold.browser_id != browser_id) return false;
  if (NowMs() - g_hold.posted_ms > kTakeWithinMs) return false;
  g_hold.taken = true;
  const CefPoint dip = PxToDip(g_hold.down_px);
  *x = dip.x;
  *y = dip.y;
  return true;
}

void HoldHandled(bool wheel_opened) {
  // The real release stays swallowed either way (the page had its release at the hold time).
  (void)wheel_opened;
}

HoldResult TrackHold(int, double, double*, double*) { return HoldResult::kReleased; }

// The trackpad gesture is the Mac's (wheel_mac.mm).
void InstallFingers(FingerHooks) {}
bool FingersPending(int) { return false; }
void FingersOpened(int, bool) {}
void FingersClosed() {}

#if VEYRA_TEST_HOOKS
void SetTestMode(bool on) { g_test_mode = on; }
bool TestMode() { return g_test_mode; }

namespace {
bool g_test_right = false;
bool g_test_left = false;

// The deepest visible child of |root| at screen pixel |px| (the window Chromium reads input from), whatever other
// apps' windows cover on the desktop.
HWND DeepestChildAt(HWND root, POINT px) {
  HWND h = root;
  for (int depth = 0; h && depth < 16; ++depth) {
    POINT c = px;
    ScreenToClient(h, &c);
    HWND child = ChildWindowFromPointEx(h, c, CWP_SKIPINVISIBLE | CWP_SKIPTRANSPARENT | CWP_SKIPDISABLED);
    if (!child || child == h) break;
    h = child;
  }
  return h;
}
}  // namespace

void PostTestMouse(CefWindowHandle window, const char* type, double x, double y) {
  const POINT px = DipToPx(x, y);
  HWND target = GetCapture();
  if (!target && window) target = DeepestChildAt(window, px);
  if (!target) return;
  POINT client = px;
  ScreenToClient(target, &client);
  const LPARAM lp = MAKELPARAM(client.x, client.y);
  const WPARAM held = (g_test_right ? MK_RBUTTON : 0) | (g_test_left ? MK_LBUTTON : 0);
  const std::string t = type;
  if (t == "down") {
    g_test_right = true;
    PostMessageW(target, WM_RBUTTONDOWN, held | MK_RBUTTON, lp);
  } else if (t == "move") {
    PostMessageW(target, WM_MOUSEMOVE, held, lp);
  } else if (t == "up") {
    g_test_right = false;
    PostMessageW(target, WM_RBUTTONUP, held & ~static_cast<WPARAM>(MK_RBUTTON), lp);
  } else if (t == "ldown") {
    g_test_left = true;
    PostMessageW(target, WM_LBUTTONDOWN, held | MK_LBUTTON, lp);
  } else if (t == "lup") {
    g_test_left = false;
    PostMessageW(target, WM_LBUTTONUP, held & ~static_cast<WPARAM>(MK_LBUTTON), lp);
  }
}
bool PostTestFingers(CefWindowHandle, const char*, double, double, double, double) { return false; }
std::string FingerStateForTests() { return std::string(); }
void FingerStatsForTests(int* events, int* max_us) { *events = *max_us = 0; }
#endif

}  // namespace input
}  // namespace veyra::wheel

#endif  // defined(_WIN32)
