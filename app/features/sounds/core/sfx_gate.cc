#include "app/features/sounds/core/sfx_gate.h"

#include <algorithm>
#include <cmath>

namespace veyra::sounds {

// ---------------------------------------------------------------------------
// Gate.

int Gate::CountSince(int64_t since_ms) const {
  int n = 0;
  for (int64_t t : recent_) n += t > since_ms ? 1 : 0;
  return n;
}

void Gate::Record(Event e, int64_t now_ms) {
  const int i = static_cast<int>(e);
  repeats_[i] = now_ms - last_[i] < kRepeatWindowMs ? std::min(repeats_[i] + 1, 8) : 0;
  last_[i] = now_ms;
  if (e != Event::kClick) last_other_ = now_ms;
  recent_[recent_pos_] = now_ms;
  recent_pos_ = (recent_pos_ + 1) % 16;
  ++admitted_;
}

Gate::Result Gate::Admit(Event e, int64_t now_ms) {
  const EventInfo& info = Info(e);
  const int i = static_cast<int>(e);
  auto drop = [this] {
    ++dropped_;
    return Result{};
  };
  if (now_ms - last_[i] < info.min_interval_ms) return drop();
  if (e == Event::kClick && now_ms - last_other_ < kClickAfterCueMs) return drop();
  const int last_second = CountSince(now_ms - 1000);
  if (info.priority == Priority::kLow && last_second >= kMaxLowPerSecond) return drop();
  if (info.priority == Priority::kNormal && last_second >= kMaxNormalPerSecond) return drop();
  Record(e, now_ms);
  return {true, std::max(0.45f, std::pow(0.82f, static_cast<float>(repeats_[i])))};
}

Gate::Result Gate::AdmitPreview(Event e, int64_t now_ms) {
  const int i = static_cast<int>(e);
  if (now_ms - last_[i] < kPreviewIntervalMs) {
    ++dropped_;
    return {};
  }
  last_[i] = now_ms;
  repeats_[i] = 0;
  ++admitted_;
  return {true, 1};
}

// ---------------------------------------------------------------------------
// TabCues.

TabCues::Window& TabCues::Get(int window_id, int64_t now_ms, bool* is_new) {
  auto [it, inserted] = windows_.try_emplace(window_id);
  if (inserted) {
    it->second.first_seen = now_ms;
    it->second.last_change = now_ms;
  }
  if (is_new) *is_new = inserted;
  return it->second;
}

std::optional<Event> TabCues::Created(int window_id, int tab_id, bool pinned, int64_t now_ms) {
  bool is_new = false;
  Window& w = Get(window_id, now_ms, &is_new);
  const bool opening = is_new || Opening(w, now_ms);
  w.last_change = now_ms;
  w.pinned[tab_id] = pinned;
  if (opening || w.closing) return std::nullopt;
  return Event::kTabOpen;
}

std::optional<Event> TabCues::Closing(int window_id, int tab_id, int64_t now_ms) {
  Window& w = Get(window_id, now_ms, nullptr);
  w.last_change = now_ms;
  if (!w.closing_tabs.insert(tab_id).second) return std::nullopt;  // Told twice.
  if (w.closing || Opening(w, now_ms)) return std::nullopt;
  return Event::kTabClose;
}

std::optional<Event> TabCues::Closed(int window_id, int tab_id, bool window_closing, int64_t now_ms) {
  Window& w = Get(window_id, now_ms, nullptr);
  w.pinned.erase(tab_id);
  if (window_closing) w.closing = true;
  if (w.closing_tabs.erase(tab_id)) return std::nullopt;  // Heard at Closing().
  w.last_change = now_ms;
  if (w.closing || Opening(w, now_ms)) return std::nullopt;
  return Event::kTabClose;
}

std::optional<Event> TabCues::Activated(int window_id, int64_t now_ms) {
  bool is_new = false;
  Window& w = Get(window_id, now_ms, &is_new);
  if (is_new || w.closing || Opening(w, now_ms)) return std::nullopt;
  if (now_ms - w.last_change < kSwitchAfterChangeMs) return std::nullopt;
  return Event::kTabSwitch;
}

std::vector<Event> TabCues::StripChanged(int window_id, const std::vector<std::pair<int, bool>>& tabs,
                                         int64_t now_ms) {
  bool is_new = false;
  Window& w = Get(window_id, now_ms, &is_new);
  std::vector<Event> out;
  const bool quiet = is_new || w.closing || Opening(w, now_ms);
  std::map<int, bool> next;
  for (const auto& [id, pinned] : tabs) {
    next[id] = pinned;
    if (quiet) continue;
    auto it = w.pinned.find(id);
    if (it != w.pinned.end() && it->second != pinned) out.push_back(pinned ? Event::kPin : Event::kUnpin);
  }
  w.pinned = std::move(next);
  return out;
}

void TabCues::WindowClosed(int window_id) { windows_.erase(window_id); }

}  // namespace veyra::sounds
