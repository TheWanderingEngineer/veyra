// Ghost tabs (TAB-017) and shorter tab titles (TAB-018) of a VeyraWindow, and
// the tabs pack 2 bridge commands (ui/BRIDGE.md 3.2). Rules: app/core/tabs/
// ghost_tabs.h, app/core/tabs/smart_title.h.
//
// Ghost tabs: a tab opened as a ghost (new tab menu, Ctrl/Cmd+Alt+N, "Make
// ghost tab") closes by itself once it has not been used for its duration
// (its own, else the profile's setting tabs.ghostDuration, one day by
// default). In use = the active tab of the focused window, or a tab that
// plays sound or uses the camera / microphone. A check runs every minute while
// the window has ghost tabs, and when the window gains or loses the focus; an
// expired ghost closes quietly (no toast, no undo, not in recently closed;
// the last tab of a window gives way to a new tab page instead of closing the
// window). Restored windows drop expired ghosts before any of them loads.
// They never leave the device: the session keeps them for the next start
// only (SessionSyncAccess drops them), history does not record their pages,
// "send tab" and mirrored groups refuse them (TabInfo::ghost).
//
// Shorter titles: the sidebar's "title" of a tab is its shortened page title
// (unless the user named it); "pageTitle" stays the full one (hover card,
// tooltip). Computed once per title and address.
//
// Covers: TAB-016, TAB-017, TAB-018

#include <algorithm>
#include <chrono>
#include <optional>
#include <string>
#include <vector>

#include "app/core/internal_pages.h"
#include "app/core/profile_hub.h"
#include "app/core/veyra_window.h"
#include "app/features/settings/core/settings_schema.h"
#include "app/services/prefs/prefs.h"
#include "include/base/cef_callback.h"
#include "include/cef_command_line.h"
#include "include/cef_parser.h"
#include "include/cef_task.h"
#include "include/wrapper/cef_closure_task.h"
#include "include/wrapper/cef_helpers.h"
#include "veyra_build_config.h"
#if VEYRA_TEST_HOOKS
#include "app/platform/page_test.h"
#endif

namespace veyra {
namespace {

// The session hears about ghost tabs' last use at least this often while
// they are in use (their strip is sent again).
constexpr int64_t kGhostSessionNoteMs = 5 * 60 * 1000;

// Tests (VEYRA_TEST_HOOKS, tabs.ghostTest): time moved forward.
int64_t g_ghost_time_offset_ms = 0;

int64_t GhostOffsetMs() {
#if VEYRA_TEST_HOOKS
  // tests/tabs/tabsplus2_e2e.ps1: a restart that is |n| minutes later for
  // the ghost clocks (restored ghosts past their time are dropped).
  static const bool from_switch = [] {
    CefRefPtr<CefCommandLine> line = CefCommandLine::GetGlobalCommandLine();
    const std::string n = line ? line->GetSwitchValue("veyra-ghost-test-minutes").ToString() : "";
    if (!n.empty() && n.size() < 8 && std::all_of(n.begin(), n.end(), [](char c) { return c >= '0' && c <= '9'; })) {
      g_ghost_time_offset_ms = std::stoll(n) * 60000;
    }
    return true;
  }();
  (void)from_switch;
#endif
  return g_ghost_time_offset_ms;
}

std::optional<int> IntArgOf(CefRefPtr<CefDictionaryValue> args, const char* key) {
  if (args->GetType(key) == VTYPE_INT) return args->GetInt(key);
  if (args->GetType(key) == VTYPE_DOUBLE) {
    const double d = args->GetDouble(key);
    if (d == static_cast<double>(static_cast<int64_t>(d)) && d > -2.0e9 && d < 2.0e9) return static_cast<int>(d);
  }
  return std::nullopt;
}

std::string Json(CefRefPtr<CefDictionaryValue> dict) {
  CefRefPtr<CefValue> value = CefValue::Create();
  value->SetDictionary(dict);
  return CefWriteJSON(value, JSON_WRITER_DEFAULT).ToString();
}

}  // namespace

// static
int64_t VeyraWindow::GhostSteadyMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(
             std::chrono::steady_clock::now().time_since_epoch())
             .count() +
         GhostOffsetMs();
}

