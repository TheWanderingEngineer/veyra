// macOS helper process entry point (renderer, GPU, utility).
// Phase 1 status: written, not yet compiled on a Mac.

#include "app/core/veyra_app.h"
#include "include/cef_app.h"
#include "include/cef_sandbox_mac.h"
#include "include/wrapper/cef_library_loader.h"

int main(int argc, char* argv[]) {
  // Enter the macOS sandbox before anything else (SEC-001).
  CefScopedSandboxContext sandbox_context;
  if (!sandbox_context.Initialize(argc, argv)) return 1;

  CefScopedLibraryLoader library_loader;
  if (!library_loader.LoadInHelper()) return 1;

  CefMainArgs main_args(argc, argv);
  // VeyraApp provides the renderer side of the UI bridge.
  CefRefPtr<veyra::VeyraApp> app(new veyra::VeyraApp);
  return CefExecuteProcess(main_args, app, nullptr);
}
