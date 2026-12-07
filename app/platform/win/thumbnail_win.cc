// Page thumbnails on Windows (app/platform/thumbnail.h): PrintWindow with
// PW_RENDERFULLCONTENT asks the compositor (DWM) for the window's current
// content, the DirectComposition surfaces of Chrome-style tabs included (a
// plain BitBlt of the window DC comes out black there). WIC scales (Fant)
// and encodes it as JPEG. Only this process's own window is read.
//
// Covers: TAB-008

#include "app/platform/thumbnail.h"

#include <windows.h>
#include <objbase.h>
#include <objidl.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <cstring>

#pragma comment(lib, "windowscodecs.lib")

#ifndef PW_RENDERFULLCONTENT
#define PW_RENDERFULLCONTENT 0x00000002
#endif

namespace veyra::platform {
namespace {

using Microsoft::WRL::ComPtr;

// COM for WIC on the calling thread (a CEF worker thread has none; the UI
// thread has it already, then this only balances the count).
class ScopedCom {
 public:
  ScopedCom() : hr_(CoInitializeEx(nullptr, COINIT_MULTITHREADED)) {}
  ~ScopedCom() {
    if (SUCCEEDED(hr_)) CoUninitialize();
  }
  ScopedCom(const ScopedCom&) = delete;
  ScopedCom& operator=(const ScopedCom&) = delete;

