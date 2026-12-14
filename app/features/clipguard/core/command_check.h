// Clipboard command warning (SAFE-004, docs/adr/0018-clipboard-command-warning.md): the CEF-free rules.
//
//  - Check(): does a piece of copied text look like a command that runs a program, and does it carry the marks of
//    a "ClickFix" trick (a fake "verify you are human" page that puts a hidden command on the clipboard and tells
//    the user to paste it into Win+R, Run, Terminal or PowerShell)?
//      kDangerous  a shell / launcher / download-and-run primitive together with hiding or obfuscation (cmd variable
//                  calls, carets, %VAR:~n,m% substrings, -EncodedCommand, FromBase64String, hidden windows, numeric
//                  IP hosts, LOLBins fetching remote files, fake "I am not a robot" comments, base64 | bash, ...).
//                  The guard empties the clipboard and shows a red notice ("Put it back" restores it).
//      kCommand    downloads code from the internet and runs it, as legitimate installers do too
//                  (curl ... | bash, irm ... | iex): an amber notice, the clipboard stays.
//      kNone       everything else (prose, code, URLs, npm / pip / winget / brew / git / docker commands, ...).
//    Only the first kScanBytes of the text (after runs of spaces are collapsed and invisible characters dropped,
//    so padding cannot push a payload out of view) are looked at; text with more than kMaxCommandLines command
//    lines is a document, not a paste-into-Run payload: only a line that is kDangerous on its own flags it
//    ("in_long_text"; pasted into a terminal every line runs). Reason codes are for tests and
//    logs; the text itself is never logged.
//  - What the guard does with a verdict (Decide) and what the notice says (NoticeText).
//
// Unit tested in tests/unit/clipguard_test.cc. The glue: app/features/clipguard/clipguard_feature.cc.
#pragma once

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace veyra::clipguard {

// Profile prefs (Settings > Privacy and security > "Warn when a site copies a command").
inline constexpr char kEnabledPref[] = "clipguard.enabled";       // bool, default true
inline constexpr char kAllowedSitesPref[] = "clipguard.allowedSites";  // one host per line (tabs::ParseSiteList)

inline constexpr size_t kScanBytes = 8192;
inline constexpr size_t kMaxInputBytes = 4 * 1024 * 1024;  // longer text is not looked at (kNone)
inline constexpr size_t kMaxCommandLines = 20;

enum class Level { kNone = 0, kCommand = 1, kDangerous = 2 };

struct Verdict {
  Level level = Level::kNone;
  // Short static codes ("var_call", "encoded_command", "download_exec", ...), in the order found.
  std::vector<std::string_view> reasons;
  bool Has(std::string_view reason) const;
};

Verdict Check(std::string_view text);
const char* LevelName(Level level);

// ---- the guard's decision ----

struct GuardInput {
  Level level = Level::kNone;
  bool enabled = true;         // the profile's clipguard.enabled
  bool site_allowed = false;   // the page's host is on clipguard.allowedSites
};
enum class Action {
  kNothing,      // nothing to warn about, the setting is off, or the site is allowed (kCommand only)
  kWarn,         // amber notice, clipboard left alone
  kClearAndWarn  // clipboard emptied, red notice
};
Action Decide(const GuardInput& in);

// Pages the guard watches: http(s) and file:// pages (internal veyra:// pages and others are Veyra's own).
bool IsWatchedPageUrl(std::string_view url);
// The site named in the notice: the page's host, lowercase, "www." dropped ("" for a file:// page). Never the full
// address.
std::string SiteLabel(std::string_view url);
// The notice text for |level| (kCommand / kDangerous; "" for kNone); an empty |site_label| reads "this page".
// |mac| names Terminal instead of Win+R / Run / PowerShell. Two lines (separated by '\n'): what happened, then
// what to do.
std::string NoticeText(Level level, std::string_view site_label, bool mac);

}  // namespace veyra::clipguard
