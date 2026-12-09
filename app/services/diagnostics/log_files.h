// Local diagnostics logging helpers (CEF-free, unit tested in
// tests/unit/diagnostics_log_test.cc).
//
// REL-007: the debug log (<user data root>/veyra_debug.log, written by
// Chromium's logging at WARNING and above, CefSettings.log_file) never
// contains URLs, page titles or queries at the default level; code that
// would log a URL logs RedactUrl(url) instead. --veyra-log-urls (tests,
// debugging only) turns redaction off for this run. Chromium's logging
// starts the file over at every start, so app/core/settings.cc rotates it at
// every start (RotateLogFile with max_bytes 1): veyra_debug.log ->
// veyra_debug.1.log -> veyra_debug.2.log, the logs of this run and the two
// before it (a crash report needs the one of the run that crashed, REL-011).
// A run's log grows by a few KB to MB at the WARNING level. Documented in
// docs/DIAGNOSTICS.md.
//
// Covers: REL-007

#pragma once

#include <cstdint>
#include <string>
#include <string_view>

namespace veyra::diagnostics {

inline constexpr uint64_t kLogRotateBytes = 12ull * 1024 * 1024;
inline constexpr int kLogFilesKept = 2;  // Rotated files besides the current one.

// Process-wide switch (set once at startup from --veyra-log-urls).
void SetLogUrls(bool enabled);
bool LogUrlsEnabled();

// What may appear in the debug log for |url|: its scheme only ("https://…"),
// internal pages in full minus query and fragment ("veyra://settings/"),
// "<empty>" for an empty string. With SetLogUrls(true) the URL itself.
std::string RedactUrl(std::string_view url);

// The rotated file name for |index| (1, 2, ...): "veyra_debug.log" ->
// "veyra_debug.1.log".
std::string RotatedLogPath(const std::string& path, int index);

// If |path| is at least |max_bytes| long, shifts the rotated files up by
// one (dropping the oldest beyond |keep|) and renames |path| to index 1.
// A file that is in use by another process (on Windows: the log of a
// running Veyra) cannot be renamed and is left alone. Returns true if it
// rotated.
bool RotateLogFile(const std::string& path, uint64_t max_bytes = kLogRotateBytes,
                   int keep = kLogFilesKept);

// Total size of |path| and its rotated files.
uint64_t LogFilesSize(const std::string& path, int keep = kLogFilesKept);

}  // namespace veyra::diagnostics
