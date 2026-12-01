// What keeps UI sounds from turning into noise (SFX-003), on the UI thread,
// before anything reaches the audio thread:
//
//   Gate      rate limiting: the same event again within its minimum
//             interval is dropped; quick repeats get quieter; at most a few
//             cues per second, low-priority ones (clicks, tab switches,
//             menus) dropped first; a click right after another cue is part
//             of the same gesture and is dropped.
//   TabCues   maps the window's tab events to sound events: a window that
//             opens (startup, session restore, a new or reopened window)
//             makes no sound for its burst of tabs; the activation that
//             follows opening or closing a tab is not a "switch"; a closing
//             window is silent; pinned state changes become pin / unpin.
//
// The synthesizer then chokes a still-sounding instance of the same event
// and steals the oldest voice when all are busy (sfx_synth.h).
// CEF-free, unit tested (tests/unit/sounds_gate_test.cc).
//
// Covers: SFX-003

#pragma once

#include <array>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <utility>
#include <vector>

#include "app/features/sounds/core/sfx_model.h"

namespace veyra::sounds {

class Gate {
 public:
  // Cues admitted in any rolling second, by priority.
  static constexpr int kMaxLowPerSecond = 6;
  static constexpr int kMaxNormalPerSecond = 9;
  // A click this soon after another cue is part of that gesture.
  static constexpr int kClickAfterCueMs = 250;
  // Repeats within this window get quieter (x0.82 each, down to 0.45).
  static constexpr int kRepeatWindowMs = 500;
  // The minimum interval of a preview (a person pressing a button).
  static constexpr int kPreviewIntervalMs = 40;

  struct Result {
    bool play = false;
    float gain = 1;  // Multiplies the event's gain.
  };

  Result Admit(Event e, int64_t now_ms);
  Result AdmitPreview(Event e, int64_t now_ms);

  uint64_t admitted() const { return admitted_; }
  uint64_t dropped() const { return dropped_; }

 private:
  int CountSince(int64_t since_ms) const;
  void Record(Event e, int64_t now_ms);

  static constexpr int64_t kNever = -(int64_t{1} << 40);
  static constexpr std::array<int64_t, kEventCount> Never() {
    std::array<int64_t, kEventCount> a{};
    for (int64_t& t : a) t = kNever;
    return a;
  }
  std::array<int64_t, kEventCount> last_ = Never();
  int repeats_[kEventCount] = {};
  int64_t last_other_ = kNever;  // Last admitted cue that is not a click.
  // Times of the last admitted cues (ring).
  int64_t recent_[16] = {kNever, kNever, kNever, kNever, kNever, kNever, kNever, kNever,
                         kNever, kNever, kNever, kNever, kNever, kNever, kNever, kNever};
  int recent_pos_ = 0;
  uint64_t admitted_ = 0;
  uint64_t dropped_ = 0;
};

class TabCues {
 public:
  // Tab events this soon after a window's first tab belong to its opening.
  static constexpr int kWindowOpeningMs = 800;
  // An activation this soon after a tab opened or closed in the window is
  // part of that (not a switch).
  static constexpr int kSwitchAfterChangeMs = 350;

  std::optional<Event> Created(int window_id, int tab_id, bool pinned, int64_t now_ms);
  // The user closed the tab (Feature::OnTabClosing): the close sound plays
  // now, before the neighbour's activation (which is then no switch).
  std::optional<Event> Closing(int window_id, int tab_id, int64_t now_ms);
  // The tab is gone. Plays only for a tab that closed by itself (no
  // Closing before it) in a window that stays open.
  std::optional<Event> Closed(int window_id, int tab_id, bool window_closing, int64_t now_ms);
  std::optional<Event> Activated(int window_id, int64_t now_ms);
  // |tabs|: (tab_id, pinned) of every tab of the window, in order.
  std::vector<Event> StripChanged(int window_id, const std::vector<std::pair<int, bool>>& tabs, int64_t now_ms);
  void WindowClosed(int window_id);

  size_t window_count() const { return windows_.size(); }

 private:
  struct Window {
    int64_t first_seen = 0;
    int64_t last_change = 0;
    bool closing = false;
    std::map<int, bool> pinned;   // Tab id -> pinned, as last seen.
    std::set<int> closing_tabs;   // Closing() seen, Closed() not yet.
  };
  // The window, created on first sight (|*is_new| then true).
  Window& Get(int window_id, int64_t now_ms, bool* is_new);
  bool Opening(const Window& w, int64_t now_ms) const { return now_ms - w.first_seen < kWindowOpeningMs; }

  std::map<int, Window> windows_;
};

}  // namespace veyra::sounds
