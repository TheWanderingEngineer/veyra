// Single instance hand-over, command-line URLs at startup, jump list and the
// default-browser state (app/features/defaultbrowser/defaultbrowser.h).

#include <filesystem>
#include <map>
#include <sstream>
#include <system_error>
#include <thread>

#include "app/core/profile_hub.h"
#include "app/core/settings.h"
#include "app/core/veyra_window.h"
#include "app/features/defaultbrowser/defaultbrowser.h"
#include "app/platform/shell_integration.h"
#include "app/platform/update_platform.h"
#include "app/services/util/utf8_path.h"
#include "include/base/cef_callback.h"
#include "include/base/cef_logging.h"
#include "include/wrapper/cef_closure_task.h"
#include "include/wrapper/cef_helpers.h"

namespace veyra::defaultbrowser {
namespace {

namespace fs = std::filesystem;

std::string Utf8(const fs::path& p) {
  const std::u8string s = p.u8string();
  return std::string(s.begin(), s.end());
}

bool PathExists(const std::string& path) {
  std::error_code ec;
  return fs::exists(veyra::PathFromUtf8(path), ec);
}

// The switches and positional arguments of |cl| before "--single-argument",
// and in |*single| the rest of the command line after it, verbatim (the
// Default Apps open command, shell::OpenCommand: a link or a file path).
// Chromium parses that rest as one argument in the launching process, but the
// command line it forwards to the running instance is parsed again without
// that rule (and ends with a NUL), so a link that looks like a switch
// ("--veyra-new-window") would become one. Hence the raw split here, for a
// fresh start and a hand-over alike.
CefRefPtr<CefCommandLine> SwitchesOf(CefRefPtr<CefCommandLine> cl, std::string* single = nullptr) {
#if defined(OS_WIN)
  const std::string line = cl->GetCommandLineString().ToString();
  constexpr char kSingle[] = " --single-argument";
  const size_t pos = line.find(kSingle);
  const size_t end = pos == std::string::npos ? pos : pos + sizeof(kSingle) - 1;
  if (pos == std::string::npos || (end < line.size() && line[end] != ' ')) return cl;
  if (single && end + 1 < line.size()) {
    *single = line.substr(end + 1);
    while (!single->empty() && single->back() == '\0') single->pop_back();
  }
  CefRefPtr<CefCommandLine> head = CefCommandLine::CreateCommandLine();
  head->InitFromString(line.substr(0, pos));
  return head;
#else
  return cl;
#endif
}

// The profile a launch names (--veyra-profile), else Default.
int64_t ProfileFor(const launch::LaunchRequest& r) {
  if (r.profile.empty()) return profiles::kDefaultProfileId;
  if (const profiles::Profile* p = ProfileHub::Get().store().FindByNameOrDir(r.profile)) return p->id;
  LOG(WARNING) << "instance: no profile with the requested name; using the Default profile";
  return profiles::kDefaultProfileId;
}

bool InstanceTest() {
#if VEYRA_TEST_HOOKS
  return CefCommandLine::GetGlobalCommandLine()->HasSwitch(kInstanceTestSwitch);
#else
  return false;
#endif
}

// Test mode: one line per window with its tabs, a moment after |what|
// (tabs are created asynchronously). URLs of private windows are never
// written (INC-001).
void LogWindowsLater(const std::string& what) {
  if (!InstanceTest()) return;
  CefPostDelayedTask(
      TID_UI, base::BindOnce([](std::string tag) {
        std::map<int, std::vector<TabInfo>> windows;
        std::map<int, int64_t> owner;
        ProfileHub::Get().ForEachLoaded([&](BrowserProfile& p) {
          for (const TabInfo& t : p.host().AllTabs()) {
            windows[t.window_id].push_back(t);
            owner[t.window_id] = p.id();
          }
        });
        LOG(WARNING) << "INSTANCETEST " << tag << " windows=" << windows.size();
        for (const auto& [id, tabs] : windows) {
          const bool is_private = !tabs.empty() && tabs.front().is_private;
          std::ostringstream urls;
          for (size_t i = 0; i < tabs.size() && !is_private; ++i) urls << (i ? " | " : "") << tabs[i].url;
          LOG(WARNING) << "INSTANCETEST " << tag << " window=" << id << " profile=" << owner[id]
                       << " private=" << (is_private ? 1 : 0) << " tabs=" << tabs.size()
                       << " urls=" << (is_private ? "<private>" : urls.str());
        }
      }, what),
      2500);
}

void LogStatus() {
  const Status s = CurrentStatus();
  LOG(WARNING) << "INSTANCETEST defaultbrowser supported=" << s.supported << " installed=" << s.installed
               << " registered=" << s.registered << " state=" << shell::DefaultStateName(s.state);
}

}  // namespace

launch::LaunchRequest RequestFromCommandLine(CefRefPtr<CefCommandLine> cl,
                                             const std::string& current_directory) {
  launch::LaunchInput in;
  std::string single;
  CefRefPtr<CefCommandLine> switches = SwitchesOf(cl, &single);
  CefCommandLine::ArgumentList args;
  switches->GetArguments(args);
  for (const CefString& a : args) in.arguments.push_back(a.ToString());
  if (!single.empty()) in.arguments.push_back(single);
  in.current_directory = current_directory;
  in.profile = switches->GetSwitchValue(launch::kProfileSwitch).ToString();
  in.private_window = switches->HasSwitch(launch::kPrivateWindowSwitch);
  in.new_window = switches->HasSwitch(launch::kNewWindowSwitch);
  in.from_shell = !single.empty() || cl->HasSwitch(kShellOpenSwitch);
  launch::LaunchRequest r = launch::ParseLaunch(in, PathExists);
  for (const std::string& why : r.refused) {
    LOG(WARNING) << "instance: refused a command-line argument (" << why << ")";
  }
  return r;
}

void MarkShellOpenLaunch(CefRefPtr<CefCommandLine> cl) {
  if (cl->HasSwitch(kShellOpenSwitch)) return;
  bool shell = cl->GetCommandLineString().ToString().find(" --single-argument") != std::string::npos;
  // "--single-argument --x": Chromium keeps "--x" as the one argument here
  // but writes it back as a switch, without the --single-argument marker.
  CefCommandLine::ArgumentList args;
  cl->GetArguments(args);
  for (const CefString& a : args) shell = shell || a.ToString().rfind("-", 0) == 0;
  if (shell) cl->AppendSwitch(kShellOpenSwitch);
}

bool HandleRelaunch(CefRefPtr<CefCommandLine> cl, const std::string& current_directory) {
  CEF_REQUIRE_UI_THREAD();
  ProfileHub& hub = ProfileHub::Get();
#if VEYRA_TEST_HOOKS
  if (InstanceTest() && !cl->HasSwitch(kShellOpenSwitch) &&
      SwitchesOf(cl)->HasSwitch(kInstanceTestQuitSwitch)) {
    LOG(WARNING) << "INSTANCETEST quit requested";
    VeyraWindow::CloseAll();
    return true;
  }
#endif
  if (!hub.initialized() || hub.quitting()) {
    LOG(WARNING) << "instance: a second launch was ignored while starting or quitting";
    return true;
  }
  const launch::LaunchRequest r = RequestFromCommandLine(cl, current_directory);
  const int64_t profile = ProfileFor(r);
  LOG(WARNING) << "instance: second launch handed over " << r.urls.size() << " URL(s), refused "
               << r.refused.size() << (r.private_window ? ", private window" : "")
               << (r.new_window ? ", new window" : "") << (r.from_shell ? ", opened from another app" : "");
  if (r.urls.empty() && (r.from_shell || (!r.refused.empty() && !r.new_window && !r.private_window))) {
    // Nothing usable (e.g. only a veyra:// or javascript: argument, or a
    // "link" that was a switch): no new window, just show Veyra.
    if (BrowserProfile* p = hub.Find(profile)) VeyraWindow::FocusProfileWindow(p);
  } else {
    VeyraWindow::OpenExternalUrls(r.urls, profile, r.private_window, r.new_window || r.urls.empty());
  }
  if (InstanceTest()) LogStatus();
  LogWindowsLater("relaunch");
  return true;
}

void OpenStartupWindowsWithUrls(int64_t profile_id, bool explicit_start, bool is_private,
                                const std::vector<std::string>& urls) {
  ProfileHub& hub = ProfileHub::Get();
  if (urls.empty()) {
    hub.OpenStartupWindows(profile_id, explicit_start, is_private);
    return;
  }
  if (is_private || explicit_start) {
    VeyraWindow::Create(urls, 0, is_private, profile_id);
    return;
  }
  BrowserProfile* p = hub.EnsureLoaded(profile_id);
  if (!p) p = hub.EnsureLoaded(profiles::kDefaultProfileId);
  if (!p) return;
  // The session feature opens a restored session, or pinned tabs plus the
  // startup pages / new tab page; the URLs join its most recent window.
  // Otherwise the URLs are the whole startup (no new tab page).
  if (p->features().OpenStartupWindows(p->host())) {
    VeyraWindow::OpenExternalUrls(urls, p->id(), false, false);
  } else {
    VeyraWindow::Create(urls, 0, false, p->id());
  }
}

void OnStartupDone() {
  CefRefPtr<CefCommandLine> cl = CefCommandLine::GetGlobalCommandLine();
  if (InstanceTest()) {
    LogStatus();
    LogWindowsLater("startup");
  }
  // OSW-003: the jump list belongs to the installed Veyra's identity only
  // (main_win.cc sets it; test user data has its own AppUserModelID and
  // build folders none). Its tasks start the launcher.
  if (!platform::ShellIntegrationSupported() || cl->HasSwitch(kUserDataDirSwitch)) return;
  const std::string target = InstalledLauncherPath();
  if (target.empty()) return;
  std::thread([target]() {
    if (!platform::UpdateJumpList(shell::kAppUserModelId, target, shell::JumpListTasks())) {
      LOG(WARNING) << "shell: cannot update the jump list";
    }
  }).detach();
}

std::string InstalledLauncherPath() {
  const std::string exe = platform::ExecutablePath();
  if (exe.empty()) return {};
  std::error_code ec;
  const fs::path app = veyra::PathFromUtf8(exe).parent_path().parent_path();
  const fs::path root = app.parent_path();
  if (Utf8(app.filename()) != "app" || !fs::is_regular_file(root / "install.state", ec)) return {};
  return Utf8(root / "veyra.exe");
}

Status CurrentStatus() {
  Status s;
  s.supported = platform::ShellIntegrationSupported();
  if (!s.supported) return s;
  std::string software_root = shell::kRealSoftwareRoot;
  std::string assoc_root = shell::kRealAssocRoot;
#if VEYRA_TEST_HOOKS  // Test registry roots (tests/defaultbrowser/defaultbrowser_e2e.ps1).
  CefRefPtr<CefCommandLine> cl = CefCommandLine::GetGlobalCommandLine();
  software_root = cl->GetSwitchValue(kShellRootSwitch).ToString();
  if (!shell::IsValidSoftwareRoot(software_root)) software_root = shell::kRealSoftwareRoot;
  assoc_root = cl->GetSwitchValue(kAssocRootSwitch).ToString();
  if (!shell::IsValidAssocRoot(assoc_root)) assoc_root = shell::kRealAssocRoot;
#endif

  const std::string launcher = InstalledLauncherPath();
  s.installed = !launcher.empty();
  // Registered for this copy: Default Apps lists Veyra and its open command
  // starts this install's launcher (not another copy's).
  s.registered =
      s.installed &&
      platform::UserRegistryValueExists(software_root + "\\RegisteredApplications", shell::kAppName) &&
      shell::CommandTargets(platform::ReadUserRegistryString(shell::ProgIdCommandKey(software_root), ""),
                            launcher);
  s.state = shell::DetectDefault(platform::UserChoiceProgId(assoc_root, "http"),
                                 platform::UserChoiceProgId(assoc_root, "https"));
  return s;
}

}  // namespace veyra::defaultbrowser
