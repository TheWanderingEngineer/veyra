// Per-user installer and uninstaller (PLT-006, OSW-009, UPD-002, UPD-009).
// No admin rights: everything goes under %LOCALAPPDATA%\Programs\Veyra, the
// per-user Start menu and HKCU. Uninstall keeps the user data
// (%LOCALAPPDATA%\Veyra\User Data) unless asked to delete it.

#include "app/launcher/launcher.h"

#include <windows.h>

#include <objbase.h>
#include <shlobj.h>
#include <shobjidl.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <system_error>
#include <vector>

#include "app/platform/shell_integration.h"
#include "app/platform/update_platform.h"
#include "app/services/shell/shell_registration.h"
#include "app/services/update/install_state.h"
#include "app/services/update/manifest.h"
#include "app/services/update/package.h"
#include "app/services/update/sha256.h"
#include "app/services/update/version.h"
#include "app/services/update/win_args.h"
#include "app/services/util/utf8_path.h"

namespace veyra::launcher {
namespace {

namespace fs = std::filesystem;

constexpr char kShortcutName[] = "Veyra.lnk";

bool Quiet(const std::vector<std::string>& args) {
  return update::HasSwitch(args, "quiet") || update::HasSwitch(args, "veyra-launcher-quiet");
}

std::string OrDefault(const std::vector<std::string>& args, const char* name,
                      const std::string& fallback) {
  const std::string v = update::SwitchValue(args, name);
  return v.empty() ? fallback : v;
}

// SHA-256 of |size| bytes of |path| starting at |offset|.
bool HashRange(const std::string& path, uint64_t offset, uint64_t size, std::string* hex) {
  FILE* f = _wfopen(veyra::PathFromUtf8(path).c_str(), L"rb");
  if (!f) return false;
  if (_fseeki64(f, static_cast<int64_t>(offset), SEEK_SET) != 0) {
    std::fclose(f);
    return false;
  }
  update::Sha256 h;
  std::vector<char> buf(1 << 20);
  uint64_t left = size;
  while (left > 0) {
    const size_t want = static_cast<size_t>(std::min<uint64_t>(left, buf.size()));
    const size_t n = std::fread(buf.data(), 1, want, f);
    if (n == 0) break;
    h.Update(buf.data(), n);
    left -= n;
  }
  std::fclose(f);
  if (left != 0) return false;
  *hex = update::ToHex(h.Final());
  return true;
}

// Copies the first |size| bytes of |src| (the launcher part of the setup
// executable) to |dst| via a temporary file.
bool CopyPrefix(const std::string& src, uint64_t size, const std::string& dst) {
  FILE* in = _wfopen(veyra::PathFromUtf8(src).c_str(), L"rb");
  if (!in) return false;
  const fs::path tmp = veyra::PathFromUtf8(dst + ".new");
  FILE* out = _wfopen(tmp.c_str(), L"wb");
  if (!out) {
    std::fclose(in);
    return false;
  }
  std::vector<char> buf(1 << 16);
  uint64_t left = size;
  bool ok = true;
  while (ok && left > 0) {
    const size_t want = static_cast<size_t>(std::min<uint64_t>(left, buf.size()));
    const size_t n = std::fread(buf.data(), 1, want, in);
    ok = n == want && std::fwrite(buf.data(), 1, n, out) == n;
    left -= n;
  }
  std::fclose(in);
  ok = std::fclose(out) == 0 && ok;
  std::error_code ec;
  // The old launcher may be starting up this very moment: retry briefly.
  for (int i = 0; ok && i < 20; ++i) {
    fs::rename(tmp, veyra::PathFromUtf8(dst), ec);
    if (!ec) return true;
    Sleep(250);
  }
  fs::remove(tmp, ec);
  return false;
}

bool CreateShortcut(const std::string& lnk, const std::string& target, const std::string& dir) {
  const HRESULT init = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
  bool ok = false;
  IShellLinkW* link = nullptr;
  if (SUCCEEDED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER,
                                 IID_PPV_ARGS(&link)))) {
    link->SetPath(Wide(target).c_str());
    link->SetWorkingDirectory(Wide(dir).c_str());
    link->SetDescription(L"Veyra - The web, quietly.");
    link->SetIconLocation(Wide(target).c_str(), 0);
    // OSW-004 / OSW-006: the browser process uses the same AppUserModelID,
    // so its windows group under this shortcut (and a pinned copy of it),
    // and toasts can name Veyra as their sender.
    IPropertyStore* store = nullptr;
    if (SUCCEEDED(link->QueryInterface(IID_PPV_ARGS(&store)))) {
      // PKEY_AppUserModel_ID (propkey.h), spelled out to avoid propsys.lib.
      static const PROPERTYKEY kAppUserModelId = {
          {0x9F4C2855, 0x9F79, 0x4B39, {0xA8, 0xD0, 0xE1, 0xD4, 0x2D, 0xE1, 0xD5, 0xF3}}, 5};
      const std::wstring id = Wide(shell::kAppUserModelId);
      PROPVARIANT value;
      PropVariantInit(&value);
      value.pwszVal = static_cast<wchar_t*>(CoTaskMemAlloc((id.size() + 1) * sizeof(wchar_t)));
      if (value.pwszVal) {
        value.vt = VT_LPWSTR;
        memcpy(value.pwszVal, id.c_str(), (id.size() + 1) * sizeof(wchar_t));
        store->SetValue(kAppUserModelId, value);
        store->Commit();
      }
      PropVariantClear(&value);
      store->Release();
    }
    IPersistFile* file = nullptr;
    if (SUCCEEDED(link->QueryInterface(IID_PPV_ARGS(&file)))) {
      ok = SUCCEEDED(file->Save(Wide(lnk).c_str(), TRUE));
      file->Release();
    }
    link->Release();
  }
  if (SUCCEEDED(init)) CoUninitialize();
  return ok;
}

