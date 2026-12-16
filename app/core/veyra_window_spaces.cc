// Spaces (WS-002) and tab tidying (TAB-013), the window side. Bridge: docs/bridge/spaces.md.
//
// A space is a set of tabs (with its own pinned tabs and groups) inside a window; the profile's list of spaces is
// the pref spaces.list (app/features/spaces/core/space_list.h, synced as the "spaces" collection). A window shows one
// space: strip_ holds its tabs, every other space's tabs wait in parked_spaces_ (their own strip models, so all the
// tab strip rules stay per space) and are hidden. Tab::space says where a tab is; tabs_ keeps every tab of the
// window in the spaces' order (SyncTabOrder), which is the order features and the session see. With one space
// nothing is ever parked and the window behaves exactly as before spaces.
//
// Switching shows the space's last active tab (a new tab page in an empty space). Anything that activates a tab of
// another space (the palette's tab search, an undo, a reopened tab) switches to its space first (ActivateTab).
// Deleting a space moves its tabs to another space or closes them (this window); other windows of the profile move
// their tabs of a deleted space to the first space, whatever removed it (here, another window, another device).
//
// TAB-013: "Sort tabs by site / title / last used" (one undo step), the "Clean up tabs" panel (tabs not used for N
// days and duplicates of the shown space; closing goes through undo and recently closed), and the optional "Close
// tabs not used for X days" (pref tabs.autoClose, off by default): one check per window at most once an hour, every
// space, quietly (recently closed keeps them; a calm notice says how many).
//
// Covers: WS-002, TAB-013

#include <algorithm>
#include <chrono>
#include <cmath>
#include <set>
#include <string>
#include <vector>

#include "app/core/internal_pages.h"
#include "app/core/profile_hub.h"
#include "app/core/veyra_window.h"
#include "app/features/wheel/wheel_platform.h"
#include "app/services/crypto/crypto.h"
#include "app/services/prefs/prefs.h"
#include "include/base/cef_callback.h"
#include "include/cef_parser.h"
#include "include/cef_task.h"
#include "include/wrapper/cef_closure_task.h"
#include "include/wrapper/cef_helpers.h"

namespace veyra {
namespace {

constexpr int kMaxIds = 500;  // Like the other tab commands.

std::optional<int> IntArg(CefRefPtr<CefDictionaryValue> args, const char* key) {
  if (args->GetType(key) == VTYPE_INT) return args->GetInt(key);
  if (args->GetType(key) == VTYPE_DOUBLE) {
    const double d = args->GetDouble(key);
    if (std::floor(d) == d && d > -2.0e9 && d < 2.0e9) return static_cast<int>(d);
  }
  return std::nullopt;
}

std::optional<std::string> StrArg(CefRefPtr<CefDictionaryValue> args, const char* key) {
  if (args->GetType(key) != VTYPE_STRING) return std::nullopt;
  std::string s = args->GetString(key).ToString();
  if (s.size() > 4096) return std::nullopt;
  return s;
}

std::string Json(CefRefPtr<CefDictionaryValue> dict) {
  CefRefPtr<CefValue> value = CefValue::Create();
  value->SetDictionary(dict);
  return CefWriteJSON(value, JSON_WRITER_DEFAULT).ToString();
}

// |src|'s groups and tabs appended to |dest| (pinned ones to its pinned tabs).
void MergeStrip(tabs::TabStripModel& dest, const tabs::TabStripModel& src) {
  for (const tabs::TabGroup& g : src.OrderedGroups()) dest.AddGroup(g);
  for (const tabs::TabEntry& e : src.tabs()) dest.Insert(e.id, -1, e.pinned, e.pinned ? 0 : e.group);
}

void Random(uint8_t* out, size_t n) {
  const crypto::Bytes bytes = crypto::RandomBytes(n);
  std::copy_n(bytes.begin(), std::min(n, bytes.size()), out);
}

// The next palette color no space uses yet (blue first).
std::string NextColor(const std::vector<spaces::Space>& list) {
  static constexpr std::string_view kOrder[] = {"blue", "green", "purple", "orange", "pink", "cyan", "red", "yellow",
                                                "grey"};
  for (std::string_view c : kOrder) {
    if (std::none_of(list.begin(), list.end(), [&](const spaces::Space& s) { return s.color == c; })) {
      return std::string(c);
    }
  }
  return std::string(kOrder[list.size() % std::size(kOrder)]);
}

}  // namespace

// static
int64_t VeyraWindow::WallNowMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(
             std::chrono::system_clock::now().time_since_epoch())
      .count();
}

