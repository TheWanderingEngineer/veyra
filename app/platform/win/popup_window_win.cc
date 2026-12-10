// Windows side of app/platform/popup_window.h (EXT-003, EXT-009).

#include "app/platform/popup_window.h"

#include <windows.h>

#include <dwmapi.h>
#include <timeapi.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>

#pragma comment(lib, "dwmapi.lib")
#pragma comment(lib, "winmm.lib")

namespace veyra::platform {
namespace {

// Windows 11 (build 22000+) DWM attributes; older SDKs lack the names and
// older Windows rejects them (E_INVALIDARG), which is fine: square corners.
constexpr DWORD kDwmWindowCornerPreference = 33;  // DWMWA_WINDOW_CORNER_PREFERENCE
constexpr DWORD kDwmBorderColor = 34;             // DWMWA_BORDER_COLOR
constexpr DWORD kDwmCornerRound = 2;              // DWMWCP_ROUND

std::wstring Widen(const std::string& utf8) {
  if (utf8.empty()) return {};
  const int n = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()),
                                    nullptr, 0);
  std::wstring out(static_cast<size_t>(n), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), out.data(), n);
  return out;
}

// The drop shadow. DWM draws its shadow only for windows with a system
// frame; Chromium's frameless popup has none (and giving it one fights
// Chromium's own frame handling). So, like Chrome draws its bubbles'
// shadows itself, the popup gets a companion window: click-through, never
// activated, owned by the same browser window, kept right below the popup
// and following it (a subclass of the popup sees every move, resize, show,
// hide and its destruction). Its picture is a soft shadow of the popup's
// rounded shape (two layers like Windows 11's: a tight key shadow and a wide
// ambient one), drawn with per-pixel alpha (UpdateLayeredWindow); it fades
// with the popup.
constexpr wchar_t kShadowClass[] = L"VeyraPopupShadow";
constexpr wchar_t kOriginalProcProp[] = L"VeyraPopupOriginalProc";
constexpr wchar_t kShadowProp[] = L"VeyraPopupShadow";

// DIP; scaled by the popup's DPI.
constexpr double kCornerRadius = 8;  // DWMWCP_ROUND.
constexpr int kShadowMargin = 32;    // Around the popup.
struct ShadowLayer {
  double offset_y;
  double blur;  // CSS box-shadow blur radius.
  double light_alpha;
  double dark_alpha;
};
constexpr ShadowLayer kLayers[] = {
    {2, 6, 0.10, 0.30},    // Key: close, crisp.
    {10, 28, 0.16, 0.42},  // Ambient: wide, soft, falls below the popup.
};

// CSS-style blurred edge: 0.5 * erfc(d / (sigma * sqrt(2))), sigma = blur / 2.
double EdgeCoverage(double distance, double blur) {
  if (blur <= 0) return distance <= 0 ? 1 : 0;
  return 0.5 * std::erfc(distance / (blur / 2 * 1.41421356237));
}

// Signed distance from (x, y) to a rounded rectangle (negative inside).
double RoundedRectDistance(double x, double y, double left, double top, double right,
                           double bottom, double radius) {
  const double cx = (left + right) / 2, cy = (top + bottom) / 2;
  const double hx = (right - left) / 2 - radius, hy = (bottom - top) / 2 - radius;
  const double qx = std::abs(x - cx) - hx, qy = std::abs(y - cy) - hy;
  const double ox = std::max(qx, 0.0), oy = std::max(qy, 0.0);
  return std::sqrt(ox * ox + oy * oy) + std::min(std::max(qx, qy), 0.0) - radius;
}

class PopupShadow {
 public:
  PopupShadow(HWND popup, bool dark) : popup_(popup), dark_(dark) {}
  ~PopupShadow() {
    if (window_) DestroyWindow(window_);
    if (dc_) DeleteDC(dc_);
    if (bitmap_) DeleteObject(bitmap_);
  }

  void SetOpacity(double opacity) {
    opacity_ = opacity;
    Update();
  }

