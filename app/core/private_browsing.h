// Private browsing helpers without CEF (INC-001, INC-003): the private
// marker for internal pages, window titles, and the profile snapshot / token
// scan used by the --veyra-private-test disk check.
//
// Unit tested in tests/unit/private_browsing_test.cc.

#pragma once

#include <cstdint>
#include <filesystem>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace veyra {

// Adds a boolean `data-private` attribute to the first <html> start tag of
// |html| (internal pages served to a private window), so the page is tinted
// before its scripts run. Returns |html| unchanged if there is no <html> tag
// or it is already marked.
std::string MarkHtmlPrivate(std::string html);

// Window title for the active tab: "<title> - Veyra", "Veyra" without a
// title, with " (Private)" appended in private windows (INC-003).
std::string WindowTitle(std::string_view tab_title, bool is_private);

// One file of a directory snapshot.
struct FileStamp {
  uint64_t size = 0;
  int64_t mtime = 0;  // filesystem clock ticks; only compared for equality.
  bool operator==(const FileStamp& o) const {
    return size == o.size && mtime == o.mtime;
  }
};

// Relative path (generic '/' form) -> stamp, regular files only.
using DirSnapshot = std::map<std::string, FileStamp>;

// Snapshots every regular file below |root|. Paths whose relative form
// equals one of |exclude| (e.g. the debug log) are skipped. Unreadable
// entries are skipped silently (files may vanish while Chromium runs).
DirSnapshot SnapshotDirectory(const std::filesystem::path& root,
                              const std::vector<std::string>& exclude = {});

struct SnapshotDiff {
  std::vector<std::string> added;
  std::vector<std::string> removed;
  std::vector<std::string> modified;
  bool empty() const { return added.empty() && removed.empty() && modified.empty(); }
};

// What changed from |before| to |after| (sorted paths).
SnapshotDiff DiffSnapshots(const DirSnapshot& before, const DirSnapshot& after);

// True if |file| contains |token| as ASCII/UTF-8 bytes or as UTF-16LE (how
// Chromium stores some localStorage keys). Files above |max_bytes| are
// skipped (false). |token| must be ASCII.
bool FileContainsToken(const std::filesystem::path& file,
                       std::string_view token,
                       uint64_t max_bytes = 256ull * 1024 * 1024);

// Every file below |root| (relative paths) that contains |token|, except
// the |exclude| paths.
std::vector<std::string> FindToken(const std::filesystem::path& root,
                                   std::string_view token,
                                   const std::vector<std::string>& exclude = {});

// Files (relative to the user data root) that the NORMAL profile adds or
// rewrites on its own timers while it sits idle on the new tab page: seen in
// a run with no private window at all (CEF 158). None of them can hold
// private data (the private profile has no directory); the token scan still
// covers their contents.
bool IsKnownIdleWrite(std::string_view path);

// A JSON document flattened to "a.b.c" -> serialized leaf value.
using FlatJson = std::map<std::string, std::string>;
// Keys added, removed or changed between |before| and |after| (sorted).
std::vector<std::string> ChangedKeys(const FlatJson& before, const FlatJson& after);
// "Local State" (installation-wide prefs) keys that change whenever any
// window or tab opens, private or not: counters and a profile attribute, no
// browsing data. Chrome updates the same keys in incognito.
bool IsAllowedLocalStateChange(std::string_view key_path);

}  // namespace veyra