// ---------------------------------------------------------------------------
// The list

void VeyraWindow::LoadSpaceList() {
  prefs::Prefs& prefs = profile_->prefs();
  // Private windows have one space: the list is the profile's, and nothing about them is kept.
  space_list_ = is_private_ || !prefs.IsRegistered(spaces::kListPref)
                    ? spaces::DefaultSpaces()
                    : spaces::DecodeSpaces(prefs.GetString(spaces::kListPref));
}

void VeyraWindow::SaveSpaceList(const std::vector<spaces::Space>& list) {
  prefs::Prefs& prefs = profile_->prefs();
  if (is_private_ || !prefs.IsRegistered(spaces::kListPref)) return;
  prefs.Set(spaces::kListPref, spaces::EncodeSpaces(spaces::NormalizeSpaces(list)));  // OnSpaceListChanged follows.
}

std::string VeyraWindow::ResolveSpace(std::string_view id) const {
  if (spaces::FindSpace(space_list_, id)) return std::string(id);
  return space_list_.empty() ? std::string(spaces::kDefaultSpaceId) : space_list_.front().id;
}

std::string VeyraWindow::NewWindowSpace() const {
  // The space of the window used last (Ctrl/Cmd+N in "Work" opens "Work"), else the first one.
  const VeyraWindow* best = nullptr;
  for (const VeyraWindow* w : LiveWindows()) {
    if (w == this || w->profile_ != profile_ || w->is_private_ || w->closing_) continue;
    if (!best || w->last_active_seq_ > best->last_active_seq_) best = w;
  }
  return ResolveSpace(best ? std::string_view(best->active_space_) : std::string_view());
}

void VeyraWindow::OnSpaceListChanged() {
  if (closing_ || is_private_) return;
  LoadSpaceList();
  // Tabs of spaces that are gone go to the first space (never closed here).
  const std::string first = space_list_.front().id;
  bool moved = false;
  if (!spaces::FindSpace(space_list_, active_space_)) {
    // The shown tabs stay on screen and belong to the first space now; its parked tabs join them.
    active_space_ = first;
    if (auto it = parked_spaces_.find(first); it != parked_spaces_.end()) {
      const ParkedSpace parked = std::move(it->second);
      parked_spaces_.erase(it);
      MergeStrip(strip_, parked.strip);
    }
    moved = true;
  }
  for (auto it = parked_spaces_.begin(); it != parked_spaces_.end();) {
    if (spaces::FindSpace(space_list_, it->first)) {
      ++it;
      continue;
    }
    const ParkedSpace parked = std::move(it->second);
    it = parked_spaces_.erase(it);
    MergeStrip(StripOfSpace(first), parked.strip);
    moved = true;
  }
  if (moved) SyncTabOrder();  // Tab::space follows the strips.
  NotifyStripChanged();  // The order of tabs_ follows the list's; the sidebar gets spaces.state.
}

// ---------------------------------------------------------------------------
// Strips

tabs::TabStripModel* VeyraWindow::StripOfTab(int id) {
  if (strip_.Contains(id)) return &strip_;
  if (parked_spaces_.empty()) return nullptr;
  if (const Tab* tab = FindTabById(id)) {
    if (auto it = parked_spaces_.find(tab->space); it != parked_spaces_.end() && it->second.strip.Contains(id)) {
      return &it->second.strip;
    }
  }
  for (auto& [space, parked] : parked_spaces_) {
    if (parked.strip.Contains(id)) return &parked.strip;
  }
  return nullptr;
}

tabs::TabStripModel* VeyraWindow::StripOfGroup(int group_id) {
  if (group_id <= 0) return nullptr;
  if (strip_.FindGroup(group_id)) return &strip_;
  for (auto& [space, parked] : parked_spaces_) {
    if (parked.strip.FindGroup(group_id)) return &parked.strip;
  }
  return nullptr;
}

tabs::TabStripModel& VeyraWindow::StripOfSpace(const std::string& space) {
  if (space == active_space_) return strip_;
  return parked_spaces_[space].strip;
}