  // Follows the popup: position, size, visibility and z-order.
  void Update() {
    if (!IsWindowVisible(popup_) || IsIconic(popup_)) {
      if (window_) ShowWindow(window_, SW_HIDE);
      return;
    }
    RECT r = {};
    GetWindowRect(popup_, &r);
    const double scale = GetDpiForWindow(popup_) / 96.0;
    const int margin = static_cast<int>(kShadowMargin * scale + 0.5);
    const SIZE size = {r.right - r.left + 2 * margin, r.bottom - r.top + 2 * margin};
    if (!EnsureWindow() || !Render(size, margin, scale)) return;
    POINT dst = {r.left - margin, r.top - margin};
    POINT src = {0, 0};
    BLENDFUNCTION blend = {AC_SRC_OVER, 0,
                           static_cast<BYTE>(std::clamp(opacity_, 0.0, 1.0) * 255 + 0.5),
                           AC_SRC_ALPHA};
    UpdateLayeredWindow(window_, nullptr, &dst, const_cast<SIZE*>(&size), dc_, &src, 0, &blend,
                        ULW_ALPHA);
    // Right below the popup (both are owned by the browser window).
    SetWindowPos(window_, popup_, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW | SWP_NOOWNERZORDER);
  }

 private:
  bool EnsureWindow() {
    if (window_) return true;
    static ATOM atom = [] {
      WNDCLASSEXW wc = {sizeof(wc)};
      wc.lpfnWndProc = DefWindowProcW;
      wc.hInstance = GetModuleHandleW(nullptr);
      wc.lpszClassName = kShadowClass;
      return RegisterClassExW(&wc);
    }();
    if (!atom) return false;
    window_ = CreateWindowExW(
        WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, kShadowClass,
        L"", WS_POPUP, 0, 0, 1, 1, GetWindow(popup_, GW_OWNER), nullptr,
        GetModuleHandleW(nullptr), nullptr);
    return window_ != nullptr;
  }

  // Draws the shadow for a popup of |size| minus the margins (cached).
  bool Render(const SIZE& size, int margin, double scale) {
    if (bitmap_ && size.cx == size_.cx && size.cy == size_.cy) return true;
    if (dc_) DeleteDC(dc_);
    if (bitmap_) DeleteObject(bitmap_);
    dc_ = nullptr;
    bitmap_ = nullptr;
    size_ = size;
    BITMAPINFO bi = {};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = size.cx;
    bi.bmiHeader.biHeight = -size.cy;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    bitmap_ = CreateDIBSection(nullptr, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    dc_ = CreateCompatibleDC(nullptr);
    if (!bitmap_ || !dc_ || !bits) return false;
    SelectObject(dc_, bitmap_);
    const double left = margin, top = margin;
    const double right = size.cx - margin, bottom = size.cy - margin;
    const double radius = kCornerRadius * scale;
    auto* px = static_cast<uint32_t*>(bits);
    for (int y = 0; y < size.cy; ++y) {
      for (int x = 0; x < size.cx; ++x) {
        double clear = 1;  // Product of (1 - alpha) over the layers.
        for (const ShadowLayer& layer : kLayers) {
          const double oy = layer.offset_y * scale;
          const double d = RoundedRectDistance(x + 0.5, y + 0.5, left, top + oy, right,
                                               bottom + oy, radius);
          const double a = (dark_ ? layer.dark_alpha : layer.light_alpha) *
                           EdgeCoverage(d, layer.blur * scale);
          clear *= 1 - a;
        }
        // Black with premultiplied alpha: only the alpha byte is set.
        const uint32_t alpha = static_cast<uint32_t>((1 - clear) * 255 + 0.5);
        px[y * size.cx + x] = alpha << 24;
      }
    }
    GdiFlush();
    return true;
  }

  HWND popup_;
  bool dark_;
  HWND window_ = nullptr;
  HDC dc_ = nullptr;
  HBITMAP bitmap_ = nullptr;
  SIZE size_ = {};
  double opacity_ = 0;  // Shown by SetPopupWindowOpacity / ClearPopupWindowOpacity.
};

PopupShadow* ShadowOf(HWND hwnd) { return static_cast<PopupShadow*>(GetPropW(hwnd, kShadowProp)); }

LRESULT CALLBACK PopupProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
  const WNDPROC original = reinterpret_cast<WNDPROC>(GetPropW(hwnd, kOriginalProcProp));
  if (msg == WM_NCDESTROY) {
    delete ShadowOf(hwnd);
    RemovePropW(hwnd, kShadowProp);
    SetWindowLongPtrW(hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(original));
    RemovePropW(hwnd, kOriginalProcProp);
    return CallWindowProcW(original, hwnd, msg, wp, lp);
  }
  const LRESULT result = CallWindowProcW(original, hwnd, msg, wp, lp);
  if (msg == WM_WINDOWPOSCHANGED || msg == WM_SHOWWINDOW || msg == WM_DPICHANGED) {
    if (PopupShadow* shadow = ShadowOf(hwnd)) shadow->Update();
  }
  return result;
}

}  // namespace