// static
int64_t VeyraWindow::GhostWallMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(
             std::chrono::system_clock::now().time_since_epoch())
             .count() +
         GhostOffsetMs();
}

// ---------------------------------------------------------------------------
// Bridge commands

bool VeyraWindow::HandleTabsPlus2Command(const std::string& cmd, CefRefPtr<CefDictionaryValue> args,
                                         CefRefPtr<Callback> callback) {
  if (cmd.rfind("tabs.", 0) != 0) return false;
  if (cmd == "tabs.undo") {
    const bool undone = Undo();
    callback->Success(std::string("{\"ok\":true,\"undone\":") + (undone ? "true" : "false") + "}");
    return true;
  }
  if (cmd == "tabs.undoState") {
    // The "tabs.undo" event's fields, without a toast.
    const tabs::UndoEntry* top = undo_.top();
    CefRefPtr<CefDictionaryValue> out = CefDictionaryValue::Create();
    out->SetBool("ok", true);
    out->SetBool("canUndo", top != nullptr);
    if (top) {
      out->SetString("label", tabs::UndoMenuLabel(top->kind, top->count));
      out->SetString("text", tabs::UndoToastText(top->kind, top->count));
      out->SetInt("count", top->count);
    }
    out->SetInt("depth", static_cast<int>(undo_.size()));
    callback->Success(Json(out));
    return true;
  }
  if (cmd == "tabs.newGhost") {
    const int id = NewGhostTab();
    if (!id) {
      callback->Failure(409, "cannot open a tab");
      return true;
    }
    callback->Success("{\"ok\":true,\"id\":" + std::to_string(id) + "}");
    return true;
  }
  if (cmd == "tabs.setGhost") {
    // {id, ghost: boolean, minutes?: one of the durations (0: the setting's)}
    const std::optional<int> id = IntArgOf(args, "id");
    if (!id || args->GetType("ghost") != VTYPE_BOOL) {
      callback->Failure(400, "expected {id, ghost: boolean, minutes?}");
      return true;
    }
    const int minutes = IntArgOf(args, "minutes").value_or(0);
    if (minutes != 0 && tabs::SanitizeGhostMinutes(minutes) == 0) {
      callback->Failure(400, "minutes must be one of the ghost durations");
      return true;
    }
    if (!strip_.Contains(*id)) {
      callback->Failure(404, "unknown tab");
      return true;
    }
    if (!SetGhost(*id, args->GetBool("ghost"), minutes)) {
      callback->Failure(409, "a tab of a mirrored group cannot be a ghost tab");
      return true;
    }
    callback->Success("{\"ok\":true}");
    return true;
  }
#if VEYRA_TEST_HOOKS
  if (cmd == "tabs.ghostTest") {
    // tests/tabs/tabsplus2_e2e.ps1: {advanceMinutes?} moves the ghost clocks
    // forward (every window), then checks every window's ghost tabs now;
    // {resetClock:true} puts them back to the real time first (the restart
    // phase counts from the real time the session saved).
    (void)GhostOffsetMs();  // A --veyra-ghost-test-minutes start offset is read first.
    if (args->GetType("resetClock") == VTYPE_BOOL && args->GetBool("resetClock")) g_ghost_time_offset_ms = 0;
    const std::optional<int> advance = IntArgOf(args, "advanceMinutes");
    if (advance && *advance > 0) g_ghost_time_offset_ms += static_cast<int64_t>(*advance) * 60000;
    for (VeyraWindow* w : LiveWindows()) w->CheckGhostTabs();
    CefRefPtr<CefDictionaryValue> out = CefDictionaryValue::Create();
    out->SetBool("ok", true);
    out->SetInt("expired", ghosts_expired_);
    out->SetInt("undoRuns", undo_runs_);
    out->SetInt("undoDepth", static_cast<int>(undo_.size()));
    out->SetDouble("offsetMs", static_cast<double>(g_ghost_time_offset_ms));
    out->SetInt("profileMinutes", ProfileGhostMinutes());
    out->SetBool("toastShown", std::chrono::duration_cast<std::chrono::milliseconds>(
                                     std::chrono::steady_clock::now().time_since_epoch())
                                         .count() < undo_toast_until_ms_);
#if defined(OS_MAC)
    // {undoKey: true}: Cmd+Z as an NSEvent posted to this window's own
    // queue (the real key path, never global input).
    if (args->GetType("undoKey") == VTYPE_BOOL && args->GetBool("undoKey") && window_) {
      const CefWindowHandle handle = window_->GetWindowHandle();
      out->SetBool("keyWindow", platform::ActivateOwnWindowForTest(handle));
      out->SetString("keyFocus", platform::DescribeKeyFocusForTest(handle));
      platform::PostKeysToOwnWindow(handle, "z", EVENTFLAG_COMMAND_DOWN);
      out->SetBool("posted", true);
    }
#endif
    callback->Success(Json(out));
    return true;
  }
#endif
  return false;
}

