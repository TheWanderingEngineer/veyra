// Import from Chromium browsers (IMP-001, IMP-002, IMP-003): Google Chrome, Microsoft Edge and Brave keep the same
// files in each profile folder, so one reader serves all three:
//   <User Data>/Local State          JSON: profile.info_cache {"Default": {"name": "Person 1"}, ...}
//   <User Data>/<profile>/Bookmarks  JSON: roots.bookmark_bar / other / synced, nodes {type, name, url, date_added,
//                                    children}; times are microseconds since 1601-01-01 UTC, as decimal strings
//   <User Data>/<profile>/History    SQLite: urls(id, url, title, ...), visits(url, visit_time, transition)
//   <User Data>/<profile>/Web Data   SQLite: keywords(short_name, keyword, url, prepopulate_id, ...)
//
// Rules: Veyra only READS these files, and SQLite files only through a private copy (the browser may be running and
// holds them open; a copy also never touches its locks or WAL). Passwords are never read: Chrome's store is encrypted
// for Chrome itself (App-Bound Encryption on Windows, the login keychain on the Mac, which would prompt); the user
// exports a CSV from Chrome instead and Veyra's CSV importer (PWD-005) reads that.
//
// Where the browsers live (KnownBrowsers): Windows %LOCALAPPDATA%\Google\Chrome\User Data, ...\Microsoft\Edge\User
// Data, ...\BraveSoftware\Brave-Browser\User Data; macOS ~/Library/Application Support/Google/Chrome, .../Microsoft
// Edge, .../BraveSoftware/Brave-Browser. Tests pass their own folder (fixture profiles) instead.
//
// No CEF; unit tested in tests/unit/import_chromium_test.cc.

#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "app/features/bookmarks/core/netscape_html.h"

namespace veyra::importer {

// One browser that may be installed.
struct BrowserSpec {
  std::string id;         // "chrome" | "edge" | "brave"
  std::string name;       // "Chrome" | "Edge" | "Brave"
  std::string user_data;  // Its "User Data" folder (UTF-8, absolute).
};

// The browsers Veyra knows, with their folders for this computer. |base| is %LOCALAPPDATA% on Windows and
// ~/Library/Application Support on the Mac; |mac| picks the layout. Tests pass a fixture folder as |base|.
std::vector<BrowserSpec> KnownBrowsers(const std::string& base, bool mac);

// One profile of a browser that has something to import.
struct SourceProfile {
  std::string browser;       // BrowserSpec::id
  std::string browser_name;  // BrowserSpec::name
  std::string dir;           // The profile's folder (UTF-8, absolute).
  std::string dir_name;      // "Default", "Profile 1", ...
  std::string name;          // The name the browser shows ("Person 1", "Work"); dir_name when unknown.
  bool bookmarks = false;    // A Bookmarks file exists.
  bool history = false;      // A History file exists.
  bool engines = false;      // A Web Data file exists.
};

// Profiles of the browsers in |browsers| whose User Data folder exists: those Local State lists (in its order), then
// any other "Default" / "Profile N" folder holding a Bookmarks or History file. At most 50 per browser. Reads only
// Local State and the folder listing.
std::vector<SourceProfile> DetectProfiles(const std::vector<BrowserSpec>& browsers);

// Chromium's time (microseconds since 1601-01-01 UTC) as milliseconds since the Unix epoch; 0 for 0 / invalid.
int64_t ChromiumTimeToUnixMs(int64_t chromium_us);

// ---- Bookmarks
struct ParsedBookmarks {
  bool ok = false;           // The file parsed and has a "roots" object.
  std::string error;         // Why not (for the report).
  // The three roots' contents (veyra::bookmarks::ImportedNode trees; folder nodes have children).
  std::vector<bookmarks::ImportedNode> bar, other, mobile;
  int bookmarks = 0;         // Bookmarks kept (URLs Veyra can store).
  int folders = 0;
  int skipped = 0;           // Not bookmarkable (javascript:, chrome://, ...), too deep or over the limit.
};
// Parses a "Bookmarks" file's contents. At most |max_nodes| nodes are kept; folders nested deeper than
// bookmarks::kMaxDepth - 2 are flattened into the deepest allowed one (their bookmarks kept).
ParsedBookmarks ParseChromiumBookmarks(std::string_view json, size_t max_nodes = 100000);

// ---- History
struct ChromiumVisit {
  std::string url;
  std::string title;
  int64_t time_ms = 0;  // Unix ms.
  bool typed = false;   // Typed into the address bar (or a bookmark / keyword): counts as typed in Veyra.
};
struct ParsedHistory {
  bool ok = false;
  std::string error;
  std::vector<ChromiumVisit> visits;  // Newest first.
  int skipped = 0;                    // URLs Veyra never records (chrome://, data:, too long, ...).
};
// Reads the visits of a History database, newest first, at most |max_visits|, none older than |since_ms| (Unix ms;
// 0: all). |db_path| must be Veyra's own copy (opened read-only).
ParsedHistory ReadChromiumHistory(const std::string& db_path, int64_t since_ms, size_t max_visits = 200000);

// ---- Search engines
struct ChromiumEngine {
  std::string name;
  std::string keyword;
  std::string url_template;  // With "%s" where the search terms go.
};
struct ParsedEngines {
  bool ok = false;
  std::string error;
  std::vector<ChromiumEngine> engines;  // The user's own engines only (not the browser's built-in or auto-added ones).
};
// Reads the user's own search engines of a "Web Data" database (Veyra's copy). URL templates must be http(s) and
// contain {searchTerms}, which becomes %s; other Chromium template parameters are dropped. At most 50.
ParsedEngines ReadChromiumEngines(const std::string& db_path);

// Copies |src| (and its -wal file if present) to |dest| so it can be opened read-only while the browser
// keeps the original open. False if |src| cannot be read. Never modifies |src|.
bool CopyDatabase(const std::string& src, const std::string& dest, std::string* error = nullptr);

}  // namespace veyra::importer