std::string StylePopupWindow(CefWindowHandle window, uint32_t border_argb, bool dark) {
  HWND hwnd = window;
  if (!hwnd || !IsWindow(hwnd)) return "none";
  std::string applied;
  const DWORD corner = kDwmCornerRound;
  if (SUCCEEDED(DwmSetWindowAttribute(hwnd, kDwmWindowCornerPreference, &corner,
                                      sizeof(corner)))) {
    applied += "round";
  }
  // COLORREF is 0x00BBGGRR.
  const COLORREF border = RGB((border_argb >> 16) & 0xFF, (border_argb >> 8) & 0xFF,
                              border_argb & 0xFF);
  if (SUCCEEDED(DwmSetWindowAttribute(hwnd, kDwmBorderColor, &border, sizeof(border)))) {
    applied += applied.empty() ? "border" : "+border";
  }
  if (!GetPropW(hwnd, kOriginalProcProp)) {
    SetPropW(hwnd, kShadowProp, new PopupShadow(hwnd, dark));
    SetPropW(hwnd, kOriginalProcProp,
             reinterpret_cast<HANDLE>(GetWindowLongPtrW(hwnd, GWLP_WNDPROC)));
    SetWindowLongPtrW(hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&PopupProc));
    ShadowOf(hwnd)->Update();
    applied += applied.empty() ? "shadow" : "+shadow";
  }
  return applied.empty() ? "none" : applied;
}

bool SetPopupWindowOpacity(CefWindowHandle window, double opacity) {
  HWND hwnd = window;
  if (!hwnd || !IsWindow(hwnd)) return false;
  const LONG_PTR ex = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
  if (!(ex & WS_EX_LAYERED)) SetWindowLongPtrW(hwnd, GWL_EXSTYLE, ex | WS_EX_LAYERED);
  const double clamped = opacity < 0 ? 0 : (opacity > 1 ? 1 : opacity);
  if (PopupShadow* shadow = ShadowOf(hwnd)) shadow->SetOpacity(clamped);
  return SetLayeredWindowAttributes(hwnd, 0, static_cast<BYTE>(clamped * 255 + 0.5),
                                    LWA_ALPHA) != FALSE;
}

void ClearPopupWindowOpacity(CefWindowHandle window) {
  HWND hwnd = window;
  if (!hwnd || !IsWindow(hwnd)) return;
  if (PopupShadow* shadow = ShadowOf(hwnd)) shadow->SetOpacity(1);
  const LONG_PTR ex = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
  if (!(ex & WS_EX_LAYERED)) return;
  SetLayeredWindowAttributes(hwnd, 0, 255, LWA_ALPHA);
  SetWindowLongPtrW(hwnd, GWL_EXSTYLE, ex & ~static_cast<LONG_PTR>(WS_EX_LAYERED));
  // A position event, so that Chromium's occlusion tracking looks at the
  // (now opaque) window again.
  SetWindowPos(hwnd, nullptr, 0, 0, 0, 0,
               SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE |
                   SWP_NOOWNERZORDER);
  RedrawWindow(hwnd, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN | RDW_FRAME);
}

double PopupWindowOpacity(CefWindowHandle window) {
  HWND hwnd = window;
  if (!hwnd || !IsWindow(hwnd)) return 0;
  if (!(GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & WS_EX_LAYERED)) return 1;
  BYTE alpha = 255;
  DWORD flags = 0;
  if (!GetLayeredWindowAttributes(hwnd, nullptr, &alpha, &flags) || !(flags & LWA_ALPHA)) {
    return 1;
  }
  return alpha / 255.0;
}

bool SystemPrefersReducedMotion() {
  BOOL animations = TRUE;
  if (!SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &animations, 0)) return false;
  return animations == FALSE;
}

bool CursorScreenPointPx(CefPoint* out) {
  POINT p = {};
  if (!out || !GetCursorPos(&p)) return false;
  *out = CefPoint(p.x, p.y);
  return true;
}

void SetPreciseTimers(bool on) {
  // 1 ms timer ticks only while asked (an animation); the default 15.6 ms ones otherwise.
  static bool active = false;
  if (on == active) return;
  active = on;
  if (on) timeBeginPeriod(1);
  else timeEndPeriod(1);
}