std::string VeyraWindow::SpaceOfStrip(const tabs::TabStripModel* strip) const {
  if (strip == &strip_) return active_space_;
  for (const auto& [space, parked] : parked_spaces_) {
    if (&parked.strip == strip) return space;
  }
  return active_space_;
}

bool VeyraWindow::InAnyStrip(int id) const {
  if (strip_.Contains(id)) return true;
  for (const auto& [space, parked] : parked_spaces_) {
    if (parked.strip.Contains(id)) return true;
  }
  return false;
}

void VeyraWindow::NoteTabUsed(int id) {
  if (Tab* tab = FindTabById(id)) tab->last_used_ms = WallNowMs();
}

// ---------------------------------------------------------------------------
// Switching and moving

bool VeyraWindow::SwitchSpace(const std::string& id, int activate_id) {
  if (closing_ || id == active_space_ || !spaces::FindSpace(space_list_, id)) return false;
  // The space shown now waits with its active tab.
  ParkedSpace& out = parked_spaces_[active_space_];
  out.strip = std::move(strip_);
  out.active_id = active_tab_id_;
  strip_ = tabs::TabStripModel();
  int remembered = 0;
  if (auto it = parked_spaces_.find(id); it != parked_spaces_.end()) {
    strip_ = std::move(it->second.strip);
    remembered = it->second.active_id;
    parked_spaces_.erase(it);
  }
  active_space_ = id;
  PushSpacesState();  // Before the tab list changes: the sidebar slides the right way.
  auto usable = [&](int tab_id) {
    const Tab* t = FindTabById(tab_id);
    return t && !t->closing && strip_.Contains(tab_id);
  };
  int target = activate_id && usable(activate_id) ? activate_id : 0;
  if (!target && remembered && usable(remembered) && !strip_.IsHidden(remembered)) target = remembered;
  for (auto it = recent_tabs_.rbegin(); !target && it != recent_tabs_.rend(); ++it) {
    if (usable(*it) && !strip_.IsHidden(*it)) target = *it;
  }
  for (const tabs::TabEntry& e : strip_.tabs()) {
    if (!target && usable(e.id) && !strip_.IsHidden(e.id)) target = e.id;
  }
  if (!target && strip_.count() > 0 && usable(strip_.tabs().front().id)) target = strip_.tabs().front().id;
  if (target) {
    ActivateTab(target);
  } else {
    NewTabOptions options;  // An empty space opens with a new tab page.
    options.activate = true;
    InsertNewTab(kNewTabPageUrl, options);
  }
  ApplyTabVisibility();  // The last space's page leaves the screen (also before the new tab's browser is there).
  NotifyStripChanged();
  return true;
}

bool VeyraWindow::SwitchSpaceBy(int delta) {
  if (space_list_.size() < 2) return false;
  return SwitchSpace(spaces::AdjacentSpace(space_list_, active_space_, delta));
}

