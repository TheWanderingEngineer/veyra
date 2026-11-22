// Filter-list update policy (SHLD-003): when to check, which conditional
// headers to send, what to do with a response, and the small key/value state
// file that remembers it. No CEF dependency (unit tested:
// tests/unit/shields_list_update_test.cc). The HTTP part is
// app/features/shields/list_updater.cc (CefURLRequest).

#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace veyra::shields {

inline constexpr int64_t kMinute = 60 * 1000;
inline constexpr int64_t kHour = 60 * kMinute;
// First check no sooner than this after startup (keeps short test runs and the
// idle privacy capture quiet, and startup work light).
inline constexpr int64_t kFirstCheckDelay = 5 * kMinute;
inline constexpr int64_t kUpdateInterval = 24 * kHour;
// After a failed check (offline, server error) try again sooner.
inline constexpr int64_t kRetryInterval = 1 * kHour;

// Persistent per-list update state.
struct ListUpdateState {
  bool enabled = true;
  bool downloaded = false;     // An update replaced the bundled snapshot.
  std::string etag;            // Of the downloaded copy.
  std::string last_modified;   // Of the downloaded copy (HTTP date string).
  int64_t updated = 0;         // ms: when the downloaded copy was fetched.
  std::string error;           // Last update error ("" = last check fine).
};

struct UpdateState {
  bool auto_update = true;
  int64_t last_check = 0;    // ms: last check where every list succeeded.
  int64_t last_attempt = 0;  // ms: last check, successful or not.
  std::map<std::string, ListUpdateState, std::less<>> lists;
};

// Milliseconds until the next automatic check (>= 0), or -1 when automatic
// updates are off. |startup| is when the process started.
int64_t NextCheckDelay(const UpdateState& state, int64_t now, int64_t startup);

// Conditional request headers for a list: If-None-Match / If-Modified-Since,
// only for a downloaded copy (the bundled snapshot is always replaced by a
// full download).
std::vector<std::pair<std::string, std::string>> ConditionalHeaders(
    const ListUpdateState& list);

enum class FetchOutcome {
  kNotModified,  // 304: keep the current copy.
  kUpdated,      // 200 with a plausible list: replace the copy.
  kFailed,       // Anything else: keep the last good copy (SHLD-003).
};

struct FetchDecision {
  FetchOutcome outcome = FetchOutcome::kFailed;
  std::string error;  // For kFailed, a short user-visible reason.
};

// |status| is the HTTP status (0 for a network error), |network_error| a
// description of a transport failure ("" if none).
FetchDecision EvaluateFetch(int status, std::string_view body,
                            std::string_view network_error);

// The key/value state file (one "key<TAB>value" per line). Tabs, CR and LF
// inside values are replaced with spaces.
std::string SerializeUpdateState(const UpdateState& state);
UpdateState ParseUpdateState(std::string_view text);

}  // namespace veyra::shields
