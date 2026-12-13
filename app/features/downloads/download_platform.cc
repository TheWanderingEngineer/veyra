#include "app/features/downloads/download_platform.h"

#include <filesystem>
#include <fstream>
#include <iterator>
#include <thread>
#include <vector>

#include "app/services/util/utf8_path.h"

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#else
#include <spawn.h>
#include <sys/wait.h>
#include <sys/xattr.h>
#include <cstdlib>
extern char** environ;
#endif

namespace veyra::downloads::platform {

#if defined(_WIN32)

namespace {

std::filesystem::path ToPath(const std::string& utf8) {
  return veyra::PathFromUtf8(utf8);
}

std::wstring Wide(const std::string& utf8) {
  if (utf8.empty()) return {};
  const int n = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
  std::wstring out(static_cast<size_t>(n), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), out.data(), n);
  return out;
}

std::string Utf8(const wchar_t* wide) {
  if (!wide || !*wide) return {};
  const int n = WideCharToMultiByte(CP_UTF8, 0, wide, -1, nullptr, 0, nullptr, nullptr);
  std::string out(static_cast<size_t>(n > 0 ? n - 1 : 0), '\0');
  if (n > 1) WideCharToMultiByte(CP_UTF8, 0, wide, -1, out.data(), n, nullptr, nullptr);
  return out;
}

// Backslashes only: the shell does not accept forward slashes everywhere.
std::wstring NativePath(const std::string& utf8) {
  std::wstring w = Wide(utf8);
  for (wchar_t& c : w) {
    if (c == L'/') c = L'\\';
  }
  return w;
}

// Runs |fn| on a fresh thread with COM initialized (the shell APIs need it and
// may block, e.g. on a slow network share).
template <typename Fn>
bool RunShellTask(Fn fn) {
  std::thread([fn = std::move(fn)]() mutable {
    const HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    fn();
    if (SUCCEEDED(hr)) CoUninitialize();
  }).detach();
  return true;
}

ITaskbarList3* g_taskbar = nullptr;
bool g_taskbar_failed = false;

ITaskbarList3* Taskbar() {
  if (g_taskbar || g_taskbar_failed) return g_taskbar;
  ITaskbarList3* list = nullptr;
  if (FAILED(CoCreateInstance(CLSID_TaskbarList, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&list))) ||
      FAILED(list->HrInit())) {
    if (list) list->Release();
    g_taskbar_failed = true;
    return nullptr;
  }
  g_taskbar = list;
  return g_taskbar;
}

}  // namespace

std::string DefaultDownloadsDir() {
  PWSTR raw = nullptr;
  std::string out;
  if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Downloads, KF_FLAG_DEFAULT, nullptr, &raw))) {
    out = Utf8(raw);
  }
  if (raw) CoTaskMemFree(raw);
  return out;
}

bool OpenFile(const std::string& path) {
  const std::wstring file = NativePath(path);
  const std::wstring dir = ToPath(path).parent_path().wstring();
  return RunShellTask([file, dir] {
    // Windows applies Mark-of-the-Web checks (SmartScreen, Protected View) here.
    ShellExecuteW(nullptr, L"open", file.c_str(), nullptr, dir.empty() ? nullptr : dir.c_str(),
                  SW_SHOWNORMAL);
  });
}

