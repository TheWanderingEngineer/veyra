// Lists the extensions installed in a profile by reading Chromium's own
// profile data (CEF has no extension-listing API in Chrome style).
// Covers: EXT-002 (list), EXT-003 (toolbar actions/popups)

#pragma once

#include <string>
#include <vector>

namespace veyra {

struct ExtensionInfo {
  std::string id;             // 32-char extension id.
  std::string name;           // Localized display name.
  std::string popup_url;      // chrome-extension://<id>/<popup> or empty.
  std::string icon_data_url;  // data:image/png;base64,... or empty.
  // chrome-extension://<id>/<options page> (options_ui.page or options_page)
  // or empty (EXT-011: the button's menu offers "Options" only then).
  std::string options_url;
  bool enabled = true;

  bool operator==(const ExtensionInfo&) const = default;
};

// Reads <profile_dir>/Secure Preferences (+ each extension's manifest,
// locales and icon). Skips component/built-in extensions. Performs file I/O:
// call on a CEF file thread, not the UI thread.
std::vector<ExtensionInfo> ScanInstalledExtensions(const std::string& profile_dir);

}  // namespace veyra
