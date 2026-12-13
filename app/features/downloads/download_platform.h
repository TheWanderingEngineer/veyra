// OS integration for the downloads feature: default folder, open / show in
// folder, Mark-of-the-Web repair (DL-003) and taskbar progress (DL-006).
// Paths are UTF-8. Windows is implemented; macOS has the basics (open via
// /usr/bin/open), Linux is not a target.

#pragma once

#include <cstdint>
#include <string>

namespace veyra::downloads::platform {

// The user's Downloads folder (FOLDERID_Downloads / ~/Downloads); empty if
// unknown. Blocking (file thread).
std::string DefaultDownloadsDir();

// Opens |path| with its default application / shows it selected in the file
// manager (or opens |path| itself if it is a folder). Run on a short-lived
// background thread; return false only if the request could not be started.
bool OpenFile(const std::string& path);
bool ShowInFolder(const std::string& path);

enum class ZoneResult {
  kAlreadyPresent,  // Chromium (or someone) already marked the file.
  kWritten,         // Veyra wrote |contents|.
  kFailed,
  kUnsupported,     // Not Windows (macOS quarantine is Chromium's job).
};

// Makes sure |path| has a Zone.Identifier stream. Writes |contents| if the
// stream is missing, or if |strip_urls| and the existing stream records URLs
// (private-window downloads keep no browsing data on disk). Blocking.
ZoneResult EnsureZoneIdentifier(const std::string& path, const std::string& contents,
                                bool strip_urls);
// Current Zone.Identifier contents ("" if none). Blocking.
std::string ReadZoneIdentifier(const std::string& path);
// True when Chromium marked |path| as downloaded from the internet
// (Windows: a Zone.Identifier stream; macOS: com.apple.quarantine). Chromium
// does that when the download completes. Blocking.
bool HasSourceMark(const std::string& path);

// Taskbar progress of the top-level window that contains |child| (a native
// browser window handle). UI thread only.
enum class TaskbarState { kNone, kNormal, kPaused, kIndeterminate };
void* RootWindowOf(void* child);
void SetTaskbarProgress(void* root_window, TaskbarState state, int64_t done, int64_t total);
// Releases the taskbar COM object (UI thread, at shutdown).
void ShutdownTaskbar();

}  // namespace veyra::downloads::platform