bool VeyraWindow::MoveTabsToSpace(const std::vector<int>& wanted, const std::string& space) {
  if (closing_ || !spaces::FindSpace(space_list_, space)) return false;
  // In each source strip's order; tabs being created now stay (their browser is on its way).
  std::set<int> want(wanted.begin(), wanted.end());
  want.erase(creating_tab_id_);
  std::vector<std::pair<tabs::TabStripModel*, std::vector<int>>> sources;
  auto collect = [&](tabs::TabStripModel& strip) {
    if (SpaceOfStrip(&strip) == space) return;
    std::vector<int> ids;
    for (const tabs::TabEntry& e : strip.tabs()) {
      if (want.count(e.id)) ids.push_back(e.id);
    }
    if (!ids.empty()) sources.emplace_back(&strip, std::move(ids));
  };
  collect(strip_);
  for (auto& [id, parked] : parked_spaces_) collect(parked.strip);
  if (sources.empty()) return false;
  // Leaving the shown space: another of its tabs (or a new tab page) takes over first.
  std::vector<int> shown;
  for (auto& [strip, ids] : sources) {
    if (strip == &strip_) shown = ids;
  }
  if (!shown.empty()) {
    KeepWindowOpenFor(shown);  // Every shown tab goes: a new tab page stays (TAB-001).
    const std::set<int> leaving(shown.begin(), shown.end());
    if (leaving.count(active_tab_id_)) {
      if (const int next = CloseSuccessor(active_tab_id_, leaving)) ActivateTab(next);
    }
  }
  tabs::TabStripModel& dest = StripOfSpace(space);
  for (auto& [strip, ids] : sources) {
    // Whole groups come along (same id, name, color, mirror); a tab from part of a group leaves it.
    std::set<int> whole;
    for (int id : ids) {
      const int g = strip->Find(id)->group;
      if (g == 0 || whole.count(g)) continue;
      const std::vector<int> members = strip->GroupTabs(g);
      if (std::all_of(members.begin(), members.end(), [&](int m) { return want.count(m) > 0; })) {
        whole.insert(g);
        dest.AddGroup(*strip->FindGroup(g));
      }
    }
    for (int id : ids) {
      const tabs::TabEntry entry = *strip->Find(id);
      strip->Remove(id);
      dest.Insert(id, -1, entry.pinned, whole.count(entry.group) ? entry.group : 0);
      if (Tab* tab = FindTabById(id)) tab->space = space;
    }
  }
  ApplyTabVisibility();  // Moved tabs are hidden; they sleep like any background tab (MEM-001).
  // An emptied parked space stays (its active tab is gone).
  for (auto& [id, parked] : parked_spaces_) {
    if (!parked.strip.Contains(parked.active_id)) parked.active_id = 0;
  }
  NotifyStripChanged();
  return true;
}

bool VeyraWindow::DeleteSpace(const std::string& id, const std::string& move_to, bool close_tabs) {
  if (!spaces::FindSpace(space_list_, id) || space_list_.size() < 2) return false;
  const std::string target = move_to.empty() || move_to == id || !spaces::FindSpace(space_list_, move_to)
                                 ? spaces::AdjacentSpace(space_list_, id, id == space_list_.front().id ? 1 : -1)
                                 : move_to;
  if (active_space_ == id) SwitchSpace(target);
  std::vector<int> ids;
  if (auto it = parked_spaces_.find(id); it != parked_spaces_.end()) {
    for (const tabs::TabEntry& e : it->second.strip.tabs()) ids.push_back(e.id);
  }
  if (close_tabs) {
    CloseTabsQuietly(ids);  // Recently closed keeps them.
  } else if (!ids.empty()) {
    MoveTabsToSpace(ids, target);
  }
  parked_spaces_.erase(id);
  std::vector<spaces::Space> list = space_list_;
  spaces::RemoveSpace(list, id);
  SaveSpaceList(list);
  return true;
}

int VeyraWindow::CloseTabsQuietly(const std::vector<int>& ids) {
  int closed = 0;
  for (int id : ids) {
    const Tab* tab = FindTabById(id);
    if (!tab || tab->closing || !InAnyStrip(id)) continue;
    CloseTab(id);
    ++closed;
  }
  return closed;
}

// ---------------------------------------------------------------------------
// Sidebar

void VeyraWindow::PushSpacesState() {
  if (closing_ || is_private_) return;
  CefRefPtr<CefDictionaryValue> data = CefDictionaryValue::Create();
  data->SetString("active", active_space_);
  CefRefPtr<CefListValue> list = CefListValue::Create();
  for (const spaces::Space& s : space_list_) {
    CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
    d->SetString("id", s.id);
    d->SetString("name", s.name);
    d->SetString("icon", s.icon);
    d->SetString("color", s.color);
    int count = 0;
    if (s.id == active_space_) {
      count = strip_.count();
    } else if (auto it = parked_spaces_.find(s.id); it != parked_spaces_.end()) {
      count = it->second.strip.count();
    }
    d->SetInt("tabs", count);
    list->SetDictionary(list->GetSize(), d);
  }
  data->SetList("spaces", list);
  std::string json = Json(data);
  if (json == spaces_state_sent_) return;
  spaces_state_sent_ = std::move(json);
  PushEvent("spaces.state", data);
}

// ---------------------------------------------------------------------------
// TAB-013: sorting and cleaning up

