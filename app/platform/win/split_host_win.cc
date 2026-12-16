#include "app/platform/split_host.h"

#include <windows.h>
#include <windowsx.h>

#include <algorithm>
#include <cmath>

namespace veyra::platform {
namespace {

constexpr wchar_t kBackdropClass[] = L"VeyraSplitBackdrop";

COLORREF Rgb(uint32_t argb) {
  return RGB((argb >> 16) & 0xFF, (argb >> 8) & 0xFF, argb & 0xFF);
}

// |over| (its alpha, or |alpha| when given) over the opaque |under|.
COLORREF Mix(uint32_t under, uint32_t over, int alpha) {
  auto ch = [&](int shift) {
    const int a = (under >> shift) & 0xFF;
    const int b = (over >> shift) & 0xFF;
    return static_cast<BYTE>((a * (255 - alpha) + b * alpha + 127) / 255);
  };
  return RGB(ch(16), ch(8), ch(0));
}

RECT ToRect(const CefRect& r) { return RECT{r.x, r.y, r.x + r.width, r.y + r.height}; }

bool Inside(const CefRect& r, int x, int y) {
  return r.width > 0 && r.height > 0 && x >= r.x && y >= r.y && x < r.x + r.width && y < r.y + r.height;
}

class SplitBackdropWin;

SplitBackdropWin* FromHwnd(HWND hwnd) {
  return reinterpret_cast<SplitBackdropWin*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
}

class SplitBackdropWin : public SplitBackdrop {
 public:
  SplitBackdropWin(HWND container, Callbacks callbacks) : container_(container), callbacks_(std::move(callbacks)) {}
  ~SplitBackdropWin() override {
    if (hwnd_ && IsWindow(hwnd_)) {
      SetWindowLongPtrW(hwnd_, GWLP_USERDATA, 0);
      DestroyWindow(hwnd_);
    }
  }

  bool Init();

