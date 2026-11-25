#include "app/platform/page_test.h"

#include <windows.h>

#include <ole2.h>
#include <shlobj.h>
#include <shobjidl.h>

#include <cstring>
#include <thread>

namespace veyra::platform {
namespace {

std::wstring Wide(const std::string& s) {
  if (s.empty()) return {};
  const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
  std::wstring out(n, L'\0');
  MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), n);
  return out;
}

std::string Utf8(const wchar_t* s) {
  if (!s || !*s) return {};
  const int n = WideCharToMultiByte(CP_UTF8, 0, s, -1, nullptr, 0, nullptr, nullptr);
  std::string out(n > 0 ? n - 1 : 0, '\0');
  if (n > 1) WideCharToMultiByte(CP_UTF8, 0, s, -1, out.data(), n, nullptr, nullptr);
  return out;
}

BOOL CALLBACK CollectWindow(HWND hwnd, LPARAM lp) {
  DWORD pid = 0;
  GetWindowThreadProcessId(hwnd, &pid);
  if (pid != GetCurrentProcessId()) return TRUE;
  OwnWindowInfo info;
  info.handle = hwnd;
  wchar_t buf[256] = {};
  GetClassNameW(hwnd, buf, 256);
  info.class_name = Utf8(buf);
  buf[0] = 0;
  GetWindowTextW(hwnd, buf, 256);
  info.title = Utf8(buf);
  info.visible = IsWindowVisible(hwnd) != FALSE;
  RECT r = {};
  GetWindowRect(hwnd, &r);
  info.bounds = CefRect(r.left, r.top, r.right - r.left, r.bottom - r.top);
  info.owner = GetWindow(hwnd, GW_OWNER);
  reinterpret_cast<std::vector<OwnWindowInfo>*>(lp)->push_back(info);
  return TRUE;
}

// OLE stores the drop target registered with RegisterDragDrop in this
// window property; in the registering apartment it is the object itself.
constexpr wchar_t kDropTargetProp[] = L"OleDropTargetInterface";

struct FindTarget {
  IDropTarget* target = nullptr;
};

BOOL CALLBACK FindDropTarget(HWND hwnd, LPARAM lp) {
  auto* find = reinterpret_cast<FindTarget*>(lp);
  if (HANDLE h = GetPropW(hwnd, kDropTargetProp)) {
    find->target = static_cast<IDropTarget*>(h);
    return FALSE;
  }
  return TRUE;
}

HGLOBAL GlobalCopy(const void* data, size_t bytes) {
  HGLOBAL h = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, bytes);
  if (!h) return nullptr;
  if (void* p = GlobalLock(h)) {
    std::memcpy(p, data, bytes);
    GlobalUnlock(h);
  }
  return h;
}

bool SetGlobal(IDataObject* obj, CLIPFORMAT format, HGLOBAL h) {
  if (!h) return false;
  FORMATETC fe = {format, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
  STGMEDIUM sm = {};
  sm.tymed = TYMED_HGLOBAL;
  sm.hGlobal = h;
  if (FAILED(obj->SetData(&fe, &sm, TRUE))) {
    GlobalFree(h);
    return false;
  }
  return true;
}

IDataObject* BuildDataObject(const DropPayload& payload) {
  IDataObject* obj = nullptr;
  if (FAILED(SHCreateDataObject(nullptr, 0, nullptr, nullptr, IID_PPV_ARGS(&obj))) || !obj) {
    return nullptr;
  }
  bool ok = true;
  if (!payload.files.empty()) {
    // CF_HDROP: DROPFILES header + double-NUL-terminated wide path list.
    std::wstring list;
    for (const std::string& f : payload.files) list += Wide(f) + L'\0';
    list += L'\0';
    std::vector<char> buf(sizeof(DROPFILES) + list.size() * sizeof(wchar_t));
    auto* df = reinterpret_cast<DROPFILES*>(buf.data());
    df->pFiles = sizeof(DROPFILES);
    df->fWide = TRUE;
    std::memcpy(buf.data() + sizeof(DROPFILES), list.data(), list.size() * sizeof(wchar_t));
    ok &= SetGlobal(obj, CF_HDROP, GlobalCopy(buf.data(), buf.size()));
  }
  const std::string text = !payload.text.empty() ? payload.text : payload.url;
  if (!text.empty()) {
    const std::wstring w = Wide(text);
    ok &= SetGlobal(obj, CF_UNICODETEXT, GlobalCopy(w.c_str(), (w.size() + 1) * sizeof(wchar_t)));
  }
  if (!payload.url.empty()) {
    const std::wstring w = Wide(payload.url);
    const CLIPFORMAT url_format = static_cast<CLIPFORMAT>(RegisterClipboardFormatW(CFSTR_INETURLW));
    ok &= SetGlobal(obj, url_format, GlobalCopy(w.c_str(), (w.size() + 1) * sizeof(wchar_t)));
  }
  if (!ok) {
    obj->Release();
    return nullptr;
  }
  return obj;
}

class SimulatedDragWin : public SimulatedDrag {
 public:
  SimulatedDragWin(IDropTarget* target, IDataObject* data, POINTL pt)
      : target_(target), data_(data), pt_(pt) {
    target_->AddRef();
  }
  ~SimulatedDragWin() override {
    if (!done_) Leave();
    target_->Release();
    data_->Release();
  }
  bool Enter() {
    DWORD effect = kAllowed;
    const HRESULT hr = target_->DragEnter(data_, MK_LBUTTON, pt_, &effect);
    return SUCCEEDED(hr);
  }
  bool Over() override {
    DWORD effect = kAllowed;
    if (FAILED(target_->DragOver(MK_LBUTTON, pt_, &effect))) return false;
    return effect != DROPEFFECT_NONE;
  }
  bool Drop() override {
    done_ = true;
    DWORD effect = kAllowed;
    // The button is up when the OS reports the drop.
    if (FAILED(target_->Drop(data_, 0, pt_, &effect))) return false;
    return effect != DROPEFFECT_NONE;
  }
  void Leave() override {
    done_ = true;
    target_->DragLeave();
  }

 private:
  static constexpr DWORD kAllowed = DROPEFFECT_COPY | DROPEFFECT_LINK | DROPEFFECT_MOVE;
  IDropTarget* target_;
  IDataObject* data_;
  POINTL pt_;
  bool done_ = false;
};

}  // namespace