// ---------------------------------------------------------------------------
// Ghost tabs

int VeyraWindow::ProfileGhostMinutes() const {
  prefs::Prefs& prefs = profile_->prefs();
  if (!prefs.IsRegistered(settings::kGhostDurationKey)) return tabs::kDefaultGhostMinutes;
  return tabs::GhostMinutesFor(prefs.GetString(settings::kGhostDurationKey)).value_or(tabs::kDefaultGhostMinutes);
}

void VeyraWindow::StartGhost(Tab& tab, int minutes, int64_t idle_ms) {
  tab.ghost = true;
  tab.ghost_minutes = tabs::SanitizeGhostMinutes(minutes);
  tab.ghost_clock.Start(GhostSteadyMs(), idle_ms);
  ScheduleGhostCheck();
}

int VeyraWindow::NewGhostTab() {
  NewTabOptions options;
  options.ghost = true;
  const int id = InsertNewTab(kNewTabPageUrl, options);
  if (!id) return 0;
  NotifyStripChanged();  // The session saves it as a ghost.
  FocusAddressField();
  return id;
}

bool VeyraWindow::SetGhost(int id, bool ghost, int minutes) {
  Tab* tab = FindTabById(id);
  const tabs::TabEntry* entry = strip_.Find(id);
  if (!tab || tab->closing || !entry) return false;
  if (ghost) {
    // A mirrored group lives in the sync account: a ghost never joins one.
    const tabs::TabGroup* group = entry->group ? strip_.FindGroup(entry->group) : nullptr;
    if (!tab->mirror_id.empty() || (group && !group->mirror_id.empty())) return false;
    if (!tab->ghost) tab->ghost_clock.Start(GhostSteadyMs());
    tab->ghost = true;
    tab->ghost_minutes = tabs::SanitizeGhostMinutes(minutes);
    ScheduleGhostCheck();
  } else {
    tab->ghost = false;  // "Keep this tab".
    tab->ghost_minutes = 0;
  }
  NotifyStripChanged();
  return true;
}

void VeyraWindow::TouchGhostTab(int id) {
  if (Tab* tab = FindTabById(id); tab && tab->ghost) tab->ghost_clock.Touch(GhostSteadyMs());
}

void VeyraWindow::NoteGhostFocus(bool focused) {
  window_focused_ = focused;
  TouchGhostTab(active_tab_id_);  // Used until now / from now on.
}

void VeyraWindow::ScheduleGhostCheck() {
  if (ghost_timer_ || closing_) return;
  ghost_timer_ = true;
  CefPostDelayedTask(TID_UI,
                     base::BindOnce(
                         [](CefRefPtr<VeyraWindow> self) {
                           self->ghost_timer_ = false;
                           self->CheckGhostTabs();
                         },
                         CefRefPtr<VeyraWindow>(this)),
                     tabs::kGhostCheckIntervalMs);
}

