// Windows system clipboard for the universal clipboard and the clipboard command warning (clip_platform.h).

#if defined(_WIN32)

#include "app/features/clipshare/clip_platform.h"

#include <windows.h>

#include <deque>
#include <utility>

#include "app/features/clipshare/clip_watchers.h"
#include "app/features/vault/clipboard.h"

namespace veyra::clipshare::platform {

namespace {

std::deque<uint64_t>& SelfSeqs() {
  static std::deque<uint64_t> seqs;
  return seqs;
}

HWND g_window = nullptr;

bool Available(const wchar_t* name) {
  const UINT format = RegisterClipboardFormatW(name);
  return format && IsClipboardFormatAvailable(format);
}

Source SourceOf(uint64_t seq) {
  for (uint64_t s : SelfSeqs()) {
    if (s == seq) return Source::kSelf;
  }
  // Password managers (and Veyra's own password copies) keep their copies out of clipboard history and monitors.
  if (Available(L"ExcludeClipboardContentFromMonitorProcessing") || Available(L"Clipboard Viewer Ignore") ||
      Available(L"CanIncludeInClipboardHistory")) {
    return Source::kConcealed;
  }
  HWND owner = GetClipboardOwner();
  DWORD pid = 0;
  if (owner) GetWindowThreadProcessId(owner, &pid);
  return pid && pid == GetCurrentProcessId() ? Source::kVeyra : Source::kOtherApp;
}

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
  if (msg == WM_CLIPBOARDUPDATE) {
    Change change;
    change.seq = GetClipboardSequenceNumber();
    change.source = SourceOf(change.seq);
    internal::Watchers().Notify(change);
    return 0;
  }
  return DefWindowProcW(hwnd, msg, wp, lp);
}

void RememberSelf(uint64_t seq) {
  if (!seq) return;
  SelfSeqs().push_back(seq);
  while (SelfSeqs().size() > 8) SelfSeqs().pop_front();
}

void StartOsWatch() {
  if (g_window) return;
  WNDCLASSW wc = {};
  wc.lpfnWndProc = WndProc;
  wc.hInstance = GetModuleHandleW(nullptr);
  wc.lpszClassName = L"VeyraClipShareWatch";
  RegisterClassW(&wc);
  g_window = CreateWindowExW(0, wc.lpszClassName, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, wc.hInstance, nullptr);
  if (g_window && !AddClipboardFormatListener(g_window)) {
    DestroyWindow(g_window);
    g_window = nullptr;
  }
}

void StopOsWatch() {
  if (!g_window) return;
  RemoveClipboardFormatListener(g_window);
  DestroyWindow(g_window);
  g_window = nullptr;
}

// Opens the clipboard for this module's own window (the watch window, or none), retrying briefly: another app may
// hold it for a moment.
bool OpenForUs() {
  for (int i = 0; i < 10; ++i) {
    if (OpenClipboard(g_window)) return true;
    Sleep(10);
  }
  return false;
}

}  // namespace

int AddWatcher(Watcher on_change) {
  const int id = internal::Watchers().Add(std::move(on_change));
  StartOsWatch();
  return id;
}

void RemoveWatcher(int id) {
  internal::Watchers().Remove(id);
  if (internal::Watchers().empty()) StopOsWatch();
}

bool Watching() { return g_window != nullptr; }

uint64_t CurrentSeq() { return GetClipboardSequenceNumber(); }

Content Read() {
  vault::clipboard::Contents c = vault::clipboard::Read();
  Content out;
  if (!c.files.empty()) return out;  // file lists are not shared
  out.png = std::move(c.png);
  if (out.png.empty()) out.text = std::move(c.text);
  return out;
}

std::string ReadText() {
  std::string out;
  if (!IsClipboardFormatAvailable(CF_UNICODETEXT) || !OpenForUs()) return out;
  if (HANDLE h = GetClipboardData(CF_UNICODETEXT)) {
    const SIZE_T bytes = GlobalSize(h);
    if (const auto* w = static_cast<const wchar_t*>(GlobalLock(h))) {
      size_t n = 0;
      const size_t max = bytes / sizeof(wchar_t);
      while (n < max && w[n]) ++n;
      if (n) {
        const int len = WideCharToMultiByte(CP_UTF8, 0, w, static_cast<int>(n), nullptr, 0, nullptr, nullptr);
        out.resize(static_cast<size_t>(len > 0 ? len : 0));
        if (len > 0) WideCharToMultiByte(CP_UTF8, 0, w, static_cast<int>(n), out.data(), len, nullptr, nullptr);
      }
      GlobalUnlock(h);
    }
  }
  CloseClipboard();
  return out;
}

uint64_t WriteText(const std::string& utf8) {
  if (!vault::clipboard::WriteText(utf8)) return 0;
  const uint64_t seq = GetClipboardSequenceNumber();
  RememberSelf(seq);
  return seq;
}

uint64_t WriteImage(const std::vector<uint8_t>& png) {
  if (!vault::clipboard::WriteImage(png)) return 0;
  const uint64_t seq = GetClipboardSequenceNumber();
  RememberSelf(seq);
  return seq;
}

uint64_t Clear() {
  if (!OpenForUs()) return 0;
  const bool ok = EmptyClipboard();
  CloseClipboard();
  if (!ok) return 0;
  const uint64_t seq = GetClipboardSequenceNumber();
  RememberSelf(seq);
  return seq;
}

const char* PlatformName() { return "windows"; }

}  // namespace veyra::clipshare::platform

#endif  // _WIN32