bool SetString(HKEY key, const wchar_t* name, const std::string& value) {
  const std::wstring w = Wide(value);
  return RegSetValueExW(key, name, 0, REG_SZ, reinterpret_cast<const BYTE*>(w.c_str()),
                        static_cast<DWORD>((w.size() + 1) * sizeof(wchar_t))) == ERROR_SUCCESS;
}

bool SetDword(HKEY key, const wchar_t* name, DWORD value) {
  return RegSetValueExW(key, name, 0, REG_DWORD, reinterpret_cast<const BYTE*>(&value),
                        sizeof(value)) == ERROR_SUCCESS;
}

uint64_t FolderBytes(const fs::path& dir) {
  uint64_t total = 0;
  std::error_code ec;
  for (fs::recursive_directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
    if (it->is_regular_file(ec)) total += it->file_size(ec);
  }
  return total;
}

// HKCU "Apps & features" entry (OSW-009).
bool WriteUninstallEntry(const std::string& subkey, const std::string& root,
                         const std::string& version, const std::string& extra_args) {
  HKEY key = nullptr;
  if (RegCreateKeyExW(HKEY_CURRENT_USER, Wide(subkey).c_str(), 0, nullptr, 0, KEY_SET_VALUE,
                      nullptr, &key, nullptr) != ERROR_SUCCESS) {
    return false;
  }
  const std::string exe = root + "\\veyra.exe";
  const std::time_t now = std::time(nullptr);
  std::tm tm = {};
  localtime_s(&tm, &now);
  char date[16];
  std::strftime(date, sizeof(date), "%Y%m%d", &tm);
  bool ok = SetString(key, L"DisplayName", "Veyra");
  ok = SetString(key, L"DisplayVersion", version) && ok;
  ok = SetString(key, L"Publisher", "Veyra") && ok;
  ok = SetString(key, L"InstallLocation", root) && ok;
  ok = SetString(key, L"DisplayIcon", exe + ",0") && ok;
  ok = SetString(key, L"InstallDate", date) && ok;
  ok = SetString(key, L"UninstallString", "\"" + exe + "\" --uninstall" + extra_args) && ok;
  ok = SetString(key, L"QuietUninstallString", "\"" + exe + "\" --uninstall --quiet" + extra_args) && ok;
  ok = SetDword(key, L"NoModify", 1) && ok;
  ok = SetDword(key, L"NoRepair", 1) && ok;
  ok = SetDword(key, L"EstimatedSize",
                static_cast<DWORD>(FolderBytes(veyra::PathFromUtf8(root)) / 1024)) && ok;
  RegCloseKey(key);
  return ok;
}