bool PrimaryMouseButtonDown() {
  const int button = GetSystemMetrics(SM_SWAPBUTTON) ? VK_RBUTTON : VK_LBUTTON;
  return (GetAsyncKeyState(button) & 0x8000) != 0;
}

bool IsActiveWindow(CefWindowHandle window) {
  return window && GetActiveWindow() == window;
}

bool CaptureScreenRectToBmp(const CefRect& r, const std::string& path) {
  if (r.width <= 0 || r.height <= 0) return false;
  HDC screen = GetDC(nullptr);
  if (!screen) return false;
  HDC mem = CreateCompatibleDC(screen);
  BITMAPINFO bi = {};
  bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
  bi.bmiHeader.biWidth = r.width;
  bi.bmiHeader.biHeight = -r.height;  // Top-down.
  bi.bmiHeader.biPlanes = 1;
  bi.bmiHeader.biBitCount = 24;
  bi.bmiHeader.biCompression = BI_RGB;
  void* bits = nullptr;
  HBITMAP bmp = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
  bool ok = false;
  if (mem && bmp && bits) {
    HGDIOBJ old = SelectObject(mem, bmp);
    ok = BitBlt(mem, 0, 0, r.width, r.height, screen, r.x, r.y, SRCCOPY | CAPTUREBLT) != FALSE;
    SelectObject(mem, old);
    GdiFlush();
  }
  if (ok) {
    const DWORD stride = ((static_cast<DWORD>(r.width) * 3 + 3) & ~3u);
    const DWORD image = stride * static_cast<DWORD>(r.height);
    BITMAPFILEHEADER fh = {};
    fh.bfType = 0x4D42;  // "BM"
    fh.bfOffBits = sizeof(BITMAPFILEHEADER) + sizeof(BITMAPINFOHEADER);
    fh.bfSize = fh.bfOffBits + image;
    BITMAPINFOHEADER ih = bi.bmiHeader;
    ih.biSizeImage = image;
    FILE* f = _wfopen(Widen(path).c_str(), L"wb");
    ok = f && fwrite(&fh, sizeof(fh), 1, f) == 1 && fwrite(&ih, sizeof(ih), 1, f) == 1 &&
         fwrite(bits, 1, image, f) == image;
    if (f) fclose(f);
  }
  if (bmp) DeleteObject(bmp);
  if (mem) DeleteDC(mem);
  ReleaseDC(nullptr, screen);
  return ok;
}

bool SampleWindowTopRightPixel(CefWindowHandle window, int inset_px, uint32_t* argb) {
  RECT r, root_rect;
  if (!window || !argb || !GetWindowRect(window, &r)) return false;
  if (r.right - r.left <= 2 * inset_px || r.bottom - r.top <= 2 * inset_px) return false;
  // The whole top-level window as DWM composes it (PW_RENDERFULLCONTENT also
  // captures GPU content), so other windows covering it do not matter.
  HWND root = GetAncestor(window, GA_ROOT);
  if (!root || !GetWindowRect(root, &root_rect)) return false;
  const int w = root_rect.right - root_rect.left;
  const int h = root_rect.bottom - root_rect.top;
  const int x = r.right - 1 - inset_px - root_rect.left;
  const int y = r.top + inset_px - root_rect.top;
  if (w <= 0 || h <= 0 || x < 0 || y < 0 || x >= w || y >= h) return false;
  HDC screen = GetDC(nullptr);
  if (!screen) return false;
  HDC mem = CreateCompatibleDC(screen);
  HBITMAP bmp = CreateCompatibleBitmap(screen, w, h);
  bool ok = false;
  COLORREF c = CLR_INVALID;
  if (mem && bmp) {
    HGDIOBJ old = SelectObject(mem, bmp);
    constexpr UINT kRenderFullContent = 0x00000002;  // PW_RENDERFULLCONTENT
    if (PrintWindow(root, mem, kRenderFullContent)) {
      c = GetPixel(mem, x, y);
      ok = c != CLR_INVALID;
    }
    SelectObject(mem, old);
  }
  if (bmp) DeleteObject(bmp);
  if (mem) DeleteDC(mem);
  ReleaseDC(nullptr, screen);
  if (!ok) return false;
  *argb = 0xFF000000u | (static_cast<uint32_t>(GetRValue(c)) << 16) |
          (static_cast<uint32_t>(GetGValue(c)) << 8) | GetBValue(c);
  return true;
}

}  // namespace veyra::platform
