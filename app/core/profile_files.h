// Chromium files Veyra removes from a profile directory before the profile's
// request context starts (ARC-021, PRIV-022). No CEF: unit tested in
// tests/unit/profile_files_test.cc.

#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace veyra {

// Names (files or folders, relative to the profile directory) of Chromium's
// copies of what Veyra keeps itself, or of browsing records Veyra's deletes
// would not reach:
//   - session restore files ("Sessions", "Sessions_Encrypted"): Veyra restores
//     sessions itself (SES-001); Chromium's own files re-created every tab of
//     the last run as stray windows and hold the URLs of every open tab;
//   - history databases ("History", "Top Sites", "Shortcuts", "Network Action
//     Predictor"): saving is off (history.saving_disabled), old copies go;
//   - "Favicons": Chromium's favicon database maps the full address of every
//     visited page (search queries included) to its icon even with history
//     saving off; Veyra never reads it (its favicons come from the tabs).
const std::vector<std::string_view>& ChromiumProfileFilesToRemove();

// Removes every entry of ChromiumProfileFilesToRemove() (with SQLite's
// "-journal" / "-wal" / "-shm" files) from |profile_dir| (UTF-8). Returns how
// many files or folders were removed. Never follows a name outside the folder.
int CleanChromiumProfileFiles(const std::string& profile_dir);

}  // namespace veyra
