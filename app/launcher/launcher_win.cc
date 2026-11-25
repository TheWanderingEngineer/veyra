// Launcher entry point and the "apply on restart" / rollback flow (UPD-001,
// UPD-004). The decisions are app/services/update/install_state.cc
// (DecideLaunch, unit tested); this file does the I/O around them.

#include "app/launcher/launcher.h"

#include <windows.h>

#include <shellapi.h>
#include <shlobj.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <optional>
#include <set>
#include <string_view>
#include <system_error>

#include "app/platform/update_platform.h"
#include "app/services/update/install_state.h"
#include "app/services/update/package.h"
#include "app/services/update/version.h"
#include "app/services/update/win_args.h"
#include "app/services/util/utf8_path.h"
#include "veyra_build_config.h"

namespace veyra::launcher {
namespace {

namespace fs = std::filesystem;

constexpr uintmax_t kMaxLogBytes = 256 * 1024;

std::string KnownFolder(REFKNOWNFOLDERID id) {
  PWSTR path = nullptr;
  if (FAILED(SHGetKnownFolderPath(id, KF_FLAG_CREATE, nullptr, &path))) return {};
  std::string out = Utf8(path);
  CoTaskMemFree(path);
  return out;
}

bool WaitForProcessExit(int pid, DWORD timeout_ms) {
  HANDLE h = OpenProcess(SYNCHRONIZE, FALSE, static_cast<DWORD>(pid));
  if (!h) return true;  // Already gone.
  const DWORD r = WaitForSingleObject(h, timeout_ms);
  CloseHandle(h);
  return r == WAIT_OBJECT_0;
}

// Removes version folders (and their health marks) that are no longer
// needed: everything but |keep|. Only called while no browser of this
// install runs, before the next one starts.
void CleanUp(const std::string& root, const std::vector<std::string>& keep) {
  const std::set<std::string> kept(keep.begin(), keep.end());
  std::error_code ec;
  const fs::path app = veyra::PathFromUtf8(root) / update::kAppDir;
  for (fs::directory_iterator it(app, ec), end; !ec && it != end; it.increment(ec)) {
    const std::string name = update::Utf8Path(it->path().filename());
    if (kept.count(name)) continue;
    std::error_code rm;
    fs::remove_all(it->path(), rm);
    Log(root, "removed app\\" + name + (rm ? " (incomplete: " + rm.message() + ")" : ""));
  }
  const fs::path health = veyra::PathFromUtf8(root) / update::kHealthDir;
  for (fs::directory_iterator it(health, ec), end; !ec && it != end; it.increment(ec)) {
    if (!kept.count(update::Utf8Path(it->path().filename()))) {
      std::error_code rm;
      fs::remove(it->path(), rm);
    }
  }
  // Leftover download of a browser that is gone (no resume across runs).
  std::error_code rm;
  fs::remove_all(veyra::PathFromUtf8(root) / update::kStagingDir, rm);
}

// Starts the browser like platform::LaunchDetached, plus " --single-argument
// <raw>" at the end when the launcher itself got one: Chromium takes the rest
// of its command line verbatim as one URL or path, so it must not be quoted.
bool LaunchBrowser(const std::string& exe, const std::vector<std::string>& args,
                   const std::wstring& single_argument, const std::string& working_dir) {
  if (single_argument.empty()) return platform::LaunchDetached(exe, args, working_dir);
  std::wstring cmd = Wide(update::BuildWindowsCommandLine(exe, args)) + L" --single-argument " +
                     single_argument;
  const std::wstring wexe = Wide(exe);
  const std::wstring wdir = Wide(working_dir);
  STARTUPINFOW si = {};
  si.cb = sizeof(si);
  PROCESS_INFORMATION pi = {};
  if (!CreateProcessW(wexe.c_str(), cmd.data(), nullptr, nullptr, FALSE,
                      CREATE_NO_WINDOW | CREATE_NEW_PROCESS_GROUP, nullptr,
                      wdir.empty() ? nullptr : wdir.c_str(), &si, &pi)) {
    return false;
  }
  CloseHandle(pi.hThread);
  CloseHandle(pi.hProcess);
  return true;
}

}  // namespace

std::wstring Wide(const std::string& s) {
  if (s.empty()) return {};
  const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
  std::wstring out(static_cast<size_t>(n), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), n);
  return out;
}

std::string Utf8(const std::wstring& w) {
  if (w.empty()) return {};
  const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0,
                                    nullptr, nullptr);
  std::string out(static_cast<size_t>(n), '\0');
  WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), out.data(), n, nullptr,
                      nullptr);
  return out;
}

