// Filter-list update policy (SHLD-003): when to check, which conditional
// headers to send, what to do with a response, and the small key/value state
// file that remembers it. No CEF dependency (unit tested:
// tests/unit/shields_list_update_test.cc). The HTTP part is
// app/features/shields/list_updater.cc (CefURLRequest).

#pragma once

#include <cstdint>
#include <map>
#include <optional>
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
  // User-added lists only (ids "user-...", SHLD-002): the address, the
  // list's "! Title:" and its rule count (of the downloaded copy).
  std::string url;
  std::string title;
  int64_t rules = 0;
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

// User-added lists (SHLD-002): at most kMaxUserLists, each at most
// kMaxUserListBytes and kMaxUserListRules rules (else the download is an
// error and the last good copy stays in use).
inline constexpr size_t kMaxUserLists = 20;
inline constexpr size_t kMaxUserListBytes = 10 * 1024 * 1024;
inline constexpr size_t kMaxUserListRules = 300000;
inline constexpr char kUserListPrefix[] = "user-";
bool IsUserListId(std::string_view id);
// EvaluateFetch with the user-list limits (any number of rules >= 1).
FetchDecision EvaluateUserListFetch(int status, std::string_view body,
                                    std::string_view network_error);
// The canonical form of a user-entered list address: https only (http too
// when |allow_http|, test builds), a host, no user name/password, no spaces
// or control characters, at most 2048 bytes, the fragment dropped. nullopt
// if the address is not acceptable.
std::optional<std::string> NormalizeListUrl(std::string_view url, bool allow_http);
// "user-" + 16 hex digits of a hash of the normalized address.
std::string UserListId(std::string_view normalized_url);

// The key/value state file (one "key<TAB>value" per line). Tabs, CR and LF
// inside values are replaced with spaces.
std::string SerializeUpdateState(const UpdateState& state);
UpdateState ParseUpdateState(std::string_view text);

}  // namespace veyra::shields