// Where the Default Apps registration goes (OSW-009, ONB-003): the real
// HKCU\Software for a normal install; --veyra-shell-root=<Software\...> if
// given (tests use a Software\VeyraTest\... key); nothing for an install into
// another root without it (--veyra-install-root, e.g. the update e2e test),
// so a test install never shows up as the user's browser.
std::string ShellRootForInstall(const std::vector<std::string>& args) {
  const std::string root = update::SwitchValue(args, "veyra-shell-root");
  if (!root.empty()) return shell::IsValidSoftwareRoot(root) ? root : std::string();
  if (!update::SwitchValue(args, "veyra-install-root").empty()) return {};
  return shell::kRealSoftwareRoot;
}

// The overrides an installed copy's uninstaller must reuse (tests).
std::string OverrideArgs(const std::vector<std::string>& args) {
  std::string out;
  for (const char* name : {"veyra-shortcut-dir", "veyra-uninstall-key", "veyra-shell-root"}) {
    const std::string v = update::SwitchValue(args, name);
    if (!v.empty()) out += " " + update::QuoteWindowsArg("--" + std::string(name) + "=" + v);
  }
  return out;
}

bool LooksLikeInstallRoot(const fs::path& root) {
  std::error_code ec;
  return fs::is_regular_file(root / update::kInstallStateFile, ec) &&
         fs::is_directory(root / update::kAppDir, ec);
}

bool LooksLikeUserDataDir(const fs::path& dir) {
  std::error_code ec;
  return fs::exists(dir / "Local State", ec) || fs::is_directory(dir / "Default", ec);
}

int Fail(const std::string& root, bool quiet, const std::string& message, int code) {
  Log(root, "error: " + message);
  ShowMessage(quiet, message, true);
  return code;
}

}  // namespace

