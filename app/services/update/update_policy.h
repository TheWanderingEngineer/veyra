// Update client policy (UPD-001, UPD-005, UPD-006): when to check, quiet
// failure with backoff, what a manifest offer means, why updates are off,
// and the small state file (<user data root>/Veyra/update.state). No CEF
// dependency (tests/unit/update_policy_test.cc). The HTTP and file work is
// app/features/update/update_client.cc.

#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "app/services/update/manifest.h"
#include "app/services/update/version.h"

namespace veyra::update {

inline constexpr int64_t kMinute = 60 * 1000;
inline constexpr int64_t kHour = 60 * kMinute;

struct Schedule {
  // Every launch checks once this long after startup (0.2.9: the owner wants
  // a check after each launch; before, a launch within 6 h of the last check
  // waited for the 6 h interval). A few seconds keep the first paint and the
  // session restore free of it, yet a copy that runs only for a minute still
  // finds the update (the Mac stayed on 0.2.3 with 3 minutes). Build-folder
  // copies never check.
  int64_t first_delay = 4 * 1000;
  int64_t interval = 6 * kHour;     // UPD-001: default every 6 h.
  int64_t retry_base = 15 * kMinute;  // After a failure: 15 min, 30, 60, ...
  int64_t retry_max = 6 * kHour;
};

// Persistent client state (process-wide, one file per user data root).
struct ClientState {
  std::string feed_url;  // "" = no update server configured: updates off.
  Channel channel = Channel::kStable;
  bool auto_check = true;
  int64_t last_check = 0;    // ms: last successful check.
  int64_t last_attempt = 0;  // ms: last check, successful or not.
  int failures = 0;          // Consecutive failed checks.
  std::string last_error;    // "" when the last check worked.
};

std::string SerializeClientState(const ClientState& state);
ClientState ParseClientState(std::string_view text);

// Delay after a failed check number |failures| (1 = first failure).
int64_t RetryDelay(const Schedule& schedule, int failures);

// Milliseconds until the next automatic check (>= 0), or -1 when automatic
// checks are off. |startup| is when the process started; the first check is
// never earlier than startup + first_delay. Each run checks once at
// startup + first_delay whatever the last run did (no attempt between
// |startup| and |now| yet: the launch check), then every interval after the
// last check, or after the backoff delay while checks fail.
int64_t NextCheckDelay(const ClientState& state, const Schedule& schedule, int64_t now,
                       int64_t startup);

// kTranslocated / kNotWritable: macOS only, a kind of "not installed" (the
// copy cannot replace itself where it runs; mac_install.h).
enum class OffReason {
  kNone,
  kNotInstalled,
  kNoFeed,
  kNoKey,
  kUnsupported,
  kTranslocated,  // App Translocation or a read-only volume (the disk image)
  kNotWritable,   // The folder holding Veyra.app is not writable by this user
};
std::string_view OffReasonName(OffReason reason);
// In priority order: unsupported platform, not installed, no key, no feed.
// |not_installed| is the reason reported when !installed (kNotInstalled,
// or on macOS kTranslocated / kNotWritable).
OffReason ComputeOffReason(bool supported, bool installed, bool has_keys,
                           std::string_view feed_url,
                           OffReason not_installed = OffReason::kNotInstalled);
std::string OffMessage(OffReason reason);

// The version this copy reports (about page, update checks). Normally the
// compiled VEYRA_VERSION. In builds with VEYRA_UPDATE_TEST_HOOKS
// (|allow_override|) a file "veyra-version-override" next to the executable
// may name another version: the end-to-end test packages one build as two
// versions that way (tests/update/update_e2e.ps1). Release builds ignore it.
inline constexpr char kVersionOverrideFile[] = "veyra-version-override";
std::string RunningVersion(std::string_view compiled, const std::string& exe_path,
                           bool allow_override);

enum class Offer {
  kUpToDate,       // Not newer than the running version.
  kSkipped,        // Newer, but rolled back before (crash loop).
  kAlreadyStaged,  // Newer and already downloaded: waiting for restart.
  kInstall,        // Newer: download, verify, unpack.
};
Offer EvaluateOffer(const Version& offered, const Version& running,
                    const std::vector<std::string>& skipped, std::string_view staged);

}  // namespace veyra::update
