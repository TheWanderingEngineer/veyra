#include "app/features/downloads/core/download_model.h"

namespace veyra::downloads {

std::string_view StateName(State state) {
  switch (state) {
    case State::kInProgress: return "in_progress";
    case State::kPaused: return "paused";
    case State::kComplete: return "complete";
    case State::kCancelled: return "cancelled";
    case State::kInterrupted: return "interrupted";
  }
  return "interrupted";
}

std::optional<State> StateFromName(std::string_view name) {
  for (State s : {State::kInProgress, State::kPaused, State::kComplete, State::kCancelled,
                  State::kInterrupted}) {
    if (StateName(s) == name) return s;
  }
  return std::nullopt;
}

std::string_view DangerName(Danger danger) {
  switch (danger) {
    case Danger::kSafe: return "safe";
    case Danger::kArchive: return "archive";
    case Danger::kDangerous: return "dangerous";
  }
  return "dangerous";
}

Danger DangerFromInt(int64_t value) {
  if (value == static_cast<int>(Danger::kSafe)) return Danger::kSafe;
  if (value == static_cast<int>(Danger::kArchive)) return Danger::kArchive;
  // Unknown values err on the side of caution.
  return Danger::kDangerous;
}

std::string BaseName(std::string_view path) {
  const size_t slash = path.find_last_of("/\\");
  return std::string(slash == std::string_view::npos ? path : path.substr(slash + 1));
}

bool ProgressThrottle::ShouldEmit(int64_t id, int64_t now_ms, bool force) {
  auto it = last_.find(id);
  if (!force && it != last_.end() && now_ms - it->second < interval_ms_ && now_ms >= it->second) {
    return false;
  }
  last_[id] = now_ms;
  return true;
}

int64_t ProgressThrottle::NextAllowed(int64_t id) const {
  auto it = last_.find(id);
  return it == last_.end() ? 0 : it->second + interval_ms_;
}

}  // namespace veyra::downloads