void Log(const std::string& root, const std::string& line) {
  if (root.empty()) return;
  std::error_code ec;
  const fs::path log = veyra::PathFromUtf8(root) / "launcher.log";
  if (fs::exists(log, ec) && fs::file_size(log, ec) > kMaxLogBytes) {
    fs::path old = log;
    old += ".old";
    fs::rename(log, old, ec);
  }
  FILE* f = _wfopen(log.c_str(), L"ab");
  if (!f) return;
  const std::time_t now = std::time(nullptr);
  std::tm tm = {};
  gmtime_s(&tm, &now);
  char stamp[32];
  std::strftime(stamp, sizeof(stamp), "%Y-%m-%dT%H:%M:%SZ", &tm);
  std::fprintf(f, "%s [%lu] %s\r\n", stamp, GetCurrentProcessId(), line.c_str());
  std::fclose(f);
}

void ShowMessage(bool quiet, const std::string& text, bool error) {
  if (quiet) return;
  MessageBoxW(nullptr, Wide(text).c_str(), L"Veyra",
              MB_OK | (error ? MB_ICONERROR : MB_ICONINFORMATION));
}

std::string DefaultInstallRoot() {
  const std::string programs = KnownFolder(FOLDERID_UserProgramFiles);
  return programs.empty() ? std::string() : programs + "\\Veyra";
}

std::string DefaultUserDataRoot() {
  // Same as app/platform/win/paths_win.cc (the browser's default).
  const std::string local = KnownFolder(FOLDERID_LocalAppData);
  return local.empty() ? std::string() : local + "\\Veyra\\User Data";
}

std::string DefaultShortcutDir() { return KnownFolder(FOLDERID_Programs); }

std::vector<update::PublicKey> TrustedKeys(const std::vector<std::string>& args) {
  static const char* const kEmbedded[] = VEYRA_UPDATE_PUBLIC_KEYS;
  std::vector<update::PublicKey> keys = update::ParseTrustedKeys(kEmbedded);
#if VEYRA_UPDATE_TEST_HOOKS
  // Development builds only (the define is OFF in release presets): lets the
  // end-to-end test sign with a key generated at test time.
  const std::string file = update::SwitchValue(args, "veyra-update-test-key");
  std::string text;
  if (!file.empty() && update::ReadSmallFile(file, &text, 4096)) {
    for (const update::PublicKey& k : update::ParsePublicKeyFile(text)) keys.push_back(k);
  }
#else
  (void)args;
#endif
  return keys;
}

int RunLauncher(const std::string& root, const std::vector<std::string>& args,
                const std::wstring& single_argument) {
  const bool quiet = update::HasSwitch(args, "veyra-launcher-quiet");
  const fs::path rootp = veyra::PathFromUtf8(root);
  std::error_code ec;
  const std::string mutex = update::InstanceMutexName(root);

  // "Restart to update": wait until the old browser process is gone.
  const std::string pid = update::SwitchValue(args, "veyra-relaunch-after");
  if (!pid.empty()) {
    const int n = std::atoi(pid.c_str());
    if (n > 0 && !WaitForProcessExit(n, 120 * 1000)) {
      Log(root, "browser " + pid + " did not exit within 120 s");
    } else {
      Log(root, "relaunch after browser " + pid + " exited");
    }
    // Its mutex goes away with the process; allow a moment for the OS.
    for (int i = 0; i < 50 && platform::IsNamedMutexHeld(mutex); ++i) Sleep(100);
  }

  std::string text;
  if (!update::ReadSmallFile(update::Utf8Path(rootp / update::kInstallStateFile), &text)) {
    Log(root, "no install.state: not an installed copy");
    ShowMessage(quiet, "Veyra is not installed correctly. Please run the Veyra installer again.",
                true);
    return 2;
  }
  update::LaunchInputs in;
  in.state = update::ParseInstallState(text);
  std::string pending_text;
  if (update::ReadSmallFile(update::Utf8Path(rootp / update::kPendingFile), &pending_text, 1024)) {
    in.pending = update::ParsePending(pending_text);
    if (!in.pending) in.pending = std::string("invalid");  // Consumed and ignored.
  }
  in.browser_running = platform::IsNamedMutexHeld(mutex);
  in.is_complete = [&](const std::string& v) {
    return update::IsVersion(v) &&
           update::IsCompleteVersionDir(update::Utf8Path(rootp / update::kAppDir / v), v);
  };
  in.is_healthy = [&](const std::string& v) {
    return update::IsVersion(v) && fs::exists(rootp / update::kHealthDir / v, ec);
  };

  const update::LaunchDecision d = update::DecideLaunch(in);
  for (const std::string& line : d.log) Log(root, line);
  if (d.state_changed &&
      !update::WriteFileAtomically(update::Utf8Path(rootp / update::kInstallStateFile),
                                   update::SerializeInstallState(d.state))) {
    Log(root, "cannot write install.state");
  }
  if (d.consume_pending) fs::remove(rootp / update::kPendingFile, ec);
  if (d.launch.empty()) {
    Log(root, "nothing runnable in app\\");
    ShowMessage(quiet, "Veyra cannot start because its files are damaged. Please run the Veyra "
                       "installer again; your data is kept.",
                true);
    return 3;
  }
  if (!in.browser_running) CleanUp(root, d.keep);

  const fs::path dir = rootp / update::kAppDir / d.launch;
  std::vector<std::string> forward =
      update::WithoutSwitches(args, {"veyra-relaunch-after", "veyra-launcher-quiet"});
  // The browser starts in its version folder: a file named relative to the
  // folder the launcher was started in gets its absolute path (ONB-003).
  for (std::string& a : forward) {
    if (a.empty() || a[0] == '-') continue;
    const fs::path p = veyra::PathFromUtf8(a);
    if (p.is_relative() && fs::exists(p, ec)) a = update::Utf8Path(fs::absolute(p, ec));
  }
  if (!LaunchBrowser(update::Utf8Path(dir / "veyra.exe"), forward, single_argument,
                     update::Utf8Path(dir))) {
    Log(root, "cannot start app\\" + d.launch + "\\veyra.exe (error " +
                  std::to_string(GetLastError()) + ")");
    ShowMessage(quiet, "Veyra could not be started.", true);
    return 4;
  }
  Log(root, "started " + d.launch + (in.browser_running ? " (another instance is running)" : "") +
                (d.state.trial.empty() ? ""
                                       : " (trial launch " + std::to_string(d.state.trial_launches) +
                                             " of " + std::to_string(update::kMaxTrialLaunches) + ")"));
  return 0;
}

}  // namespace veyra::launcher

