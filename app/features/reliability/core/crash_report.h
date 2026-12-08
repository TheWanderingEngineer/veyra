// Crash reports the user can save and send by hand (REL-011). Pure C++ (no
// CEF), unit tested in tests/unit/crash_report_test.cc.
//
// A report is a zip (stored, no compression: minidumps are what the space
// goes to, and a plain format keeps the writer small and dependable) with:
//   report.txt   Veyra version, OS, crash time, which process crashed, the
//                exception, the crash keys and every module's build id
//                (for symbolizing later);
//   log.txt      the last ~300 lines of the debug log with every URL cut
//                down to its scheme and the user's home folder replaced
//                by "~";
//   <name>.dmp   the Crashpad minidump itself.
// Nothing is uploaded anywhere (PRIV-001): the user saves the file.
//
// "Seen" bookkeeping for the one-time notice: <root>/Veyra/crash_notice.txt
// holds the newest dump time the user was already told about.
//
// Covers: REL-011

#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "app/features/reliability/core/minidump_info.h"

namespace veyra::reliability {

inline constexpr size_t kReportLogLines = 300;
// Crashpad keeps dumps in these subfolders of its database: reports/
// (Windows) and new/, pending/, completed/ (macOS). Only these are read.
inline constexpr const char* kCrashDumpFolders[] = {"reports", "new", "pending", "completed"};

uint32_t Crc32(std::string_view data, uint32_t crc = 0);

struct ZipEntry {
  std::string name;  // '/' separators, no leading '/'.
  std::string data;
  int64_t time_ms = 0;  // Wall clock; 0: 1980-01-01.
};
// A complete zip archive (method 0 "stored", UTF-8 names). Entries over
// 4 GB are not supported (crash reports are far smaller).
std::string BuildZip(const std::vector<ZipEntry>& entries);
// Reads back an archive written by BuildZip (stored entries only), checking
// every CRC. For tests and for verifying a written report.
bool ReadZip(std::string_view zip, std::vector<ZipEntry>* out);

// Every URL in |line| ("scheme://...") cut to "scheme://…", and |home| (the
// user's home folder, either slash style) replaced by "~".
std::string RedactLogLine(std::string_view line, std::string_view home);
// The last |max_lines| lines of |log|, each redacted.
std::string RedactedLogTail(std::string_view log, std::string_view home,
                            size_t max_lines = kReportLogLines);

// Which debug log is the one of the run that crashed at |crash_ms|. The log
// is rotated at every start (REL-007), so |log_mtimes_ms| holds the last
// write time of veyra_debug.log (index 0: this run, which started at
// |run_start_ms|), veyra_debug.1.log (the run before), .2 ...; 0 = missing.
// A crash during this run: 0. A crash of Veyra itself (|browser|) ended its
// run, so its log is the newest one last written by then (a few seconds of
// slack: child processes log their way out); another process's crash (a
// page, the GPU) did not, so its run's log is the oldest one still written
// after it (the runs before ended earlier). -1: that run's log is no longer
// kept.
int PickCrashLog(int64_t crash_ms, bool browser, int64_t run_start_ms,
                 const std::vector<int64_t>& log_mtimes_ms);

struct CrashReportInput {
  std::string veyra_version;
  std::string engine;    // "CEF 158.0.3 / Chromium 158.0.8127.18"
  std::string host_os;   // The OS now (the dump has the one at crash time).
  std::string dump_name;
  uint64_t dump_bytes = 0;
  int64_t dump_time_ms = 0;  // File time; used when the dump has none.
  MinidumpInfo dump;
  bool dump_parsed = false;
  std::vector<std::string> notes;  // Extra lines (feature toggles, ...).
};
std::string CrashReportText(const CrashReportInput& in);

// "Veyra crash report 2026-12-08 14-03.zip" (local time of the crash).
std::string CrashReportFileName(int64_t time_ms);
// "2026-12-08 14:03:12 (UTC+01:00)"-like local time text.
std::string FormatLocalTime(int64_t time_ms);

// crash_notice.txt: "seen <ms>\n". 0 when absent or unreadable.
int64_t ParseSeenMarker(std::string_view text);
std::string SerializeSeenMarker(int64_t seen_ms);

}  // namespace veyra::reliability
