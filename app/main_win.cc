// Windows entry point. veyra.dll is loaded by veyra.exe (CEF's bootstrap.exe,
// renamed), which provides Chromium sandbox support (SEC-001).

#include <windows.h>
#include <shellapi.h>

#include <string>
#include <vector>

#include "app/core/perf_markers.h"
#include "app/core/settings.h"
#include "app/core/veyra_app.h"
#include "app/features/agent/agent_stdio.h"
#include "app/features/defaultbrowser/defaultbrowser.h"
#include "app/platform/shell_integration.h"
#include "app/services/shell/shell_registration.h"
#include "include/cef_command_line.h"
#include "include/cef_sandbox_win.h"
#include "include/cef_version_info.h"

namespace {

// The process's arguments as UTF-8 (for checks that run before CEF).
std::vector<std::string> Utf8Args() {
  std::vector<std::string> out;
  int argc = 0;
  LPWSTR* argv = ::CommandLineToArgvW(::GetCommandLineW(), &argc);
  if (!argv) return out;
  for (int i = 0; i < argc; ++i) {
    const int n = ::WideCharToMultiByte(CP_UTF8, 0, argv[i], -1, nullptr, 0, nullptr, nullptr);
    std::string s(n > 0 ? n - 1 : 0, '\0');
    if (n > 1) ::WideCharToMultiByte(CP_UTF8, 0, argv[i], -1, s.data(), n, nullptr, nullptr);
    out.push_back(std::move(s));
  }
  ::LocalFree(argv);
  return out;
}

int RunMain(HINSTANCE instance, void* sandbox_info) {
  // AGT-001: "veyra.exe --mcp-stdio" relays an MCP client's stdio to the running Veyra; no CEF, no window.
  if (const std::vector<std::string> args = Utf8Args(); veyra::agent::IsStdioShim(args)) {
    return veyra::agent::RunStdioShim(args);
  }
  CefMainArgs main_args(instance);
  CefRefPtr<veyra::VeyraApp> app(new veyra::VeyraApp);

  // Sub-processes (renderer, GPU, utility) run here and return.
  const int exit_code = CefExecuteProcess(main_args, app, sandbox_info);
  if (exit_code >= 0) return exit_code;

  CefRefPtr<CefCommandLine> command_line = CefCommandLine::CreateCommandLine();
  command_line->InitFromString(::GetCommandLineW());
  // Startup milestones for PERF-001/002 (only with --veyra-perf-markers).
  veyra::perf::Init(command_line);
  veyra::perf::Mark("main_entered");

  CefSettings settings;
  veyra::ConfigureCefSettings(settings, command_line);
  // Taskbar / Start identity of an installed copy, before any window exists
  // (OSW-004, OSW-006): the installer's Start-menu shortcut carries the same
  // AppUserModelID. Test user data gets its own id (shell_registration.h).
  // Build folders keep Windows' default (derived from the executable path),
  // so a pinned build-folder veyra.exe still groups with its windows.
  if (!veyra::defaultbrowser::InstalledLauncherPath().empty()) {
    veyra::platform::SetProcessAppUserModelId(veyra::shell::AppUserModelIdFor(
        command_line->HasSwitch(veyra::kUserDataDirSwitch)
            ? CefString(&settings.root_cache_path).ToString()
            : std::string()));
  }
  // The bootstrap always provides sandbox info; never disable it (SEC-001).
  if (!sandbox_info) return 1;

  if (!CefInitialize(main_args, settings, app.get(), sandbox_info)) {
    return CefGetExitCode();
  }
  CefRunMessageLoop();
  CefShutdown();
  return veyra::BrowserExitCode();
}

}  // namespace

#if defined(CEF_USE_BOOTSTRAP)
CEF_BOOTSTRAP_EXPORT int RunWinMain(HINSTANCE instance,
                                    LPWSTR /*command_line*/,
                                    int /*show_command*/,
                                    void* sandbox_info,
                                    cef_version_info_t* /*version_info*/) {
  return RunMain(instance, sandbox_info);
}
#else
#error "Veyra requires the CEF bootstrap (USE_SANDBOX=ON) on Windows."
#endif
