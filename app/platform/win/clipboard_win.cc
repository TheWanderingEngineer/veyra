// Windows clipboard for Veyra Vault and Stash (app/features/vault/clipboard.h): CF_HDROP file lists, images
// ("PNG" registered format first, else CF_DIBV5 / CF_DIB converted to PNG with CefImage), CF_UNICODETEXT.
// Writes go through a hidden message-only window so the clipboard has an owner. UI thread.

#include "app/features/vault/clipboard.h"

#include <windows.h>
#include <shellapi.h>

#include <cstring>

#include "include/cef_image.h"

namespace veyra::vault::clipboard {

namespace {

std::string Utf8(const wchar_t* w, int n) {
  if (n <= 0) return {};
  const int len = WideCharToMultiByte(CP_UTF8, 0, w, n, nullptr, 0, nullptr, nullptr);
  std::string out(static_cast<size_t>(len), '\0');
  WideCharToMultiByte(CP_UTF8, 0, w, n, out.data(), len, nullptr, nullptr);
  return out;
}

std::wstring Wide(const std::string& s) {
  if (s.empty()) return {};
  const int len = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
  std::wstring out(static_cast<size_t>(len), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), len);
  return out;
}

HWND Owner() {
  static HWND hwnd = [] {
    WNDCLASSW wc = {};
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"VeyraVaultClipboard";
    RegisterClassW(&wc);
    return CreateWindowExW(0, wc.lpszClassName, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, wc.hInstance, nullptr);
  }();
  return hwnd;
}

// Opens the clipboard, retrying briefly (another app may hold it for a moment).
bool Open(HWND owner) {
  for (int i = 0; i < 10; ++i) {
    if (OpenClipboard(owner)) return true;
    Sleep(10);
  }
  return false;
}

UINT PngFormat() {
  static const UINT f = RegisterClipboardFormatW(L"PNG");
  return f;
}

// A packed DIB (BITMAPINFOHEADER / V5 + optional masks + pixels) to top-down BGRA for CefImage.
std::vector<uint8_t> DibToPng(const uint8_t* p, size_t size) {
  if (size < sizeof(BITMAPINFOHEADER)) return {};
  BITMAPINFOHEADER h;
  std::memcpy(&h, p, sizeof h);
  const int w = h.biWidth;
  const int ht = h.biHeight < 0 ? -h.biHeight : h.biHeight;
  const bool bottom_up = h.biHeight > 0;
  if (w <= 0 || ht <= 0 || w > 16384 || ht > 16384 || (h.biBitCount != 24 && h.biBitCount != 32)) return {};
  size_t offset = h.biSize;
  if (h.biCompression == BI_BITFIELDS && h.biSize == sizeof(BITMAPINFOHEADER)) offset += 12;
  if (h.biCompression != BI_RGB && h.biCompression != BI_BITFIELDS) return {};
  const size_t stride = ((static_cast<size_t>(w) * h.biBitCount + 31) / 32) * 4;
  if (offset + stride * static_cast<size_t>(ht) > size) return {};
  std::vector<uint8_t> bgra(static_cast<size_t>(w) * ht * 4);
  bool any_alpha = false;
  for (int y = 0; y < ht; ++y) {
    const uint8_t* row = p + offset + stride * static_cast<size_t>(bottom_up ? ht - 1 - y : y);
    uint8_t* out = bgra.data() + static_cast<size_t>(y) * w * 4;
    for (int x = 0; x < w; ++x) {
      const uint8_t* px = row + static_cast<size_t>(x) * (h.biBitCount / 8);
      out[x * 4 + 0] = px[0];
      out[x * 4 + 1] = px[1];
      out[x * 4 + 2] = px[2];
      out[x * 4 + 3] = h.biBitCount == 32 ? px[3] : 255;
      any_alpha = any_alpha || (h.biBitCount == 32 && px[3] != 0);
    }
  }
  if (h.biBitCount == 32 && !any_alpha) {
    for (size_t i = 3; i < bgra.size(); i += 4) bgra[i] = 255;  // DIBs often leave alpha 0: opaque
  }
  CefRefPtr<CefImage> image = CefImage::CreateImage();
  if (!image->AddBitmap(1.0f, w, ht, CEF_COLOR_TYPE_BGRA_8888, CEF_ALPHA_TYPE_POSTMULTIPLIED, bgra.data(),
                        bgra.size())) {
    return {};
  }
  int pw = 0, ph = 0;
  CefRefPtr<CefBinaryValue> png = image->GetAsPNG(1.0f, true, pw, ph);
  if (!png) return {};
  std::vector<uint8_t> out(png->GetSize());
  png->GetData(out.data(), out.size(), 0);
  return out;
}

std::vector<uint8_t> GlobalBytes(HANDLE h) {
  std::vector<uint8_t> out;
  if (!h) return out;
  const SIZE_T size = GlobalSize(h);
  const void* p = GlobalLock(h);
  if (p && size) out.assign(static_cast<const uint8_t*>(p), static_cast<const uint8_t*>(p) + size);
  if (p) GlobalUnlock(h);
  return out;
}

bool SetBytes(UINT format, const void* data, size_t size) {
  HGLOBAL g = GlobalAlloc(GMEM_MOVEABLE, size);
  if (!g) return false;
  void* p = GlobalLock(g);
  std::memcpy(p, data, size);
  GlobalUnlock(g);
  if (!SetClipboardData(format, g)) {
    GlobalFree(g);
    return false;
  }
  return true;
}

}  // namespace