 private:
  HRESULT hr_;
};

}  // namespace

bool CanCaptureThumbnails() { return true; }

bool CaptureWindowRegion(CefWindowHandle window, const CefRect& region_px, CapturedPixels* out) {
  HWND hwnd = window;
  if (!out || !hwnd || !IsWindow(hwnd) || !IsWindowVisible(hwnd) || IsIconic(hwnd)) return false;
  RECT client = {};
  if (!GetClientRect(hwnd, &client) || client.right <= 0 || client.bottom <= 0) return false;
  const int cw = client.right;
  const int ch = client.bottom;
  const int left = std::max(0, region_px.x);
  const int top = std::max(0, region_px.y);
  const int right = std::min(cw, region_px.x + region_px.width);
  const int bottom = std::min(ch, region_px.y + region_px.height);
  if (right - left < 16 || bottom - top < 16) return false;

  BITMAPINFO info = {};
  info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
  info.bmiHeader.biWidth = cw;
  info.bmiHeader.biHeight = -ch;  // Top-down rows.
  info.bmiHeader.biPlanes = 1;
  info.bmiHeader.biBitCount = 32;
  info.bmiHeader.biCompression = BI_RGB;
  HDC screen = GetDC(nullptr);
  HDC memory = CreateCompatibleDC(screen);
  void* bits = nullptr;
  HBITMAP dib = CreateDIBSection(screen, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
  ReleaseDC(nullptr, screen);
  if (!memory || !dib || !bits) {
    if (dib) DeleteObject(dib);
    if (memory) DeleteDC(memory);
    return false;
  }
  HGDIOBJ old = SelectObject(memory, dib);
  const BOOL printed = PrintWindow(hwnd, memory, PW_CLIENTONLY | PW_RENDERFULLCONTENT);
  GdiFlush();
  if (printed) {
    const int w = right - left;
    const int h = bottom - top;
    out->width = w;
    out->height = h;
    out->bgrx.resize(static_cast<size_t>(w) * h * 4);
    const auto* src = static_cast<const uint8_t*>(bits);
    for (int y = 0; y < h; ++y) {
      std::memcpy(out->bgrx.data() + static_cast<size_t>(y) * w * 4,
                  src + (static_cast<size_t>(top + y) * cw + left) * 4, static_cast<size_t>(w) * 4);
    }
  }
  SelectObject(memory, old);
  DeleteObject(dib);
  DeleteDC(memory);
  return printed != FALSE;
}

void CaptureWindowRegionAsync(CefWindowHandle window, const CefRect& region_px, int, int,
                              CaptureDone done) {
  auto pixels = std::make_shared<CapturedPixels>();
  if (!CaptureWindowRegion(window, region_px, pixels.get())) pixels.reset();
  done(std::move(pixels));
}

std::string EncodeThumbnailJpeg(const CapturedPixels& pixels, int max_width, int max_height,
                                int quality) {
  const int w = pixels.width;
  const int h = pixels.height;
  if (w <= 0 || h <= 0 || max_width <= 0 || max_height <= 0 ||
      pixels.bgrx.size() != static_cast<size_t>(w) * h * 4) {
    return {};
  }
  const double scale =
      std::min({1.0, static_cast<double>(max_width) / w, static_cast<double>(max_height) / h});
  const int out_w = std::max(1, static_cast<int>(std::lround(w * scale)));
  const int out_h = std::max(1, static_cast<int>(std::lround(h * scale)));

  ScopedCom com;
  ComPtr<IWICImagingFactory> factory;
  if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                              IID_PPV_ARGS(&factory)))) {
    return {};
  }
  ComPtr<IWICBitmap> bitmap;
  const UINT stride = static_cast<UINT>(w) * 4;
  if (FAILED(factory->CreateBitmapFromMemory(
          static_cast<UINT>(w), static_cast<UINT>(h), GUID_WICPixelFormat32bppBGR, stride,
          static_cast<UINT>(pixels.bgrx.size()), const_cast<BYTE*>(pixels.bgrx.data()), &bitmap))) {
    return {};
  }
  ComPtr<IWICBitmapScaler> scaler;
  ComPtr<IWICFormatConverter> converter;
  if (FAILED(factory->CreateBitmapScaler(&scaler)) ||
      FAILED(scaler->Initialize(bitmap.Get(), static_cast<UINT>(out_w), static_cast<UINT>(out_h),
                                WICBitmapInterpolationModeFant)) ||
      FAILED(factory->CreateFormatConverter(&converter)) ||
      FAILED(converter->Initialize(scaler.Get(), GUID_WICPixelFormat24bppBGR,
                                   WICBitmapDitherTypeNone, nullptr, 0.0,
                                   WICBitmapPaletteTypeCustom))) {
    return {};
  }
  ComPtr<IStream> stream;
  if (FAILED(CreateStreamOnHGlobal(nullptr, TRUE, &stream))) return {};
  ComPtr<IWICBitmapEncoder> encoder;
  ComPtr<IWICBitmapFrameEncode> frame;
  ComPtr<IPropertyBag2> props;
  if (FAILED(factory->CreateEncoder(GUID_ContainerFormatJpeg, nullptr, &encoder)) ||
      FAILED(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache)) ||
      FAILED(encoder->CreateNewFrame(&frame, &props))) {
    return {};
  }
  PROPBAG2 option = {};
  option.pstrName = const_cast<LPOLESTR>(L"ImageQuality");
  VARIANT value = {};
  value.vt = VT_R4;
  value.fltVal = static_cast<float>(std::clamp(quality, 1, 100)) / 100.0f;
  props->Write(1, &option, &value);
  WICPixelFormatGUID format = GUID_WICPixelFormat24bppBGR;
  if (FAILED(frame->Initialize(props.Get())) ||
      FAILED(frame->SetSize(static_cast<UINT>(out_w), static_cast<UINT>(out_h))) ||
      FAILED(frame->SetPixelFormat(&format)) || FAILED(frame->WriteSource(converter.Get(), nullptr)) ||
      FAILED(frame->Commit()) || FAILED(encoder->Commit())) {
    return {};
  }
  STATSTG stat = {};
  HGLOBAL global = nullptr;
  if (FAILED(stream->Stat(&stat, STATFLAG_NONAME)) ||
      FAILED(GetHGlobalFromStream(stream.Get(), &global))) {
    return {};
  }
  const size_t size = static_cast<size_t>(stat.cbSize.QuadPart);
  const void* data = GlobalLock(global);
  if (!data) return {};
  std::string out(static_cast<const char*>(data), size);
  GlobalUnlock(global);
  return out;
}

}  // namespace veyra::platform