void VeyraWindow::CheckGhostTabs() {
  if (closing_ || !window_) return;
  const int64_t now = GhostSteadyMs();
  const int profile_minutes = ProfileGhostMinutes();
  std::vector<int> expired;
  int ghosts = 0;
  for (const auto& tab : tabs_) {
    if (!tab->ghost || tab->closing) continue;
    ++ghosts;
    const bool in_use = (window_focused_ && tab->id == active_tab_id_) || tab->audible.shown() || tab->capturing;
    if (in_use) tab->ghost_clock.Touch(now);
    if (tabs::GhostExpired(tab->ghost_clock.IdleMs(now),
                           tabs::EffectiveGhostMinutes(tab->ghost_minutes, profile_minutes))) {
      expired.push_back(tab->id);
    }
  }
  for (int id : expired) {
    if (closing_) return;
    const Tab* tab = FindTabById(id);
    if (!tab || tab->closing) continue;
    int open = 0;
    for (const auto& t : tabs_) open += t->closing ? 0 : 1;
    // WS-002: a tab of a space not shown never takes the window along (only |open| counts for it).
    if (open <= 1 || (strip_.Contains(id) && strip_.ClosingClosesWindow({id}))) {
      // The window stays: a new tab page takes the last place.
      NewTabOptions options;
      options.activate = id == active_tab_id_;
      InsertNewTab(kNewTabPageUrl, options);
    }
    ++ghosts_expired_;
    --ghosts;
    CloseTab(id);  // Quietly: outside any undo record.
  }
  if (ghosts <= 0) return;
  // The session learns how recently they were used (restarts count from it).
  if (now - ghost_notified_ms_ >= kGhostSessionNoteMs || !expired.empty()) {
    ghost_notified_ms_ = now;
    NotifyStripChanged();
  }
  ScheduleGhostCheck();
}

void VeyraWindow::DropExpiredRestoredGhosts() {
  if (std::none_of(initial_tabs_.begin(), initial_tabs_.end(), [](const RestoredTab& t) { return t.ghost; })) {
    return;
  }
  const int profile_minutes = ProfileGhostMinutes();
  const int64_t now = GhostWallMs();
  std::vector<RestoredTab> kept;
  int active = 0;
  for (size_t i = 0; i < initial_tabs_.size(); ++i) {
    const RestoredTab& t = initial_tabs_[i];
    if (t.ghost && tabs::GhostExpired(tabs::RestoredIdleMs(t.ghost_last_used_ms, now),
                                      tabs::EffectiveGhostMinutes(t.ghost_minutes, profile_minutes))) {
      ++ghosts_expired_;
      continue;
    }
    if (static_cast<int>(i) <= initial_active_index_) active = static_cast<int>(kept.size());
    kept.push_back(t);
  }
  if (kept.empty()) kept.push_back(RestoredTab{});  // A new tab page.
  initial_tabs_ = std::move(kept);
  initial_active_index_ = std::min(active, static_cast<int>(initial_tabs_.size()) - 1);
}

// ---------------------------------------------------------------------------
// Sidebar state

bool VeyraWindow::ShortTitlesEnabled() const {
  prefs::Prefs& prefs = profile_->prefs();
  return !prefs.IsRegistered(settings::kShortTitlesKey) || prefs.GetBool(settings::kShortTitlesKey);
}

void VeyraWindow::FillTabsPlus2State(CefRefPtr<CefDictionaryValue> out, const Tab& tab) const {
  if (tab.ghost) {
    // TAB-017: "ghost" is when it closes if it stays unused (wall ms, > 0);
    // "ghostMinutes" its own duration (0: the profile's setting).
    const int minutes = tabs::EffectiveGhostMinutes(tab.ghost_minutes, ProfileGhostMinutes());
    out->SetDouble("ghost",
                   static_cast<double>(std::max<int64_t>(
                       1, tab.ghost_clock.ClosesAtWallMs(GhostSteadyMs(), GhostWallMs(), minutes))));
    out->SetInt("ghostMinutes", tab.ghost_minutes);
  }
  // TAB-018: a name the user gave the tab wins; |pageTitle| keeps the full one.
  if (!tab.custom_title.empty() || tab.title.empty() || !ShortTitlesEnabled()) return;
  std::string key = tab.url;
  key += '\n';
  key += tab.title;
  if (tab.short_for != key) {
    tab.short_title = tabs::ShortenTitle(tab.title, tab.url);
    tab.short_for = std::move(key);
  }
  if (tab.short_title.changed) {
    out->SetString("title", tab.short_title.text);
    out->SetBool("short", true);
  }
}

}  // namespace veyra