std::vector<spaces::TidyTab> VeyraWindow::TidyTabs(const tabs::TabStripModel& strip) const {
  std::vector<spaces::TidyTab> out;
  for (const tabs::TabEntry& e : strip.tabs()) {
    const auto it = std::find_if(tabs_.begin(), tabs_.end(), [&](const auto& t) { return t && t->id == e.id; });
    if (it == tabs_.end() || (*it)->closing) continue;
    const Tab& tab = **it;
    spaces::TidyTab t;
    t.id = e.id;
    t.pinned = e.pinned;
    t.group = e.group;
    t.url = tab.url;
    t.title = tab.display_title();
    t.last_used_ms = tab.last_used_ms;
    t.active = e.id == active_tab_id_ && &strip == &strip_;
    t.audible = tab.audible.shown();
    t.keep_awake = tab.keep_awake;
    const tabs::TabGroup* group = e.group ? strip.FindGroup(e.group) : nullptr;
    t.mirrored = !tab.mirror_id.empty() || (group && !group->mirror_id.empty());
    t.ghost = tab.ghost;
    t.new_tab_page = IsNewTabPageUrl(tab.url);
    out.push_back(std::move(t));
  }
  return out;
}

bool VeyraWindow::SortTabs(spaces::SortMode mode) {
  const std::vector<int> order = spaces::SortedOrder(TidyTabs(strip_), mode);
  if (static_cast<int>(order.size()) != strip_.count()) return false;  // A tab is closing right now.
  // The strip again in the new order (groups and pinned tabs stay together: SortedOrder keeps them so).
  tabs::TabStripModel sorted;
  for (const tabs::TabGroup& g : strip_.OrderedGroups()) sorted.AddGroup(g);
  for (int id : order) {
    const tabs::TabEntry e = *strip_.Find(id);
    sorted.Insert(id, -1, e.pinned, e.group);
  }
  std::vector<int> got;
  for (const tabs::TabEntry& e : sorted.tabs()) got.push_back(e.id);
  if (got != order || sorted.tabs() == strip_.tabs()) return false;
  UndoScope undo(this, tabs::UndoKind::kMove);  // One undo step (TAB-016).
  strip_ = std::move(sorted);
  NotifyStripChanged();
  return true;
}

CefRefPtr<CefDictionaryValue> VeyraWindow::CleanupData(int days) const {
  days = std::clamp(days, spaces::kMinCleanupDays, spaces::kMaxCleanupDays);
  const int64_t now = WallNowMs();
  CefRefPtr<CefDictionaryValue> out = CefDictionaryValue::Create();
  out->SetBool("ok", true);
  out->SetInt("days", days);
  CefRefPtr<CefListValue> list = CefListValue::Create();
  for (const spaces::CleanupCandidate& c : spaces::CleanupCandidates(TidyTabs(strip_), now, days)) {
    const auto it = std::find_if(tabs_.begin(), tabs_.end(), [&](const auto& t) { return t && t->id == c.id; });
    if (it == tabs_.end()) continue;
    CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
    d->SetInt("id", c.id);
    d->SetString("title", (*it)->display_title());
    d->SetString("url", (*it)->url);
    d->SetString("favicon", (*it)->favicon);
    d->SetBool("stale", c.stale);
    d->SetBool("duplicate", c.duplicate);
    d->SetInt("idleDays", static_cast<int>(c.idle_ms / spaces::kDayMs));
    list->SetDictionary(list->GetSize(), d);
  }
  out->SetList("tabs", list);
  return out;
}

void VeyraWindow::ScheduleAutoClose() {
  if (closing_ || is_private_ || auto_close_timer_) return;
  prefs::Prefs& prefs = profile_->prefs();
  if (!prefs.IsRegistered(spaces::kAutoClosePref) ||
      spaces::AutoCloseDays(prefs.GetString(spaces::kAutoClosePref)) == 0) {
    return;  // Off: no timer at all.
  }
  auto_close_timer_ = true;
  // By window id: a closed window is not kept alive for an hour.
  CefPostDelayedTask(TID_UI, base::BindOnce([](int window_id) {
                       for (VeyraWindow* w : LiveWindows()) {
                         if (w->window_id_ != window_id) continue;
                         w->auto_close_timer_ = false;
                         w->RunAutoClose();
                         w->ScheduleAutoClose();
                       }
                     }, window_id_),
                     spaces::kAutoCloseCheckMs);
}

