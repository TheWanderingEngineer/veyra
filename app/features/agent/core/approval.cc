#include "app/features/agent/core/approval.h"

#include <utility>

namespace veyra::agent {

std::optional<Answer> ParseAnswer(std::string_view s) {
  if (s == "once") return Answer::kAllowOnce;
  if (s == "session") return Answer::kAllowSession;
  if (s == "deny") return Answer::kDeny;
  return std::nullopt;
}

int64_t ApprovalQueue::Add(PendingApproval card, int64_t now_ms, Done done) {
  if (pending_.size() >= kMaxPending) {
    if (done) done(Answer::kDeny);
    return 0;
  }
  const int64_t id = next_id_++;
  card.id = id;
  card.created_ms = now_ms;
  card.deadline_ms = now_ms + timeout_ms_;
  pending_[id] = Entry{std::move(card), std::move(done)};
  return id;
}

bool ApprovalQueue::Resolve(int64_t id, Answer answer) {
  auto it = pending_.find(id);
  if (it == pending_.end()) return false;
  Entry entry = std::move(it->second);
  pending_.erase(it);
  if (answer == Answer::kAllowSession) session_tools_.insert(entry.card.tool);
  if (entry.done) entry.done(answer);
  return true;
}

int ApprovalQueue::Expire(int64_t now_ms) {
  std::vector<int64_t> due;
  for (const auto& [id, e] : pending_) {
    if (e.card.deadline_ms <= now_ms) due.push_back(id);
  }
  for (int64_t id : due) Resolve(id, Answer::kTimeout);
  return static_cast<int>(due.size());
}

void ApprovalQueue::CancelAll() {
  session_tools_.clear();
  std::map<int64_t, Entry> pending;
  pending.swap(pending_);
  for (auto& [id, e] : pending) {
    if (e.done) e.done(Answer::kCancelled);
  }
}

std::vector<PendingApproval> ApprovalQueue::Pending() const {
  std::vector<PendingApproval> out;
  for (const auto& [id, e] : pending_) out.push_back(e.card);
  return out;
}

int64_t ApprovalQueue::NextDeadline() const {
  int64_t best = 0;
  for (const auto& [id, e] : pending_) {
    if (!best || e.card.deadline_ms < best) best = e.card.deadline_ms;
  }
  return best;
}

}  // namespace veyra::agent
