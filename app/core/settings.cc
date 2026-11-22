#include "app/core/settings.h"

#include <algorithm>
#include <filesystem>
#include <string>
#include <system_error>

#include "app/platform/paths.h"

namespace veyra {

void CleanChromiumProfileFiles(const std::string& profile_dir) {
  if (profile_dir.empty()) return;
  const std::filesystem::path dir = std::filesystem::u8path(profile_dir);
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
    // One separator style, no trailing separator: CEF checks that every
    // profile's cache_path is a child of root_cache_path by comparing paths,
    // and "C:/x" vs "C:\x\Profile-a" fails that check, silently turning the
    // profile into in-memory storage.
#if defined(OS_WIN)
    std::replace(root.begin(), root.end(), '/', '\\');
#endif
    while (root.size() > 3 && root.back() == kSep) root.pop_back();
    CefString(&settings.root_cache_path) = root;
    // The Default profile is the global request context (PRF-001). Other
    // profiles live in sibling directories under the same root, each with
    // its own request context (app/core/profile_hub.h, ADR-0011).
    CefString(&settings.cache_path) = root + kSep + "Default";
    CleanChromiumProfileFiles(root + kSep + "Default");
    CefString(&settings.log_file) = root + kSep + "veyra_debug.log";
  }
  settings.log_severity = LOGSEVERITY_WARNING;
  settings.persist_session_cookies = true;
  CefString(&settings.locale) = "en-US";
  // Ink (#13121A) avoids a white flash behind the dark sidebar before paint.
  settings.background_color = CefColorSetARGB(255, 0x13, 0x12, 0x1A);
}

}  // namespace veyra