namespace {

// The arguments, and what follows "--single-argument" (Default Apps open
// command, shell::OpenCommand): like Chromium, that rest of the command line
// is one argument taken verbatim, never parsed for switches, so a link can
// never turn into --uninstall or a browser switch.
std::vector<std::string> Arguments(std::wstring* single_argument) {
  std::wstring line = GetCommandLineW();
  constexpr std::wstring_view kSingle = L" --single-argument";
  const size_t pos = line.find(kSingle);
  if (pos != std::wstring::npos &&
      (pos + kSingle.size() == line.size() || line[pos + kSingle.size()] == L' ')) {
    if (pos + kSingle.size() + 1 < line.size()) *single_argument = line.substr(pos + kSingle.size() + 1);
    line.resize(pos);
  }
  int argc = 0;
  LPWSTR* argv = CommandLineToArgvW(line.c_str(), &argc);
  std::vector<std::string> out;
  for (int i = 1; argv && i < argc; ++i) out.push_back(veyra::launcher::Utf8(argv[i]));
  if (argv) LocalFree(argv);
  return out;
}

// The installer trailer, if this executable carries a package.
std::optional<veyra::update::SetupTrailer> ReadTrailer(const std::string& self) {
  namespace fs = std::filesystem;
  std::error_code ec;
  const uint64_t size = fs::file_size(veyra::PathFromUtf8(self), ec);
  if (ec || size < veyra::update::kTrailerSize) return std::nullopt;
  FILE* f = _wfopen(veyra::PathFromUtf8(self).c_str(), L"rb");
  if (!f) return std::nullopt;
  std::string tail(veyra::update::kTrailerSize, '\0');
  const bool ok = _fseeki64(f, -static_cast<int64_t>(veyra::update::kTrailerSize), SEEK_END) == 0 &&
                  std::fread(tail.data(), 1, tail.size(), f) == tail.size();
  std::fclose(f);
  if (!ok) return std::nullopt;
  return veyra::update::ParseTrailer(tail, size);
}

}  // namespace

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
  using namespace veyra;
  std::wstring single_argument;
  const std::vector<std::string> args = Arguments(&single_argument);
  const std::string self = platform::ExecutablePath();
  if (update::HasSwitch(args, "veyra-uninstall-stage2")) {
    return launcher::RunUninstallStage2(self, args);
  }
  if (update::HasSwitch(args, "uninstall")) return launcher::RunUninstall(self, args);
  if (const auto trailer = ReadTrailer(self)) return launcher::RunInstaller(self, *trailer, args);
  // SES-010 / PRIV-001: Crashpad (inside the browser's chrome_elf.dll) reads an
  // upload URL from these before any Veyra code runs; the installed browser is
  // always started from here, so it never inherits one (THREAT_MODEL R14).
  SetEnvironmentVariableW(L"CEF_CRASH_REPORTER_SERVER_URL", nullptr);
  SetEnvironmentVariableW(L"CHROME_CRASHPAD_SERVER_URL", nullptr);
  const std::string root = update::Utf8Path(veyra::PathFromUtf8(self).parent_path());
  return launcher::RunLauncher(root, args, single_argument);
}
