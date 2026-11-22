// Install layout and launch state machine (PLT-006, UPD-001, UPD-004,
// ADR-0004). No CEF dependency; the decision logic is a pure function, unit
// tested in tests/unit/update_install_state_test.cc, and run by the launcher
// (app/launcher/) at every start.
//
// Per-user install, no admin rights (PLT-006):
//   %LOCALAPPDATA%\Programs\Veyra\        install root
//     veyra.exe                           launcher (no CEF; also installer/uninstaller)
//     install.state                       written by the launcher only (this file's format)
//     pending                             written by the browser only: staged version
//     app\<version>\                      complete version folders (veyra.exe = CEF
//                                         bootstrap, veyra.dll, libcef.dll, ...)
//     health\<version>                    written by the browser once a version runs fine
//     update\                             browser download staging
// User data stays in %LOCALAPPDATA%\Veyra\User Data (never touched by updates).
//
// One writer per file: the launcher owns install.state, the browser owns
// pending and health\, so the two never race on a file. The browser holds a
// named mutex while running (InstanceMutexName); the launcher neither applies
// a pending update nor counts a trial launch while it exists.

#pragma once

#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace veyra::update {

inline constexpr char kInstallStateFile[] = "install.state";
inline constexpr char kPendingFile[] = "pending";
inline constexpr char kAppDir[] = "app";
inline constexpr char kHealthDir[] = "health";
inline constexpr char kStagingDir[] = "update";
// A version that was launched this many times without reporting healthy is
// rolled back (crash loop, UPD-004).
inline constexpr int kMaxTrialLaunches = 3;
inline constexpr size_t kMaxSkipped = 20;

struct InstallState {
  std::string current;   // Version launched by default.
  std::string previous;  // N-1, kept for rollback ("" = none).
  std::string trial;     // Version on probation since it was applied ("" = none).
  int trial_launches = 0;
  std::vector<std::string> skipped;  // Rolled back: never staged or applied again.

  bool IsSkipped(std::string_view version) const;
};

// "key<TAB>value" lines; unknown keys ignored, invalid versions dropped.
std::string SerializeInstallState(const InstallState& state);
InstallState ParseInstallState(std::string_view text);

// The browser's "pending" file: "version<TAB><version>\n".
std::string SerializePending(std::string_view version);
std::optional<std::string> ParsePending(std::string_view text);

struct LaunchInputs {
  InstallState state;
  std::optional<std::string> pending;  // Content of the pending file, if any.
  bool browser_running = false;        // The instance mutex exists.
  std::function<bool(const std::string&)> is_complete;  // app\<v> is complete.
  std::function<bool(const std::string&)> is_healthy;   // health\<v> exists.
};

struct LaunchDecision {
  InstallState state;            // To persist (if state_changed).
  bool state_changed = false;
  bool consume_pending = false;  // Delete the pending file.
  std::string launch;            // Version to start ("" = nothing runnable).
  std::vector<std::string> log;  // Human-readable events ("applied 0.2.0", ...).
  // Version folders that must stay on disk; everything else in app\ may go.
  std::vector<std::string> keep;
};

LaunchDecision DecideLaunch(const LaunchInputs& in);

// Name of the named mutex the running browser holds for |install_root|
// (stable for a given path, case-insensitive on Windows).
std::string InstanceMutexName(std::string_view install_root);

}  // namespace veyra::update
