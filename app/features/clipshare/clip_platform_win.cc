// Windows system clipboard for the universal clipboard (clip_platform.h).

#if defined(_WIN32)

#include "app/features/clipshare/clip_platform.h"

#include <windows.h>

#include <deque>
#include <utility>

#include "app/features/vault/clipboard.h"

namespace veyra::clipshare::platform {

namespace {

std::function<void(const Change&)>& Callback() {
  static std::function<void(const Change&)> cb;
  return cb;
}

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
    if (Callback()) {
      auto cb = Callback();  // the callback may stop watching
      cb(change);
    }
    return 0;
  }
  return DefWindowProcW(hwnd, msg, wp, lp);
}

void RememberSelf(uint64_t seq) {
  if (!seq) return;
  SelfSeqs().push_back(seq);
  while (SelfSeqs().size() > 8) SelfSeqs().pop_front();
}

}  // namespace

void StartWatching(std::function<void(const Change&)> on_change) {
  Callback() = std::move(on_change);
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

void StopWatching() {
  Callback() = nullptr;
  if (!g_window) return;
  RemoveClipboardFormatListener(g_window);
  DestroyWindow(g_window);
  g_window = nullptr;
}

uint64_t CurrentSeq() { return GetClipboardSequenceNumber(); }

Content Read() {
  vault::clipboard::Contents c = vault::clipboard::Read();
  Content out;
  if (!c.files.empty()) return out;  // file lists are not shared
  out.png = std::move(c.png);
  if (out.png.empty()) out.text = std::move(c.text);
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

const char* PlatformName() { return "windows"; }

}  // namespace veyra::clipshare::platform

#endif  // _WIN32