int RunInstaller(const std::string& self_path, const update::SetupTrailer& t,
                 const std::vector<std::string>& args) {
  const bool quiet = Quiet(args);
  const std::string root = OrDefault(args, "veyra-install-root", DefaultInstallRoot());
  if (root.empty()) return Fail("", quiet, "Cannot find the folder to install Veyra into.", 10);
  const fs::path rootp = veyra::PathFromUtf8(root);

  // 1. The payload must be exactly what was signed (UPD-002), checked before
  //    anything is written.
  const std::vector<update::PublicKey> keys = TrustedKeys(args);
  if (keys.empty()) {
    return Fail("", quiet, "This installer has no update signing key and cannot verify Veyra's files.", 12);
  }
  std::string sha;
  if (!HashRange(self_path, t.payload_offset, t.payload_size, &sha) || sha != t.sha256 ||
      t.platform != update::kPlatformWindowsX64 ||
      !update::VerifyPackageSignature(keys, t.platform, t.version,
                                      static_cast<int64_t>(t.payload_size), t.sha256, t.signature)) {
    return Fail("", quiet, "The installer is damaged or was modified (signature check failed).", 13);
  }
  if (platform::IsNamedMutexHeld(update::InstanceMutexName(root))) {
    return Fail("", quiet, "Veyra is running. Close it and run the installer again.", 14);
  }
  std::error_code ec;
  fs::create_directories(rootp / update::kAppDir, ec);
  if (ec) return Fail("", quiet, "Cannot create " + root + ": " + ec.message(), 11);
  // REL-007: file names only (full paths name the Windows user); the log
  // itself sits in the install root.
  Log(root, "installing " + t.version + " from " + update::Utf8Path(veyra::PathFromUtf8(self_path).filename()));

  // 2. Unpack the version folder (skipped if this version is already there).
  platform::GrantSandboxReadAccess(update::Utf8Path(rootp / update::kAppDir));
  const fs::path dest = rootp / update::kAppDir / t.version;
  if (!update::IsCompleteVersionDir(update::Utf8Path(dest), t.version)) {
    fs::path partial = dest;
    partial += ".partial";
    fs::remove_all(partial, ec);
    fs::remove_all(dest, ec);
    const update::UnpackResult r =
        update::UnpackPackage(self_path, update::Utf8Path(partial), t.payload_offset, t.payload_size);
    if (!r.ok) return Fail(root, quiet, "Cannot unpack Veyra: " + r.error, 15);
    if (!update::WriteCompleteMarker(update::Utf8Path(partial), t.version)) {
      return Fail(root, quiet, "Cannot finish unpacking Veyra.", 16);
    }
    fs::rename(partial, dest, ec);
    if (ec) return Fail(root, quiet, "Cannot finish unpacking Veyra: " + ec.message(), 17);
    Log(root, "unpacked " + std::to_string(r.files) + " files");
  }

  // 3. The launcher (this executable without the payload).
  if (!CopyPrefix(self_path, t.payload_offset, root + "\\veyra.exe")) {
    return Fail(root, quiet, "Cannot write the Veyra launcher.", 18);
  }

  // 4. Point the install at this version; an older complete version stays as
  //    previous (reinstall/upgrade keeps N-1, UPD-004).
  std::string text;
  update::InstallState old;
  if (update::ReadSmallFile(update::Utf8Path(rootp / update::kInstallStateFile), &text)) {
    old = update::ParseInstallState(text);
  }
  update::InstallState s;
  s.current = t.version;
  auto complete = [&](const std::string& v) {
    return !v.empty() && v != t.version &&
           update::IsCompleteVersionDir(update::Utf8Path(rootp / update::kAppDir / v), v);
  };
  s.previous = complete(old.current) ? old.current : (complete(old.previous) ? old.previous : "");
  for (const std::string& v : old.skipped) {
    if (v != t.version) s.skipped.push_back(v);
  }
  if (!update::WriteFileAtomically(update::Utf8Path(rootp / update::kInstallStateFile),
                                   update::SerializeInstallState(s))) {
    return Fail(root, quiet, "Cannot write the installation state.", 19);
  }
  fs::remove(rootp / update::kPendingFile, ec);

  // 5. Start menu + Apps & features.
  const std::string shortcut_dir = OrDefault(args, "veyra-shortcut-dir", DefaultShortcutDir());
  fs::create_directories(veyra::PathFromUtf8(shortcut_dir), ec);
  if (!CreateShortcut(shortcut_dir + "\\" + kShortcutName, root + "\\veyra.exe", root)) {
    Log(root, "warning: cannot create the Start-menu shortcut");
  }
  const std::string key = OrDefault(args, "veyra-uninstall-key", kDefaultUninstallKey);
  if (!WriteUninstallEntry(key, root, t.version, OverrideArgs(args))) {
    Log(root, "warning: cannot write the uninstall entry");
  }
  // 6. Default Apps: browser capabilities, the VeyraHTML ProgID, "Open with"
  //    (OSW-009, ONB-003). Windows 11 lets only the user pick the default.
  const std::string shell_root = ShellRootForInstall(args);
  if (shell_root.empty()) {
    Log(root, update::SwitchValue(args, "veyra-shell-root").empty()
                  ? "install into another root: Default Apps registration skipped"
                  : "warning: invalid --veyra-shell-root: Default Apps registration skipped");
  } else if (!platform::WriteRegistration(shell::BuildRegistration(root + "\\veyra.exe", shell_root))) {
    Log(root, "warning: cannot write the Default Apps registration under HKCU\\" + shell_root);
  } else {
    if (shell_root == shell::kRealSoftwareRoot) platform::NotifyAssociationsChanged();
    Log(root, "registered with Default Apps under HKCU\\" + shell_root);
  }
  Log(root, "installed " + t.version + " into this folder");

  if (!update::HasSwitch(args, "veyra-no-launch")) {
    std::vector<std::string> forward;
    const std::string data = update::SwitchValue(args, "veyra-user-data-dir");
    if (!data.empty()) forward.push_back("--veyra-user-data-dir=" + data);
    platform::LaunchDetached(root + "\\veyra.exe", forward, root);
  }
  return 0;
}