void VeyraWindow::RunAutoClose() {
  if (closing_ || is_private_ || !window_) return;
  prefs::Prefs& prefs = profile_->prefs();
  const int days =
      prefs.IsRegistered(spaces::kAutoClosePref) ? spaces::AutoCloseDays(prefs.GetString(spaces::kAutoClosePref)) : 0;
  if (days == 0) return;
  const int64_t now = WallNowMs();
  std::vector<int> ids = spaces::AutoCloseIds(TidyTabs(strip_), now, days);
  for (const auto& [space, parked] : parked_spaces_) {
    const std::vector<int> more = spaces::AutoCloseIds(TidyTabs(parked.strip), now, days);
    ids.insert(ids.end(), more.begin(), more.end());
  }
  const int closed = CloseTabsQuietly(ids);
  if (closed == 0) return;
  auto_closed_ += closed;
  WindowNotice notice;
  notice.id = "spaces.autoClosed";
  notice.text = (closed == 1 ? std::string("Closed 1 tab") : "Closed " + std::to_string(closed) + " tabs") +
                " not used for " + std::to_string(days) + (days == 1 ? " day" : " days") +
                ". Recently closed on the new tab page has them.";
  notice.style = NoticeStyle::kCalm;
  ShowNotice(std::move(notice));
}

// ---------------------------------------------------------------------------
// Bridge (docs/bridge/spaces.md)

