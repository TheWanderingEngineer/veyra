// Windows entry point. veyra.dll is loaded by veyra.exe (CEF's bootstrap.exe,
// renamed), which provides Chromium sandbox support (SEC-001).

#include <windows.h>

#include "app/core/perf_markers.h"
#include "app/core/settings.h"
#include "app/core/veyra_app.h"
#include "include/cef_command_line.h"
#include "include/cef_sandbox_win.h"
#include "include/cef_version_info.h"

namespace {

int RunMain(HINSTANCE instance, void* sandbox_info) {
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