int RunUninstall(const std::string& self_path, const std::vector<std::string>& args) {
  bool quiet = Quiet(args);
  const fs::path root = veyra::PathFromUtf8(self_path).parent_path();
  const std::string root_s = update::Utf8Path(root);
  if (!LooksLikeInstallRoot(root)) {
    return Fail("", quiet, "This copy of Veyra is not installed, so there is nothing to uninstall.", 20);
  }
  bool delete_data = update::HasSwitch(args, "delete-user-data");
  if (!quiet) {
    if (MessageBoxW(nullptr, L"Uninstall Veyra?", L"Veyra", MB_YESNO | MB_ICONQUESTION) != IDYES) {
      return 1;
    }
    delete_data = MessageBoxW(nullptr,
                              L"Also delete your browsing data (profiles, history, bookmarks, "
                              L"settings)?\n\nChoose No to keep it for a later reinstall.",
                              L"Veyra", MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) == IDYES;
  }
  if (platform::IsNamedMutexHeld(update::InstanceMutexName(root_s))) {
    return Fail(root_s, quiet, "Veyra is running. Close it and try again.", 21);
  }
  // A running executable cannot delete itself: a copy in %TEMP% finishes the
  // job once this process has exited.
  wchar_t temp[MAX_PATH + 1];
  const DWORD n = GetTempPathW(MAX_PATH, temp);
  if (n == 0 || n > MAX_PATH) return Fail(root_s, quiet, "Cannot find the temporary folder.", 22);
  const std::string copy =
      Utf8(temp) + "veyra-uninstall-" + std::to_string(GetCurrentProcessId()) + ".exe";
  std::error_code ec;
  fs::copy_file(veyra::PathFromUtf8(self_path), veyra::PathFromUtf8(copy), fs::copy_options::overwrite_existing, ec);
  if (ec) return Fail(root_s, quiet, "Cannot prepare the uninstaller: " + ec.message(), 23);
  std::vector<std::string> stage2{"--veyra-uninstall-stage2=" + root_s,
                                  "--veyra-parent-pid=" + std::to_string(GetCurrentProcessId())};
  if (delete_data) stage2.push_back("--delete-user-data");
  if (quiet) stage2.push_back("--quiet");
  for (const char* name : {"veyra-shortcut-dir", "veyra-uninstall-key", "veyra-user-data-dir",
                           "veyra-shell-root"}) {
    const std::string v = update::SwitchValue(args, name);
    if (!v.empty()) stage2.push_back("--" + std::string(name) + "=" + v);
  }
  Log(root_s, std::string("uninstalling") + (delete_data ? " (deleting user data)" : ""));
  if (!platform::LaunchDetached(copy, stage2, Utf8(temp))) {
    return Fail(root_s, quiet, "Cannot start the uninstaller.", 24);
  }
  return 0;
}