std::vector<OwnWindowInfo> ListOwnTopLevelWindows() {
  std::vector<OwnWindowInfo> out;
  EnumWindows(CollectWindow, reinterpret_cast<LPARAM>(&out));
  return out;
}

// static
std::unique_ptr<SimulatedDrag> SimulatedDrag::Begin(CefWindowHandle root,
                                                    const DropPayload& payload,
                                                    const CefPoint& screen_px) {
  if (!root || !IsWindow(root)) return nullptr;
  FindTarget find;
  if (!FindDropTarget(root, reinterpret_cast<LPARAM>(&find))) {
    // |root| itself has one.
  } else {
    EnumChildWindows(root, FindDropTarget, reinterpret_cast<LPARAM>(&find));
  }
  if (!find.target) return nullptr;
  IDataObject* data = BuildDataObject(payload);
  if (!data) return nullptr;
  auto drag = std::make_unique<SimulatedDragWin>(find.target, data, POINTL{screen_px.x, screen_px.y});
  if (!drag->Enter()) return nullptr;
  return drag;
}

CefPoint ClientToScreenPx(CefWindowHandle window, const CefPoint& client_px) {
  POINT p = {client_px.x, client_px.y};
  if (window) ClientToScreen(window, &p);
  return CefPoint(p.x, p.y);
}

void PostKeyToOwnWindow(CefWindowHandle window, int key) {
  if (!window || !IsWindow(window)) return;
  DWORD pid = 0;
  GetWindowThreadProcessId(window, &pid);
  if (pid != GetCurrentProcessId()) return;  // Never another app's window.
  const UINT scan = MapVirtualKeyW(static_cast<UINT>(key), MAPVK_VK_TO_VSC);
  PostMessageW(window, WM_KEYDOWN, static_cast<WPARAM>(key), 1 | (scan << 16));
  PostMessageW(window, WM_KEYUP, static_cast<WPARAM>(key), 1 | (scan << 16) | (3u << 30));
}

CefRect MonitorRectPx(CefWindowHandle window) {
  MONITORINFO info = {sizeof(info)};
  if (!window || !GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST), &info)) {
    return CefRect();
  }
  const RECT& r = info.rcMonitor;
  return CefRect(r.left, r.top, r.right - r.left, r.bottom - r.top);
}

bool SetOwnWindowMinimized(CefWindowHandle window, bool minimized) {
  if (!window || !IsWindow(window)) return false;
  DWORD pid = 0;
  GetWindowThreadProcessId(window, &pid);
  if (pid != GetCurrentProcessId()) return false;  // Never another app's window.
  // From another thread, like the taskbar or another app: the window's own
  // thread then gets the size messages in the order a real restore sends
  // them (from the window's thread Views saw them in another order and the
  // restore's first layouts at a 0 x 0 client area did not show).
  std::thread([window, minimized] { ShowWindow(window, minimized ? SW_MINIMIZE : SW_RESTORE); })
      .detach();
  return true;
}

std::string ProcessAppUserModelId() {
  PWSTR id = nullptr;
  if (FAILED(GetCurrentProcessExplicitAppUserModelID(&id)) || !id) return {};
  std::string out = Utf8(id);
  CoTaskMemFree(id);
  return out;
}

}  // namespace veyra::platform
