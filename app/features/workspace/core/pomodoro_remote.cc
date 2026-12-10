#include "app/features/workspace/core/pomodoro_remote.h"

namespace veyra::workspace {
namespace {

constexpr std::string_view kPrefix = "veyra://pomodoro/?";

bool IsHexId(std::string_view s) {
  if (s.size() != 16) return false;
  for (char c : s) {
    if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
  }
  return true;
}

bool KnownState(std::string_view s) { return s == "idle" || s == "running" || s == "paused"; }
bool KnownPhase(std::string_view s) { return s == "focus" || s == "short" || s == "long"; }

}  // namespace

std::string PomodoroIdFromUrl(std::string_view url) {
  if (url.substr(0, kPrefix.size()) != kPrefix) return {};
  std::string_view query = url.substr(kPrefix.size());
  const size_t hash = query.find('#');
  if (hash != std::string_view::npos) query = query.substr(0, hash);
  while (!query.empty()) {
    const size_t amp = query.find('&');
    const std::string_view part = query.substr(0, amp);
    if (part.substr(0, 3) == "id=") return IsHexId(part.substr(3)) ? std::string(part.substr(3)) : std::string();
    if (amp == std::string_view::npos) break;
    query = query.substr(amp + 1);
  }
  return {};
}

PomodoroTarget PickPomodoro(const std::vector<PomodoroDoc>& docs, const std::vector<PomodoroTab>& tabs) {
  const auto find_doc = [&](const std::string& id) -> const PomodoroDoc* {
    for (const PomodoroDoc& d : docs) {
      if (d.id == id) return &d;
    }
    return nullptr;
  };
  PomodoroTarget out;
  int64_t best = -1;
  // An open tab first (an awake one wins over a sleeping one of the same document).
  for (const PomodoroTab& t : tabs) {
    if (!IsHexId(t.doc_id)) continue;
    const PomodoroDoc* d = find_doc(t.doc_id);
    const int64_t used = d ? d->modified_ms : 0;
    bool take = false;
    if (out.doc_id.empty()) {
      take = true;
    } else if (t.doc_id == out.doc_id) {
      take = out.sleeping && !t.sleeping;
    } else {
      take = used > best;
    }
    if (!take) continue;
    best = used;
    out.doc_id = t.doc_id;
    out.tab_id = t.tab_id;
    out.sleeping = t.sleeping;
    out.state = d ? d->state : "idle";
    out.phase = d ? d->phase : "focus";
  }
  if (!out.doc_id.empty()) return out;
  for (const PomodoroDoc& d : docs) {
    if (!IsHexId(d.id) || d.modified_ms <= best) continue;
    best = d.modified_ms;
    out.doc_id = d.id;
    out.state = d.state;
    out.phase = d.phase;
  }
  return out;
}

std::string AddressAction(std::string_view action, std::string_view state) {
  if (action == "toggle") return state == "running" ? "pause" : "start";
  if (action == "start" || action == "pause" || action == "skip" || action == "reset") return std::string(action);
  return {};
}

std::string PomodoroRunUrl(std::string_view doc_id, std::string_view action, int64_t now_ms) {
  return std::string(kPrefix) + "id=" + std::string(doc_id) + "&run=" + std::string(action) +
         "&at=" + std::to_string(now_ms);
}

std::string PomodoroToggleLabel(std::string_view state, std::string_view phase) {
  if (state == "running") return "Pause";
  if (state == "paused") return "Resume";
  return phase == "focus" ? "Start focus" : "Start break";
}

std::string PomodoroStateText(const PomodoroTarget& t) {
  if (t.doc_id.empty()) return {};
  return t.state + ":" + t.phase;
}

bool ParsePomodoroStateText(std::string_view text, std::string* state, std::string* phase) {
  const size_t colon = text.find(':');
  if (colon == std::string_view::npos) return false;
  const std::string_view s = text.substr(0, colon);
  const std::string_view p = text.substr(colon + 1);
  if (!KnownState(s) || !KnownPhase(p)) return false;
  *state = std::string(s);
  *phase = std::string(p);
  return true;
}

}  // namespace veyra::workspace