bool VeyraWindow::HandleSpacesCommand(const std::string& cmd, CefRefPtr<CefDictionaryValue> args,
                                      CefRefPtr<Callback> callback) {
  if (cmd.rfind("spaces.", 0) != 0) return false;
  auto fail = [&](int code, const char* message) {
    callback->Failure(code, message);
    return true;
  };
  auto ok = [&]() {
    callback->Success("{\"ok\":true}");
    return true;
  };
  if (is_private_) return fail(403, "spaces are not available in private windows");
  if (cmd == "spaces.list") {
    spaces_state_sent_.clear();
    PushSpacesState();  // The sidebar's chunk may have loaded after the last one.
    callback->Success(spaces_state_sent_.empty() ? std::string("{\"ok\":true}") : spaces_state_sent_);
    return true;
  }
  if (cmd == "spaces.switch") {
    const std::optional<std::string> id = StrArg(args, "id");
    if (!id || !spaces::FindSpace(space_list_, *id)) return fail(404, "unknown space");
    SwitchSpace(*id);
    return ok();
  }
  if (cmd == "spaces.step") {
    const int delta = IntArg(args, "delta").value_or(0);
    if (delta != 1 && delta != -1) return fail(400, "expected {delta: -1|1}");
    callback->Success(std::string("{\"ok\":true,\"switched\":") + (SwitchSpaceBy(delta) ? "true" : "false") + "}");
    return true;
  }
  if (cmd == "spaces.create") {
    // {name?, icon?, color?, switch?: bool, ids?: [tab ids to move there]}
    std::vector<spaces::Space> list = space_list_;
    if (list.size() >= spaces::kMaxSpaces) return fail(409, "too many spaces");
    const std::string name =
        StrArg(args, "name").value_or("Space " + std::to_string(list.size() + 1));
    std::string id;
    if (!spaces::AddSpace(list, name, StrArg(args, "icon").value_or(""), StrArg(args, "color").value_or(NextColor(list)),
                          Random, &id)) {
      return fail(409, "cannot add a space");
    }
    SaveSpaceList(list);
    LoadSpaceList();  // (Saved: also when the observer runs later.)
    std::vector<int> ids;
    if (args->GetType("ids") == VTYPE_LIST) {
      CefRefPtr<CefListValue> l = args->GetList("ids");
      for (size_t i = 0; i < l->GetSize() && i < static_cast<size_t>(kMaxIds); ++i) {
        if (l->GetType(i) == VTYPE_INT) ids.push_back(l->GetInt(i));
        if (l->GetType(i) == VTYPE_DOUBLE) ids.push_back(static_cast<int>(l->GetDouble(i)));
      }
    }
    if (!ids.empty()) MoveTabsToSpace(ids, id);
    if (args->GetType("switch") == VTYPE_BOOL && args->GetBool("switch")) SwitchSpace(id);
    PushSpacesState();
    callback->Success("{\"ok\":true,\"id\":\"" + id + "\"}");
    return true;
  }
  if (cmd == "spaces.update") {
    const std::optional<std::string> id = StrArg(args, "id");
    std::vector<spaces::Space> list = space_list_;
    if (!id || !spaces::UpdateSpace(list, *id, StrArg(args, "name"), StrArg(args, "icon"), StrArg(args, "color"))) {
      return fail(404, "unknown space");
    }
    SaveSpaceList(list);
    return ok();
  }
  if (cmd == "spaces.reorder") {
    const std::optional<std::string> id = StrArg(args, "id");
    const std::optional<int> index = IntArg(args, "index");
    std::vector<spaces::Space> list = space_list_;
    if (!id || !index || !spaces::MoveSpace(list, *id, *index)) return fail(404, "unknown space");
    SaveSpaceList(list);
    return ok();
  }
  if (cmd == "spaces.delete") {
    // {id, moveTo?: space id (default: the one before it), close?: true closes its tabs instead}
    const std::optional<std::string> id = StrArg(args, "id");
    if (!id || !spaces::FindSpace(space_list_, *id)) return fail(404, "unknown space");
    if (space_list_.size() < 2) return fail(409, "the last space cannot be deleted");
    const bool close = args->GetType("close") == VTYPE_BOOL && args->GetBool("close");
    DeleteSpace(*id, StrArg(args, "moveTo").value_or(""), close);
    return ok();
  }
  if (cmd == "spaces.moveTabs") {
    // {space, ids?: [tab ids], group?: a group id (all its tabs)}
    const std::optional<std::string> space = StrArg(args, "space");
    if (!space || !spaces::FindSpace(space_list_, *space)) return fail(404, "unknown space");
    std::vector<int> ids;
    if (args->GetType("ids") == VTYPE_LIST) {
      CefRefPtr<CefListValue> l = args->GetList("ids");
      if (l->GetSize() > static_cast<size_t>(kMaxIds)) return fail(400, "too many tabs");
      for (size_t i = 0; i < l->GetSize(); ++i) {
        if (l->GetType(i) == VTYPE_INT) ids.push_back(l->GetInt(i));
        if (l->GetType(i) == VTYPE_DOUBLE) ids.push_back(static_cast<int>(l->GetDouble(i)));
      }
    }
    if (const std::optional<int> g = IntArg(args, "group"); g && *g > 0) {
      if (tabs::TabStripModel* strip = StripOfGroup(*g)) {
        for (int id : strip->GroupTabs(*g)) ids.push_back(id);
      }
    }
    for (int id : ids) {
      if (!InAnyStrip(id)) return fail(404, "unknown tab");
    }
    if (ids.empty()) return fail(400, "expected {space, ids: [...]} or {space, group}");
    callback->Success(std::string("{\"ok\":true,\"moved\":") + (MoveTabsToSpace(ids, *space) ? "true" : "false") +
                      "}");
    return true;
  }
  if (cmd == "spaces.sortTabs") {
    spaces::SortMode mode;
    if (!spaces::ParseSortMode(StrArg(args, "by").value_or(""), &mode)) {
      return fail(400, "expected {by: \"site\"|\"title\"|\"lastUsed\"}");
    }
    callback->Success(std::string("{\"ok\":true,\"changed\":") + (SortTabs(mode) ? "true" : "false") + "}");
    return true;
  }
  if (cmd == "spaces.cleanupList") {
    callback->Success(Json(CleanupData(IntArg(args, "days").value_or(spaces::kDefaultCleanupDays))));
    return true;
  }
  if (cmd == "spaces.cleanupClose") {
    // {ids}: tabs of the shown space; one undo step (TAB-016), recently closed lists them.
    if (args->GetType("ids") != VTYPE_LIST) return fail(400, "expected {ids: [...]}");
    CefRefPtr<CefListValue> l = args->GetList("ids");
    if (l->GetSize() == 0 || l->GetSize() > static_cast<size_t>(kMaxIds)) return fail(400, "expected {ids: [...]}");
    std::vector<int> ids;
    for (size_t i = 0; i < l->GetSize(); ++i) {
      int id = l->GetType(i) == VTYPE_INT ? l->GetInt(i)
               : l->GetType(i) == VTYPE_DOUBLE ? static_cast<int>(l->GetDouble(i))
                                                : 0;
      if (id <= 0 || !strip_.Contains(id)) return fail(404, "unknown tab");
      ids.push_back(id);
    }
    UndoScope undo(this, tabs::UndoKind::kClose);
    CloseTabs(ids);
    callback->Success("{\"ok\":true,\"count\":" + std::to_string(ids.size()) + "}");
    return true;
  }
#if VEYRA_TEST_HOOKS
  if (cmd == "spaces.testState") {
    // tests/spaces: where every tab is, as the window sees it.
    CefRefPtr<CefDictionaryValue> out = CefDictionaryValue::Create();
    out->SetBool("ok", true);
    out->SetString("active", active_space_);
    out->SetInt("activeTab", active_tab_id_);
    out->SetInt("autoClosed", auto_closed_);
    out->SetBool("autoCloseTimer", auto_close_timer_);
    for (const WindowNotice& n : notices_) {
      if (n.id == "spaces.autoClosed") out->SetString("notice", n.text);
    }
    CefRefPtr<CefDictionaryValue> by_space = CefDictionaryValue::Create();
    auto ids_of = [](const tabs::TabStripModel& strip) {
      CefRefPtr<CefListValue> ids = CefListValue::Create();
      for (const tabs::TabEntry& e : strip.tabs()) ids->SetInt(ids->GetSize(), e.id);
      return ids;
    };
    by_space->SetList(active_space_, ids_of(strip_));
    for (const auto& [space, parked] : parked_spaces_) by_space->SetList(space, ids_of(parked.strip));
    out->SetDictionary("tabs", by_space);
    CefRefPtr<CefListValue> visible = CefListValue::Create();
    for (const auto& tab : tabs_) {
      if (!tab->closing && tab->browser &&
          platform::IsTabWindowVisible(tab->browser->GetHost()->GetWindowHandle())) {
        visible->SetInt(visible->GetSize(), tab->id);
      }
    }
    out->SetList("visible", visible);
    CefRefPtr<CefListValue> order = CefListValue::Create();
    for (const auto& tab : tabs_) {
      if (tab->closing) continue;
      CefRefPtr<CefDictionaryValue> t = CefDictionaryValue::Create();
      t->SetInt("id", tab->id);
      t->SetString("space", tab->space);
      t->SetString("url", tab->url);
      t->SetDouble("lastUsed", static_cast<double>(tab->last_used_ms));
      t->SetBool("sleeping", tab->lazy && !tab->browser);
      order->SetDictionary(order->GetSize(), t);
    }
    out->SetList("order", order);
    callback->Success(Json(out));
    return true;
  }
  if (cmd == "spaces.testAge") {
    // {id, days}: the tab was last used |days| ago (cleanup and auto-close tests).
    const std::optional<int> id = IntArg(args, "id");
    const std::optional<int> days = IntArg(args, "days");
    Tab* tab = id ? FindTabById(*id) : nullptr;
    if (!tab || !days) return fail(404, "unknown tab");
    tab->last_used_ms = WallNowMs() - static_cast<int64_t>(*days) * spaces::kDayMs;
    NotifyStripChanged();  // The session saves the new time.
    return ok();
  }
  if (cmd == "spaces.testFingers") {
    // {type: "down" | "move" | "up", dx}: a two-finger trackpad swipe over the middle of the sidebar, as NSEvents
    // posted to Veyra's own event queue (macOS; wheel_mac.mm PostTestFingers, never system input). {ok: false} on
    // Windows (the e2e uses DevTools wheel events there).
    if (!ui_view_ || !ui_browser_) return fail(409, "no sidebar");
    const CefRect r = ui_view_->GetBoundsInScreen();
    const double dx = args->GetType("dx") == VTYPE_DOUBLE ? args->GetDouble("dx") : IntArg(args, "dx").value_or(0);
    const bool posted = wheel::input::PostTestFingers(ui_browser_->GetHost()->GetWindowHandle(),
                                                      StrArg(args, "type").value_or("").c_str(), r.x + r.width / 2.0,
                                                      r.y + r.height / 2.0, dx, 0);
    callback->Success(std::string("{\"ok\":") + (posted ? "true" : "false") + "}");
    return true;
  }
  if (cmd == "spaces.testAutoClose") {
    RunAutoClose();
    callback->Success("{\"ok\":true,\"autoClosed\":" + std::to_string(auto_closed_) + "}");
    return true;
  }
#endif
  return fail(404, "unknown command");
}

}  // namespace veyra