int RunUninstallStage2(const std::string& self_path, const std::vector<std::string>& args) {
  const bool quiet = Quiet(args);
  const fs::path root = veyra::PathFromUtf8(update::SwitchValue(args, "veyra-uninstall-stage2"));
  const int parent = std::atoi(update::SwitchValue(args, "veyra-parent-pid").c_str());
  if (parent > 0) {
    if (HANDLE h = OpenProcess(SYNCHRONIZE, FALSE, static_cast<DWORD>(parent))) {
      WaitForSingleObject(h, 30 * 1000);
      CloseHandle(h);
    }
  }
  int code = 0;
  if (!LooksLikeInstallRoot(root)) {
    code = 30;  // Never delete a folder that is not a Veyra installation.
  } else {
    const std::string key = OrDefault(args, "veyra-uninstall-key", kDefaultUninstallKey);
    RegDeleteTreeW(HKEY_CURRENT_USER, Wide(key).c_str());
    RegDeleteKeyW(HKEY_CURRENT_USER, Wide(key).c_str());
    // Default Apps registration (OSW-009), only if it belongs to this
    // install: another copy (or a test install) never removes the entries
    // of the real one.
    const std::string shell_root = OrDefault(args, "veyra-shell-root", shell::kRealSoftwareRoot);
    const std::string exe = update::Utf8Path(root / "veyra.exe");
    if (shell::IsValidSoftwareRoot(shell_root) &&
        shell::CommandTargets(
            platform::ReadUserRegistryString(shell::ProgIdCommandKey(shell_root), ""), exe)) {
      platform::RemoveRegistration(shell::BuildRegistration(exe, shell_root));
      if (shell_root == shell::kRealSoftwareRoot) platform::NotifyAssociationsChanged();
    }
    std::error_code ec;
    const std::string shortcut_dir = OrDefault(args, "veyra-shortcut-dir", DefaultShortcutDir());
    fs::remove(veyra::PathFromUtf8(shortcut_dir + "\\" + kShortcutName), ec);
    // Files may stay locked for a moment after the last process exited.
    for (int i = 0; i < 40; ++i) {
      fs::remove_all(root, ec);
      if (!fs::exists(root, ec)) break;
      Sleep(250);
    }
    if (fs::exists(root, ec)) code = 31;
    if (update::HasSwitch(args, "delete-user-data")) {
      const std::string data_s = OrDefault(args, "veyra-user-data-dir", DefaultUserDataRoot());
      const fs::path data = veyra::PathFromUtf8(data_s);
      if (!data_s.empty() && LooksLikeUserDataDir(data)) {
        fs::remove_all(data, ec);
        // %LOCALAPPDATA%\Veyra itself, if nothing else is left in it.
        if (update::SwitchValue(args, "veyra-user-data-dir").empty()) {
          fs::remove(data.parent_path(), ec);
        }
        if (fs::exists(data, ec)) code = 32;
      }
    }
  }
  if (code != 0) {
    ShowMessage(quiet, "Veyra could not be removed completely. Close Veyra and try again.", true);
  } else if (!quiet) {
    ShowMessage(false, "Veyra was uninstalled.", false);
  }
  // Remove this temporary copy once it has exited.
  // cmd.exe has its own quoting rules, so this command line is built by hand
  // (the path comes from GetTempPathW + a number: no quotes in it).
  wchar_t sys[MAX_PATH];
  if (GetSystemDirectoryW(sys, MAX_PATH)) {
    const std::wstring cmd_exe = std::wstring(sys) + L"\\cmd.exe";
    std::wstring line = L"\"" + cmd_exe + L"\" /d /c \"ping -n 3 127.0.0.1 >nul & del /f /q \"" +
                        Wide(self_path) + L"\"\"";
    STARTUPINFOW si = {};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi = {};
    if (CreateProcessW(cmd_exe.c_str(), line.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW,
                       nullptr, sys, &si, &pi)) {
      CloseHandle(pi.hThread);
      CloseHandle(pi.hProcess);
    }
  }
  return code;
}

}  // namespace veyra::launcher
