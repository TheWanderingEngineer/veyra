// Approval cards for sensitive agent calls (AGT-006; CEF-free, unit tested).
//
// A call that needs the user's yes becomes a pending approval with an id and a deadline. The user answers on
// the card in Veyra: Allow once, Allow for this session (this tool, until the client's session ends or Stop), or
// Deny. No answer by the deadline = Deny. Stop / the connector turning off denies everything pending. Answers
// only ever come from Veyra's own UI (the sidebar), never from the agent (core/allowlist.h forbids "agent.*").

#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace veyra::agent {

enum class Answer { kAllowOnce, kAllowSession, kDeny, kTimeout, kCancelled };

std::optional<Answer> ParseAnswer(std::string_view s);  // "once" | "session" | "deny"
inline bool IsAllowed(Answer a) { return a == Answer::kAllowOnce || a == Answer::kAllowSession; }

struct PendingApproval {
  int64_t id = 0;
  std::string tool;     // tool name
  std::string title;    // card title
  std::string detail;   // exactly what will happen
  std::string site;     // optional host
  std::string client;   // MCP client name ("claude-code")
  int64_t created_ms = 0;
  int64_t deadline_ms = 0;
};

class ApprovalQueue {
 public:
  using Done = std::function<void(Answer)>;

  // How long a card waits (ms). Default 120 s.
  explicit ApprovalQueue(int64_t timeout_ms = 120000) : timeout_ms_(timeout_ms) {}

  // True if |tool| was allowed for this session (skip the card).
  bool AllowedForSession(const std::string& tool) const { return session_tools_.count(tool) > 0; }

  // Adds a card; |done| runs exactly once (Answer, Timeout via Expire, or Cancelled via CancelAll).
  // At most kMaxPending cards: more are refused at once (done(kDeny), returns 0).
  static constexpr size_t kMaxPending = 8;
  int64_t Add(PendingApproval card, int64_t now_ms, Done done);

  // The user's answer. False for an unknown / already answered id.
  bool Resolve(int64_t id, Answer answer);
  // Times out every card whose deadline passed. Returns how many.
  int Expire(int64_t now_ms);
  // Stop / disable / client gone: every pending card is cancelled; the session allowances are forgotten.
  void CancelAll();
  // Forgets "Allow for this session" (a new client session starts).
  void ResetSession() { session_tools_.clear(); }

  std::vector<PendingApproval> Pending() const;
  size_t size() const { return pending_.size(); }
  // The earliest deadline (for a timer), or 0 if nothing is pending.
  int64_t NextDeadline() const;

 private:
  struct Entry {
    PendingApproval card;
    Done done;
  };
  int64_t timeout_ms_;
  int64_t next_id_ = 1;
  std::map<int64_t, Entry> pending_;
  std::set<std::string> session_tools_;
};

}  // namespace veyra::agent
