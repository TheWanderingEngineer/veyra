// Download records and small pure helpers shared by the downloads feature
// (app/features/downloads/). CEF-free; unit tested in
// tests/unit/downloads_model_test.cc.
//
// Covers: DL-001 (download list model), DL-004 (danger level), DL-005/DL-001
//         (progress event throttling)

#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>

namespace veyra::downloads {

// Persisted as text (downloads.state): never rename the strings.
enum class State {
  kInProgress,
  kPaused,
  kComplete,
  kCancelled,
  kInterrupted,
};

// How risky opening the file is (DL-004). Persisted as an integer: never
// renumber.
enum class Danger : int {
  kSafe = 0,
  // Archive or disk image that may hold executables.
  kArchive = 1,
  // Executable, script, installer or similar: runs code when opened.
  kDangerous = 2,
};

std::string_view StateName(State state);
std::optional<State> StateFromName(std::string_view name);
std::string_view DangerName(Danger danger);
Danger DangerFromInt(int64_t value);

// Active downloads can still change; finished ones are history.
inline bool IsActive(State s) { return s == State::kInProgress || s == State::kPaused; }

struct DownloadRecord {
  int64_t id = 0;            // Veyra's own id (stable across restarts).
  std::string url;           // Final download URL.
  std::string path;          // Full target path (UTF-8). Empty until known.
  std::string file_name;     // Base name of |path| (or the suggested name).
  std::string mime;
  int64_t total_bytes = -1;  // -1 when unknown.
  int64_t received_bytes = 0;
  int64_t speed = 0;         // Bytes per second (not persisted).
  State state = State::kInProgress;
  Danger danger = Danger::kSafe;
  int64_t start_time = 0;    // ms since the Unix epoch.
  int64_t end_time = 0;      // 0 while active.
  int interrupt_reason = 0;  // cef_download_interrupt_reason_t, 0 = none.
  bool is_private = false;   // Private window (INC-006): never persisted.
  // DL-010: why the download is held before it is saved (RiskReasonName in
  // download_risk.h), "" when it is not. Never persisted.
  std::string held;
};

// Last path component of a '/' or '\' separated path.
std::string BaseName(std::string_view path);

// Limits progress events to one per |interval_ms| per download. State changes
// (|force|) always pass and restart the interval.
class ProgressThrottle {
 public:
  explicit ProgressThrottle(int64_t interval_ms) : interval_ms_(interval_ms) {}

  // True if an event for |id| may be sent at |now_ms| (and records it).
  bool ShouldEmit(int64_t id, int64_t now_ms, bool force);
  // Earliest time the next non-forced event for |id| may go out.
  int64_t NextAllowed(int64_t id) const;
  void Forget(int64_t id) { last_.erase(id); }

 private:
  int64_t interval_ms_;
  std::map<int64_t, int64_t> last_;
};

}  // namespace veyra::downloads
