#include "app/core/settings.h"

#include <filesystem>
#include <string>
#include <system_error>

#include "app/platform/paths.h"

namespace veyra {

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
    CefString(&settings.root_cache_path) = root;
    // Phase 1: a single "Default" profile (multiple profiles: PRF-001).
    CefString(&settings.cache_path) = root + kSep + "Default";
    // Chromium's own session restore re-creates every tab browser of the last
    // run as a stray window (they pile up as duplicate tabs). Veyra restores
    // sessions itself (SES-001), so Chromium's session files are discarded.
    std::error_code ec;
    std::filesystem::remove_all(
        std::filesystem::u8path(root + kSep + "Default" + kSep + "Sessions"), ec);
    // Veyra keeps history in its own database (HIS-001); Chromium's copies
    // would ignore Veyra's deletes and "never record" sites (ARC-021). Saving
    // is switched off at startup (veyra_app.cc); old files are removed here.
    for (const char* name :
         {"History", "History-journal", "Top Sites", "Top Sites-journal",
          "Shortcuts", "Shortcuts-journal", "Network Action Predictor",
          "Network Action Predictor-journal"}) {
      std::filesystem::remove(
          std::filesystem::u8path(root + kSep + "Default" + kSep + name), ec);
    }
    CefString(&settings.log_file) = root + kSep + "veyra_debug.log";
  }
  settings.log_severity = LOGSEVERITY_WARNING;
  settings.persist_session_cookies = true;
  CefString(&settings.locale) = "en-US";
  // Ink (#13121A) avoids a white flash behind the dark sidebar before paint.
  settings.background_color = CefColorSetARGB(255, 0x13, 0x12, 0x1A);
}

}  // namespace veyra
