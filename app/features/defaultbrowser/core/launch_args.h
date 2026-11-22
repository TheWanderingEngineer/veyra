// What a launch of veyra.exe asks for: the URLs and files on its command line
// and the few switches that matter to an already running instance. Used on a
// fresh start (URLs open as tabs) and when a second launch hands its
// arguments to the running instance (CefBrowserProcessHandler::
// OnAlreadyRunningAppRelaunch). Pure C++, no CEF (tests/unit/
// defaultbrowser_launch_args_test.cc).
//
// Command-line arguments come from anywhere (a link clicked in another app, a
// file double-clicked in Explorer, a script), so each one is validated:
//   - http:// and https:// URLs with a host, and file: URLs, are opened;
//   - an existing local file or folder (absolute, or relative to the
//     launch's current directory) becomes a file:/// URL;
//   - host-like text without a scheme ("example.com", "localhost:8080")
//     becomes a URL like the address bar does (https://, or http:// for
//     local names, OMN-015), never a search;
//   - everything else is refused: veyra:// (internal pages), javascript:,
//     data:, chrome:, about:, view-source:, ftp:, mailto:, ..., unknown
//     schemes, missing files, control characters, oversized arguments.
// Covers: ONB-003 (opening handed-over links and files), SEC-006 (no internal
// pages or script URLs from outside).

#pragma once

#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace veyra::launch {

inline constexpr size_t kMaxArgumentLength = 8192;
// More URLs than this in one launch are dropped (a runaway script).
inline constexpr size_t kMaxUrls = 50;
inline constexpr size_t kMaxProfileLength = 128;

// The switches a launch understands besides URLs.
inline constexpr char kProfileSwitch[] = "veyra-profile";
inline constexpr char kPrivateWindowSwitch[] = "veyra-private-window";
inline constexpr char kNewWindowSwitch[] = "veyra-new-window";

struct LaunchInput {
  std::vector<std::string> arguments;  // Positional (non-switch) arguments.
  std::string current_directory;       // Of the launching process.
  std::string profile;                 // --veyra-profile value (may be empty).
  bool private_window = false;         // --veyra-private-window
  bool new_window = false;             // --veyra-new-window
  // Started by the Default Apps open command ("--single-argument %1": a link
  // or a file from another app). Such a launch never carries switches of its
  // own, so any switch seen is ignored: it can only be a link that looked
  // like one (Chromium forwards "--single-argument --x" to the running
  // instance as the switch --x).
  bool from_shell = false;
};

struct LaunchRequest {
  std::vector<std::string> urls;     // Validated, in command-line order.
  std::vector<std::string> refused;  // One short reason per refused argument.
  std::string profile;               // Empty: the Default profile.
  bool private_window = false;
  bool new_window = false;
  bool from_shell = false;
};

// Returns true if |path| names an existing file or folder.
using PathExists = std::function<bool(const std::string& path)>;

// The URL for one argument, or "" (and |why| set) if it is refused.
std::string UrlForArgument(std::string_view argument, std::string_view current_directory,
                           const PathExists& exists, std::string* why);

LaunchRequest ParseLaunch(const LaunchInput& input, const PathExists& exists);

// "C:\dir\a b#1.html" -> "file:///C:/dir/a%20b%231.html";
// "\\server\share\x" -> "file://server/share/x"; "/home/x" -> "file:///home/x".
// Characters outside the URL-safe set are percent-encoded (UTF-8 bytes).
std::string FilePathToUrl(std::string_view absolute_path);

// "C:\x", "C:/x", "\\server\share" (Windows) or "/x" (POSIX).
bool IsAbsolutePath(std::string_view path);

}  // namespace veyra::launch