  void Show(const Look& look) override {
    if (!hwnd_ || !IsWindow(hwnd_)) return;
    look_ = look;
    RECT rc = {};
    GetClientRect(container_, &rc);
    // At the bottom of the container: the tab windows lie above it, its gaps show through.
    SetWindowPos(hwnd_, HWND_BOTTOM, 0, 0, rc.right, rc.bottom, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    InvalidateRect(hwnd_, nullptr, FALSE);
  }

  void Hide() override {
    if (dragging_) EndDrag(false);
    if (hwnd_ && IsWindowVisible(hwnd_)) ShowWindow(hwnd_, SW_HIDE);
  }

  bool IsVisible() const override { return hwnd_ && IsWindowVisible(hwnd_); }
  bool IsDragging() const override { return dragging_; }

  LRESULT Proc(UINT msg, WPARAM wp, LPARAM lp);

 private:
  // The divider's grab area: the gap and the rings next to it.
  CefRect GrabRect() const {
    CefRect r = look_.divider;
    const int pad = look_.ring_px + static_cast<int>(std::lround(2 * look_.scale));
    if (look_.vertical) {
      r.y -= pad;
      r.height += 2 * pad;
    } else {
      r.x -= pad;
      r.width += 2 * pad;
    }
    return r;
  }
  void Paint(HDC dc, const RECT& client);
  void EndDrag(bool report) {
    dragging_ = false;
    if (GetCapture() == hwnd_) ReleaseCapture();
    if (report && callbacks_.drag) callbacks_.drag(last_pos_, true);
    InvalidateRect(hwnd_, nullptr, FALSE);
  }

  HWND container_;
  HWND hwnd_ = nullptr;
  Callbacks callbacks_;
  Look look_;
  bool hover_ = false;
  bool tracking_ = false;
  bool dragging_ = false;
  int grab_offset_ = 0;
  int last_pos_ = 0;
};

LRESULT CALLBACK BackdropProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
  if (SplitBackdropWin* self = FromHwnd(hwnd)) return self->Proc(msg, wp, lp);
  return DefWindowProcW(hwnd, msg, wp, lp);
}

bool RegisterBackdropClass() {
  static const bool registered = [] {
    WNDCLASSEXW wc = {sizeof(wc)};
    wc.style = CS_DBLCLKS;
    wc.lpfnWndProc = BackdropProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = nullptr;  // WM_SETCURSOR decides.
    wc.lpszClassName = kBackdropClass;
    return RegisterClassExW(&wc) != 0;
  }();
  return registered;
}

bool SplitBackdropWin::Init() {
  if (!RegisterBackdropClass()) return false;
  hwnd_ = CreateWindowExW(WS_EX_NOACTIVATE, kBackdropClass, L"", WS_CHILD | WS_CLIPSIBLINGS, 0, 0, 0, 0, container_,
                          nullptr, GetModuleHandleW(nullptr), nullptr);
  if (!hwnd_) return false;
  SetWindowLongPtrW(hwnd_, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
  return true;
}

void SplitBackdropWin::Paint(HDC dc, const RECT& client) {
  HBRUSH bg = CreateSolidBrush(Rgb(look_.background));
  FillRect(dc, &client, bg);
  DeleteObject(bg);
  // The focused pane's ring: |ring_px| around its page, in the accent color.
  const CefRect* pane = look_.focused == 0 ? &look_.first : look_.focused == 1 ? &look_.second : nullptr;
  if (pane && pane->width > 0 && pane->height > 0 && look_.ring_px > 0) {
    HBRUSH ring = CreateSolidBrush(Mix(look_.background, look_.accent, 0xD9));
    const int r = look_.ring_px;
    const RECT p = ToRect(*pane);
    const RECT sides[] = {{p.left - r, p.top - r, p.right + r, p.top},
                          {p.left - r, p.bottom, p.right + r, p.bottom + r},
                          {p.left - r, p.top, p.left, p.bottom},
                          {p.right, p.top, p.right + r, p.bottom}};
    for (const RECT& s : sides) FillRect(dc, &s, ring);
    DeleteObject(ring);
  }
  // The divider's handle: a short rounded bar in its middle, the accent while
  // hovered or dragged.
  if (look_.divider.width > 0 && look_.divider.height > 0 && look_.drop.IsEmpty()) {
    const int thick = std::max(2, static_cast<int>(std::lround(4 * look_.scale)));
    const int len = static_cast<int>(std::lround(32 * look_.scale));
    const CefRect& d = look_.divider;
    RECT bar;
    if (look_.vertical) {
      const int cx = d.x + d.width / 2;
      const int cy = d.y + d.height / 2;
      bar = {cx - len / 2, cy - thick / 2, cx + len / 2, cy - thick / 2 + thick};
    } else {
      const int cx = d.x + d.width / 2;
      const int cy = d.y + d.height / 2;
      bar = {cx - thick / 2, cy - len / 2, cx - thick / 2 + thick, cy + len / 2};
    }
    const bool hot = hover_ || dragging_;
    const COLORREF color = hot ? Rgb(look_.accent) : Mix(look_.background, look_.grip, look_.grip >> 24);
    HBRUSH brush = CreateSolidBrush(color);
    HPEN pen = CreatePen(PS_SOLID, 1, color);
    HGDIOBJ old_brush = SelectObject(dc, brush);
    HGDIOBJ old_pen = SelectObject(dc, pen);
    RoundRect(dc, bar.left, bar.top, bar.right, bar.bottom, thick, thick);
    SelectObject(dc, old_brush);
    SelectObject(dc, old_pen);
    DeleteObject(brush);
    DeleteObject(pen);
  }
  // A tab dragged from the tab list: where it would go, a calm tinted card
  // with an accent edge.
  if (!look_.drop.IsEmpty()) {
    const int radius = static_cast<int>(std::lround(12 * look_.scale));
    const int edge = std::max(1, static_cast<int>(std::lround(1.5f * look_.scale)));
    HBRUSH fill = CreateSolidBrush(Mix(look_.background, look_.accent, 0x24));
    HPEN pen = CreatePen(PS_SOLID, edge, Mix(look_.background, look_.accent, 0xB3));
    HGDIOBJ old_brush = SelectObject(dc, fill);
    HGDIOBJ old_pen = SelectObject(dc, pen);
    const RECT r = ToRect(look_.drop);
    RoundRect(dc, r.left, r.top, r.right, r.bottom, radius, radius);
    SelectObject(dc, old_brush);
    SelectObject(dc, old_pen);
    DeleteObject(fill);
    DeleteObject(pen);
  }
}

LRESULT SplitBackdropWin::Proc(UINT msg, WPARAM wp, LPARAM lp) {
  switch (msg) {
    case WM_ERASEBKGND:
      return 1;
    case WM_PAINT: {
      PAINTSTRUCT ps;
      HDC dc = BeginPaint(hwnd_, &ps);
      RECT client = {};
      GetClientRect(hwnd_, &client);
      // Double-buffered: no flicker while the divider moves.
      HDC mem = CreateCompatibleDC(dc);
      HBITMAP bmp = CreateCompatibleBitmap(dc, std::max<LONG>(1, client.right), std::max<LONG>(1, client.bottom));
      HGDIOBJ old = SelectObject(mem, bmp);
      Paint(mem, client);
      BitBlt(dc, 0, 0, client.right, client.bottom, mem, 0, 0, SRCCOPY);
      SelectObject(mem, old);
      DeleteObject(bmp);
      DeleteDC(mem);
      EndPaint(hwnd_, &ps);
      return 0;
    }
    case WM_MOUSEACTIVATE:
      return MA_NOACTIVATE;  // The page keeps the keys while the divider moves.
    case WM_SETCURSOR: {
      POINT pt;
      GetCursorPos(&pt);
      ScreenToClient(hwnd_, &pt);
      const bool on = dragging_ || Inside(GrabRect(), pt.x, pt.y);
      SetCursor(LoadCursorW(nullptr, on ? (look_.vertical ? IDC_SIZENS : IDC_SIZEWE) : IDC_ARROW));
      return TRUE;
    }
    case WM_MOUSEMOVE: {
      const int x = GET_X_LPARAM(lp);
      const int y = GET_Y_LPARAM(lp);
      if (dragging_) {
        last_pos_ = (look_.vertical ? y : x) - grab_offset_;
        if (callbacks_.drag) callbacks_.drag(last_pos_, false);
        return 0;
      }
      const bool on = Inside(GrabRect(), x, y);
      if (on != hover_) {
        hover_ = on;
        InvalidateRect(hwnd_, nullptr, FALSE);
      }
      if (!tracking_) {
        TRACKMOUSEEVENT t = {sizeof(t), TME_LEAVE, hwnd_, 0};
        tracking_ = TrackMouseEvent(&t) != FALSE;
      }
      return 0;
    }
    case WM_MOUSELEAVE:
      tracking_ = false;
      if (hover_) {
        hover_ = false;
        InvalidateRect(hwnd_, nullptr, FALSE);
      }
      return 0;
    case WM_LBUTTONDOWN: {
      const int x = GET_X_LPARAM(lp);
      const int y = GET_Y_LPARAM(lp);
      if (Inside(GrabRect(), x, y)) {
        dragging_ = true;
        const CefRect& d = look_.divider;
        const int middle = look_.vertical ? d.y + d.height / 2 : d.x + d.width / 2;
        grab_offset_ = (look_.vertical ? y : x) - middle;
        last_pos_ = middle;
        SetCapture(hwnd_);
        InvalidateRect(hwnd_, nullptr, FALSE);
      } else if (callbacks_.focus) {
        // A click on a ring or the margin next to a pane focuses that pane.
        const CefRect& a = look_.first;
        const int split = look_.vertical ? a.y + a.height : a.x + a.width;
        callbacks_.focus((look_.vertical ? y : x) < split ? 0 : 1);
      }
      return 0;
    }
    case WM_LBUTTONUP:
      if (dragging_) EndDrag(true);
      return 0;
    case WM_CAPTURECHANGED:
      if (dragging_ && reinterpret_cast<HWND>(lp) != hwnd_) EndDrag(true);
      return 0;
    case WM_LBUTTONDBLCLK:
      if (Inside(GrabRect(), GET_X_LPARAM(lp), GET_Y_LPARAM(lp)) && callbacks_.reset) callbacks_.reset();
      return 0;
    default:
      break;
  }
  return DefWindowProcW(hwnd_, msg, wp, lp);
}

}  // namespace

// static
std::unique_ptr<SplitBackdrop> SplitBackdrop::Create(const TabContainer& container, Callbacks callbacks) {
  HWND parent = container.handle();
  if (!parent || !IsWindow(parent)) return nullptr;
  auto backdrop = std::make_unique<SplitBackdropWin>(parent, std::move(callbacks));
  if (!backdrop->Init()) return nullptr;
  return backdrop;
}

void SetTabWindowRect(CefWindowHandle browser_window, const CefRect& rect_px) {
  if (!browser_window || !IsWindow(browser_window)) return;
  // As SetTabWindowVisible: a background tab's window must take clicks now.
  const LONG_PTR ex_style = GetWindowLongPtrW(browser_window, GWL_EXSTYLE);
  if (ex_style & WS_EX_NOACTIVATE) SetWindowLongPtrW(browser_window, GWL_EXSTYLE, ex_style & ~WS_EX_NOACTIVATE);
  RECT now = {};
  GetWindowRect(browser_window, &now);
  MapWindowPoints(HWND_DESKTOP, GetParent(browser_window), reinterpret_cast<POINT*>(&now), 2);
  UINT flags = SWP_NOACTIVATE | SWP_NOZORDER | SWP_SHOWWINDOW;
  if (now.left == rect_px.x && now.top == rect_px.y && now.right - now.left == rect_px.width &&
      now.bottom - now.top == rect_px.height) {
    flags |= SWP_NOMOVE | SWP_NOSIZE;
  }
  SetWindowPos(browser_window, nullptr, rect_px.x, rect_px.y, rect_px.width, rect_px.height, flags);
}

void RaiseTabWindow(CefWindowHandle browser_window) {
  if (!browser_window || !IsWindow(browser_window)) return;
  SetWindowPos(browser_window, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
}

void SetTabWindowBottomRadius(CefWindowHandle browser_window, int radius_px) {
  if (!browser_window || !IsWindow(browser_window)) return;
  if (radius_px <= 0) {
    SetWindowRgn(browser_window, nullptr, TRUE);
    return;
  }
  RECT rc = {};
  GetClientRect(browser_window, &rc);
  const int w = rc.right - rc.left;
  const int h = rc.bottom - rc.top;
  if (w <= 2 * radius_px || h <= 2 * radius_px) {
    SetWindowRgn(browser_window, nullptr, TRUE);
    return;
  }
  // Square top (under the card's header), round bottom. The system owns the region once set.
  HRGN region = CreateRectRgn(0, 0, w, h - radius_px);
  HRGN round = CreateRoundRectRgn(0, 0, w + 1, h + 1, 2 * radius_px, 2 * radius_px);
  CombineRgn(region, region, round, RGN_OR);
  DeleteObject(round);
  if (!SetWindowRgn(browser_window, region, TRUE)) DeleteObject(region);
}

CefRect TabWindowRect(CefWindowHandle browser_window) {
  if (!browser_window || !IsWindow(browser_window)) return CefRect();
  RECT rc = {};
  GetWindowRect(browser_window, &rc);
  MapWindowPoints(HWND_DESKTOP, GetParent(browser_window), reinterpret_cast<POINT*>(&rc), 2);
  return CefRect(rc.left, rc.top, rc.right - rc.left, rc.bottom - rc.top);
}

}  // namespace veyra::platform
