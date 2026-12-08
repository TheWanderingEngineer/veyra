// Reads what a crash report needs from a Crashpad minidump (REL-011):
// which process crashed (Crashpad's "ptype" annotation: browser, renderer,
// gpu-process, utility...), when, the OS it ran on, the exception, and
// the loaded modules with their build ids (CodeView RSDS: the GUID + age
// on Windows, the Mach-O LC_UUID on macOS) so a report can be symbolized
// later. Pure C++ (no CEF), unit tested in tests/unit/minidump_info_test.cc.
//
// Streams read (all optional; anything malformed is skipped, never trusted
// beyond the buffer): ModuleList (4), Exception (6), SystemInfo (7),
// MiscInfo (15, the process id) and MinidumpCrashpadInfo (0x43500001: the
// process annotations and each module's simple annotations and annotation
// objects, where Chromium's crash keys live).
//
// Covers: REL-011

#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace veyra::reliability {

struct MinidumpModule {
  std::string path;      // As the dump has it (full path).
  std::string debug_id;  // Breakpad style: GUID hex (upper case) + age, or empty.
  std::string debug_file;  // The PDB / module name of the CodeView record.
  uint64_t base = 0;
  uint32_t size = 0;
};

struct MinidumpInfo {
  int64_t time_ms = 0;        // Header time stamp (seconds resolution).
  std::string process_type;   // "browser", "renderer", "gpu-process", ... or empty.
  uint32_t pid = 0;
  bool has_exception = false;
  uint32_t exception_code = 0;
  uint64_t exception_address = 0;
  std::string os;             // "Windows 10.0.26200", "macOS 15.1.0 24B83", ...
  std::string cpu;            // "x86-64", "arm64", ...
  std::map<std::string, std::string> annotations;  // Process + module crash keys.
  std::vector<MinidumpModule> modules;
};

// False if |data| is not a minidump (bad signature or a header that does
// not fit). A truncated or partly damaged dump still returns what it could
// read.
bool ParseMinidump(std::string_view data, MinidumpInfo* out);

// "Browser", "Page", "Graphics (GPU)", ... for the user; |ptype| as the dump
// has it. An empty type is "A Veyra process".
std::string ProcessTypeLabel(std::string_view ptype);

// The browser process itself (the whole app went down), as opposed to a
// page, GPU or helper process Veyra recovers from.
bool IsBrowserProcessType(std::string_view ptype);

}  // namespace veyra::reliability
