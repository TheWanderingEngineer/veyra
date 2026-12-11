// The agent connector's activity log (AGT-008; CEF-free, unit tested): the last 500 calls with time, client,
// tool, a short summary of the arguments without secrets, and the outcome. In memory only (Settings shows it;
// Clear empties it); nothing is written to disk, so page text and addresses do not linger in the profile.

#pragma once

#include <cstdint>
#include <deque>
#include <string>
#include <vector>

#include "app/features/agent/core/json_write.h"

namespace veyra::agent {

struct ActivityEntry {
  int64_t id = 0;
  int64_t time_ms = 0;   // wall clock
  std::string client;    // MCP client name
  std::string tool;      // tool name (or "connect", "stop", ...)
  std::string args;      // ArgsSummary()
  std::string outcome;   // "ok", "denied", "error: ...", "approved", ...
  int64_t duration_ms = 0;
};

class ActivityLog {
 public:
  static constexpr size_t kMaxEntries = 500;

  int64_t Add(ActivityEntry entry);
  void Clear() { entries_.clear(); }
  // Newest first, at most |limit|.
  std::vector<ActivityEntry> Recent(size_t limit = kMaxEntries) const;
  size_t size() const { return entries_.size(); }

 private:
  int64_t next_id_ = 1;
  std::deque<ActivityEntry> entries_;
};

// A one-line summary of tool arguments for the log: keys with short values (strings cut to 60 bytes), and
// "•••" for keys that may hold secrets or typed text (text, value, password, token, key, secret, code, ...).
// At most 240 bytes.
std::string ArgsSummary(const json::Value& args);

}  // namespace veyra::agent
