// Pomodoro from the browser (WRK-006, UI-060's Quick Wheel slots "Focus" and "Skip"): which timer an action from
// outside its page goes to, what the slot says, and how the action reaches the page.
//
// The timer's state is its document; the page owns the transition (applyAction in ui/src/pages/pomodoro/model.ts),
// so the browser never edits a timer itself. It only picks the timer and hands the page the action:
//  - a Pomodoro tab is open (awake): the event workspace.control {action} to that tab (also in the background);
//  - otherwise (no tab, or the tab is asleep): the document is opened in a background tab (or loaded in the sleeping
//    one) with "&run=<action>&at=<ms>" (the page applies it once, within 30 s of |at|, and drops it from its
//    address). A "toggle" is turned into "start" or "pause" for that address, so reopening it never toggles twice.
// The timer: the most recently used Pomodoro that has an open tab, else the most recently used Pomodoro.
//
// CEF-free; unit tested in tests/unit/pomodoro_remote_test.cc.

#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace veyra::workspace {

// What the browser knows of one Pomodoro document (read from its data: run.state, run.phase).
struct PomodoroDoc {
  std::string id;
  int64_t modified_ms = 0;
  std::string state = "idle";  // idle | running | paused
  std::string phase = "focus";  // focus | short | long
};

// An open tab showing a Pomodoro document.
struct PomodoroTab {
  int tab_id = 0;
  std::string doc_id;
  bool sleeping = false;
};

struct PomodoroTarget {
  std::string doc_id;  // "": there is no Pomodoro.
  int tab_id = 0;      // Its open tab, 0: none.
  bool sleeping = false;
  std::string state = "idle";
  std::string phase = "focus";
};

// The document id of a "veyra://pomodoro/?id=<16 hex>" address (more parameters allowed), else "".
std::string PomodoroIdFromUrl(std::string_view url);

// See the header comment. |docs| may be in any order; tabs of unknown documents still count (a new timer whose
// first save has not arrived yet) as idle.
PomodoroTarget PickPomodoro(const std::vector<PomodoroDoc>& docs, const std::vector<PomodoroTab>& tabs);

// The action for an address (|action| "toggle" becomes "start" or "pause" from |state|); "" if it is not one of
// toggle, start, pause, skip, reset.
std::string AddressAction(std::string_view action, std::string_view state);

// "veyra://pomodoro/?id=<id>&run=<action>&at=<now_ms>".
std::string PomodoroRunUrl(std::string_view doc_id, std::string_view action, int64_t now_ms);

// The wheel's label for "Focus" from the timer's state: "Pause", "Resume", "Start focus" or "Start break".
std::string PomodoroToggleLabel(std::string_view state, std::string_view phase);

// "<state>:<phase>" (Feature::BrowserUiState "pomodoro"), "" when there is no timer; and back.
std::string PomodoroStateText(const PomodoroTarget& t);
bool ParsePomodoroStateText(std::string_view text, std::string* state, std::string* phase);

}  // namespace veyra::workspace