bool ShowInFolder(const std::string& path) {
  const std::wstring file = NativePath(path);
  std::error_code ec;
  const bool is_dir = std::filesystem::is_directory(ToPath(path), ec);
  return RunShellTask([file, is_dir] {
    if (is_dir) {
      ShellExecuteW(nullptr, L"open", file.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
      return;
    }
    if (PIDLIST_ABSOLUTE pidl = ILCreateFromPathW(file.c_str())) {
      const HRESULT hr = SHOpenFolderAndSelectItems(pidl, 0, nullptr, 0);
      ILFree(pidl);
      if (SUCCEEDED(hr)) return;
    }
    const std::wstring args = L"/select,\"" + file + L"\"";
    ShellExecuteW(nullptr, L"open", L"explorer.exe", args.c_str(), nullptr, SW_SHOWNORMAL);
  });
}

std::string ReadZoneIdentifier(const std::string& path) {
  std::ifstream in(NativePath(path) + L":Zone.Identifier", std::ios::binary);
  if (!in) return {};
  return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

bool HasSourceMark(const std::string& path) { return !ReadZoneIdentifier(path).empty(); }

ZoneResult EnsureZoneIdentifier(const std::string& path, const std::string& contents,
                                bool strip_urls) {
  const std::wstring stream = NativePath(path) + L":Zone.Identifier";
  if (GetFileAttributesW(stream.c_str()) != INVALID_FILE_ATTRIBUTES) {
    if (!strip_urls) return ZoneResult::kAlreadyPresent;
    const std::string existing = ReadZoneIdentifier(path);
    const bool has_urls = existing.find("ReferrerUrl=") != std::string::npos ||
                          existing.find("HostUrl=http") != std::string::npos;
    // Never weaken a stricter zone (4 = Restricted sites).
    if (!has_urls || existing.find("ZoneId=4") != std::string::npos) return ZoneResult::kAlreadyPresent;
  }
  HANDLE h = CreateFileW(stream.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL,
                         nullptr);
  if (h == INVALID_HANDLE_VALUE) return ZoneResult::kFailed;
  DWORD written = 0;
  const BOOL ok = WriteFile(h, contents.data(), static_cast<DWORD>(contents.size()), &written, nullptr);
  CloseHandle(h);
  return ok && written == contents.size() ? ZoneResult::kWritten : ZoneResult::kFailed;
}

void* RootWindowOf(void* child) {
  if (!child) return nullptr;
  HWND root = GetAncestor(static_cast<HWND>(child), GA_ROOT);
  return root ? root : child;
}

void SetTaskbarProgress(void* root_window, TaskbarState state, int64_t done, int64_t total) {
  HWND hwnd = static_cast<HWND>(root_window);
  if (!hwnd || !IsWindow(hwnd)) return;
  ITaskbarList3* list = Taskbar();
  if (!list) return;
  switch (state) {
    case TaskbarState::kNone:
      list->SetProgressState(hwnd, TBPF_NOPROGRESS);
      return;
    case TaskbarState::kIndeterminate:
      list->SetProgressState(hwnd, TBPF_INDETERMINATE);
      return;
    case TaskbarState::kNormal:
    case TaskbarState::kPaused:
      list->SetProgressState(hwnd, state == TaskbarState::kPaused ? TBPF_PAUSED : TBPF_NORMAL);
      if (total > 0) {
        list->SetProgressValue(hwnd, static_cast<ULONGLONG>(done < 0 ? 0 : done),
                               static_cast<ULONGLONG>(total));
      }
      return;
  }
}

void ShutdownTaskbar() {
  if (g_taskbar) g_taskbar->Release();
  g_taskbar = nullptr;
}

#else  // !_WIN32

namespace {

bool SpawnOpen(const std::string& flag, const std::string& path) {
  pid_t pid = 0;
  std::string open = "/usr/bin/open";
  std::vector<char*> argv;
  argv.push_back(open.data());
  std::string f = flag;
  if (!f.empty()) argv.push_back(f.data());
  std::string p = path;
  argv.push_back(p.data());
  argv.push_back(nullptr);
  if (posix_spawn(&pid, open.c_str(), nullptr, nullptr, argv.data(), environ) != 0) return false;
  std::thread([pid] {
    int status = 0;
    waitpid(pid, &status, 0);
  }).detach();
  return true;
}

}  // namespace

std::string DefaultDownloadsDir() {
  const char* home = std::getenv("HOME");
  return home && *home ? std::string(home) + "/Downloads" : std::string();
}

bool OpenFile(const std::string& path) { return SpawnOpen("", path); }
bool ShowInFolder(const std::string& path) { return SpawnOpen("-R", path); }

std::string ReadZoneIdentifier(const std::string&) { return {}; }
#if defined(__APPLE__)
bool HasSourceMark(const std::string& path) {
  return getxattr(path.c_str(), "com.apple.quarantine", nullptr, 0, 0, XATTR_NOFOLLOW) >= 0;
}
#else
bool HasSourceMark(const std::string&) { return false; }
#endif
ZoneResult EnsureZoneIdentifier(const std::string&, const std::string&, bool) {
  return ZoneResult::kUnsupported;
}
void* RootWindowOf(void* child) { return child; }
void SetTaskbarProgress(void*, TaskbarState, int64_t, int64_t) {}
void ShutdownTaskbar() {}

#endif

}  // namespace veyra::downloads::platform