Contents Read() {
  Contents c;
  if (!Open(Owner())) return c;
  if (HANDLE h = GetClipboardData(CF_HDROP)) {
    HDROP drop = static_cast<HDROP>(GlobalLock(h));
    if (drop) {
      const UINT n = DragQueryFileW(drop, 0xFFFFFFFF, nullptr, 0);
      for (UINT i = 0; i < n && i < 10000; ++i) {
        const UINT len = DragQueryFileW(drop, i, nullptr, 0);
        std::wstring path(len + 1, L'\0');
        DragQueryFileW(drop, i, path.data(), len + 1);
        path.resize(len);
        c.files.push_back(Utf8(path.data(), static_cast<int>(path.size())));
      }
      GlobalUnlock(h);
    }
  }
  if (c.files.empty()) {
    if (HANDLE h = GetClipboardData(PngFormat())) c.png = GlobalBytes(h);
    if (c.png.empty()) {
      HANDLE h = GetClipboardData(CF_DIBV5);
      if (!h) h = GetClipboardData(CF_DIB);
      const std::vector<uint8_t> dib = GlobalBytes(h);
      if (!dib.empty()) c.png = DibToPng(dib.data(), dib.size());
    }
  }
  if (c.files.empty() && c.png.empty()) {
    if (HANDLE h = GetClipboardData(CF_UNICODETEXT)) {
      const wchar_t* w = static_cast<const wchar_t*>(GlobalLock(h));
      if (w) {
        const size_t max = GlobalSize(h) / sizeof(wchar_t);
        size_t n = 0;
        while (n < max && w[n]) ++n;
        c.text = Utf8(w, static_cast<int>(n));
        GlobalUnlock(h);
      }
    }
  }
  CloseClipboard();
  return c;
}

bool WriteText(const std::string& utf8) {
  const std::wstring w = Wide(utf8);
  if (!Open(Owner())) return false;
  EmptyClipboard();
  const bool ok = SetBytes(CF_UNICODETEXT, w.c_str(), (w.size() + 1) * sizeof(wchar_t));
  CloseClipboard();
  return ok;
}

bool WriteImage(const std::vector<uint8_t>& png) {
  CefRefPtr<CefImage> image = CefImage::CreateImage();
  if (png.empty() || !image->AddPNG(1.0f, png.data(), png.size())) return false;
  int w = 0, h = 0;
  CefRefPtr<CefBinaryValue> bitmap =
      image->GetAsBitmap(1.0f, CEF_COLOR_TYPE_BGRA_8888, CEF_ALPHA_TYPE_POSTMULTIPLIED, w, h);
  if (!Open(Owner())) return false;
  EmptyClipboard();
  bool ok = SetBytes(PngFormat(), png.data(), png.size());
  if (bitmap && w > 0 && h > 0) {
    // CF_DIB: bottom-up 32-bit BGRA after a BITMAPINFOHEADER.
    const size_t stride = static_cast<size_t>(w) * 4;
    std::vector<uint8_t> dib(sizeof(BITMAPINFOHEADER) + stride * h);
    BITMAPINFOHEADER bh = {};
    bh.biSize = sizeof bh;
    bh.biWidth = w;
    bh.biHeight = h;
    bh.biPlanes = 1;
    bh.biBitCount = 32;
    bh.biCompression = BI_RGB;
    std::memcpy(dib.data(), &bh, sizeof bh);
    std::vector<uint8_t> px(bitmap->GetSize());
    bitmap->GetData(px.data(), px.size(), 0);
    for (int y = 0; y < h && px.size() >= stride * h; ++y) {
      std::memcpy(dib.data() + sizeof bh + stride * (h - 1 - y), px.data() + stride * y, stride);
    }
    ok = SetBytes(CF_DIB, dib.data(), dib.size()) || ok;
  }
  CloseClipboard();
  return ok;
}

}  // namespace veyra::vault::clipboard
