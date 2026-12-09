#include "app/core/settings.h"

#include <algorithm>
#include <filesystem>
#include <string>
#include <system_error>

#include "app/platform/paths.h"
#include "app/platform/shell_integration.h"
#include "app/services/diagnostics/log_files.h"
#include "app/services/util/utf8_path.h"
#include "veyra_build_config.h"

namespace veyra {

namespace {
std::string& RootOfRun() {
  static std::string root;
  return root;
}
}  // namespace

const std::string& RunUserDataRoot() { return RootOfRun(); }

void CleanChromiumProfileFiles(const std::string& profile_dir) {
  if (profile_dir.empty()) return;
  const std::filesystem::path dir = veyra::PathFromUtf8(profile_dir);
  std::error_code ec;
  // Chromium's own session restore re-creates every tab browser of the last
  // run as a stray window (they pile up as duplicate tabs). Veyra restores
  // sessions itself (SES-001), so Chromium's session files are discarded.
  std::filesystem::remove_all(dir / "Sessions", ec);
  // Veyra keeps history in its own database (HIS-001); Chromium's copies
  // would ignore Veyra's deletes and "never record" sites (ARC-021). Saving
  // is switched off for every profile (veyra_app.cc, profile_hub.cc); old
  // files are removed here.
  for (const char* name :
       {"History", "History-journal", "Top Sites", "Top Sites-journal",
        "Shortcuts", "Shortcuts-journal", "Network Action Predictor",
        "Network Action Predictor-journal"}) {
    std::filesystem::remove(dir / name, ec);
  }
}

void ConfigureCefSettings(CefSettings& settings,
                          CefRefPtr<CefCommandLine> command_line) {
  std::string root;
  if (command_line && command_line->HasSwitch(kUserDataDirSwitch)) {
    root = command_line->GetSwitchValue(kUserDataDirSwitch).ToString();
  }
  if (root.empty()) root = platform::UserDataRoot();

  if (!root.empty()) {
#if defined(OS_WIN)
    constexpr char kSep = '\\';
#else
    constexpr char kSep = '/';
#endif
    // Absolute and normalized: CEF requires an absolute path, and Chromium's
    // process singleton (one browser per root, defaultbrowser.h) must see the
    // same folder however --veyra-user-data-dir was spelled.
    {
      std::error_code ec;
      const std::filesystem::path abs =
          std::filesystem::absolute(veyra::PathFromUtf8(root), ec);
      if (!ec) {
        const std::u8string s = abs.lexically_normal().u8string();
        root.assign(s.begin(), s.end());
      }
    }
    // One separator style, no trailing separator: CEF checks that every
    // profile's cache_path is a child of root_cache_path by comparing paths,
    // and "C:/x" vs "C:\x\Profile-a" fails that check, silently turning the
    // profile into in-memory storage.
#if defined(OS_WIN)
    std::replace(root.begin(), root.end(), '/', '\\');
#endif
    while (root.size() > 3 && root.back() == kSep) root.pop_back();
    CefString(&settings.root_cache_path) = root;
    RootOfRun() = root;
    // The Default profile is the global request context (PRF-001). Other
    // profiles live in sibling directories under the same root, each with
    // its own request context (app/core/profile_hub.h, ADR-0011).
    CefString(&settings.cache_path) = root + kSep + "Default";
    // Not while another Veyra runs on this root: this process only hands its
    // arguments over and exits (single instance), and must not delete files
    // under the running browser.
    if (!platform::IsUserDataRootInUse(root)) {
      CleanChromiumProfileFiles(root + kSep + "Default");
    }
    // REL-007: rotated at every start (Chromium's logging starts the file
    // over, so this keeps the last runs' logs: a crash report, REL-011, needs
    // the log of the run that crashed); a log another running Veyra still
    // writes to cannot be renamed and stays as it is.
    const std::string log = root + kSep + "veyra_debug.log";
    diagnostics::RotateLogFile(log, /*max_bytes=*/1);
    CefString(&settings.log_file) = log;
    // SES-010: Crashpad (crash_reporter.cfg next to the executable, no upload
    // URL) is already running by now; see platform::CrashReportsDir().
  }
  // REL-007: URLs appear in the log only when a test or a developer asks
  // (test builds only: a release build always redacts them, audit F7).
#if VEYRA_TEST_HOOKS
  diagnostics::SetLogUrls(command_line && command_line->HasSwitch("veyra-log-urls"));
#endif
  settings.log_severity = LOGSEVERITY_WARNING;
  settings.persist_session_cookies = true;
  CefString(&settings.locale) = "en-US";
  // The dark theme's --bg (#111016, ui/src/styles/tokens.css) avoids a white
  // flash behind the dark sidebar before paint.
  settings.background_color = CefColorSetARGB(255, 0x11, 0x10, 0x16);
}

}  // namespace veyra
