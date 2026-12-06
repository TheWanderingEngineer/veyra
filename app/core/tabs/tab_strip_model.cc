#include "app/core/tabs/tab_strip_model.h"

#include <algorithm>
#include <map>
#include <set>

namespace veyra::tabs {

bool IsCustomGroupColor(std::string_view color) {
  return color.size() == 7 && color[0] == '#' &&
         std::all_of(color.begin() + 1, color.end(), [](char c) {
           return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
         });
}

bool IsValidGroupColor(std::string_view color) {
  return std::find(kGroupColors.begin(), kGroupColors.end(), color) !=
             kGroupColors.end() ||
         IsCustomGroupColor(color);
}

std::string SanitizeGroupTitle(std::string_view title) {
  std::string out;
  out.reserve(std::min(title.size(), kMaxGroupTitleBytes));
  for (char c : title) {
    const unsigned char u = static_cast<unsigned char>(c);
    if (u < 0x20 || u == 0x7F) continue;  // Includes newlines and tabs.
    out.push_back(c);
  }
  const size_t first = out.find_first_not_of(' ');
  if (first == std::string::npos) return {};
  out.erase(0, first);
  out.erase(out.find_last_not_of(' ') + 1);
  if (out.size() > kMaxGroupTitleBytes) {
    size_t end = kMaxGroupTitleBytes;
    // Do not cut a UTF-8 sequence: back up over continuation bytes.
    while (end > 0 && (static_cast<unsigned char>(out[end]) & 0xC0) == 0x80) --end;
    out.resize(end);
    out.erase(out.find_last_not_of(' ') + 1);
  }
  return out;
}

std::string SanitizeTabName(std::string_view name) {
  // One line: newlines and tabs become spaces, other controls go.
  std::string line;
  line.reserve(name.size());
  for (char c : name) {
    const unsigned char u = static_cast<unsigned char>(c);
    if (u == '\n' || u == '\r' || u == '\t') {
      line.push_back(' ');
    } else if (u >= 0x20 && u != 0x7F) {
      line.push_back(c);
    }
  }
  const size_t first = line.find_first_not_of(' ');
  if (first == std::string::npos) return {};
  std::string out;
  size_t chars = 0;
  for (size_t i = first; i < line.size(); ++i) {
    const unsigned char u = static_cast<unsigned char>(line[i]);
    // A new code point (not a continuation byte): stop at the cap.
    if ((u & 0xC0) != 0x80 && chars++ == kMaxTabNameChars) break;
    out.push_back(line[i]);
  }
  out.erase(out.find_last_not_of(' ') + 1);
  return out;
}

namespace {

std::string AsciiLower(std::string_view s) {
  std::string out(s);
  for (char& c : out) {
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
  }
  return out;
}

bool EndsWith(std::string_view s, std::string_view suffix) {
  return s.size() >= suffix.size() && s.substr(s.size() - suffix.size()) == suffix;
}

}  // namespace

std::string DuplicateKey(std::string_view url) {
  const std::string_view page = url.substr(0, url.find('#'));
  const size_t sep = page.find("://");
  if (sep == std::string_view::npos) return std::string(page);
  const std::string scheme = AsciiLower(page.substr(0, sep));
  const std::string_view rest = page.substr(sep + 3);
  const size_t end = rest.find_first_of("/?");
  std::string authority(rest.substr(0, end));
  const std::string_view tail = end == std::string_view::npos ? std::string_view() : rest.substr(end);
  // The host (after any user info) is case-insensitive; a default port is noise.
  const size_t at = authority.rfind('@');
  const size_t host = at == std::string::npos ? 0 : at + 1;
  authority = authority.substr(0, host) + AsciiLower(std::string_view(authority).substr(host));
  if ((scheme == "http" && EndsWith(authority, ":80")) || (scheme == "https" && EndsWith(authority, ":443"))) {
    authority.resize(authority.rfind(':'));
  }
  const size_t q = tail.find('?');
  std::string_view path = tail.substr(0, q);
  const std::string_view query = q == std::string_view::npos ? std::string_view() : tail.substr(q);
  if (!path.empty() && path.back() == '/') path.remove_suffix(1);
  return scheme + "://" + authority + std::string(path) + std::string(query);
}

bool IsDuplicateCheckUrl(std::string_view url) {
  const std::string head = AsciiLower(url.substr(0, 8));
  return head.rfind("http://", 0) == 0 || head.rfind("https://", 0) == 0 || head.rfind("file://", 0) == 0;
}

int TabStripModel::pinned_count() const {
  int n = 0;
  while (n < count() && tabs_[static_cast<size_t>(n)].pinned) ++n;
  return n;
}

int TabStripModel::IndexOf(int id) const {
  for (size_t i = 0; i < tabs_.size(); ++i) {
    if (tabs_[i].id == id) return static_cast<int>(i);
  }
  return -1;
}

const TabEntry* TabStripModel::Find(int id) const {
  const int i = IndexOf(id);
  return i < 0 ? nullptr : &tabs_[static_cast<size_t>(i)];
}

std::vector<TabGroup> TabStripModel::OrderedGroups() const {
  std::vector<TabGroup> out;
  int last = 0;
  for (const TabEntry& t : tabs_) {
    if (t.group == 0 || t.group == last) continue;
    last = t.group;
    if (const TabGroup* g = FindGroup(t.group)) out.push_back(*g);
  }
  return out;
}

const TabGroup* TabStripModel::FindGroup(int group_id) const {
  if (group_id == 0) return nullptr;
  for (const TabGroup& g : groups_) {
    if (g.id == group_id) return &g;
  }
  return nullptr;
}

TabGroup* TabStripModel::MutableGroup(int group_id) {
  return const_cast<TabGroup*>(FindGroup(group_id));
}

bool TabStripModel::SetGroupMirrorId(int group_id, const std::string& mirror_id) {
  TabGroup* group = MutableGroup(group_id);
  if (!group) return false;
  group->mirror_id = mirror_id;
  return true;
}

std::optional<std::pair<int, int>> TabStripModel::GroupRange(int group_id) const {
  if (group_id == 0) return std::nullopt;
  int first = -1, last = -1;
  for (int i = 0; i < count(); ++i) {
    if (tabs_[static_cast<size_t>(i)].group != group_id) continue;
    if (first < 0) first = i;
    last = i;
  }
  if (first < 0) return std::nullopt;
  return std::make_pair(first, last);
}

std::vector<int> TabStripModel::GroupTabs(int group_id) const {
  std::vector<int> out;
  for (const TabEntry& t : tabs_) {
    if (group_id != 0 && t.group == group_id) out.push_back(t.id);
  }
  return out;
}

bool TabStripModel::IsHidden(int id) const {
  const TabEntry* t = Find(id);
  const TabGroup* g = t ? FindGroup(t->group) : nullptr;
  return g && g->collapsed;
}

int TabStripModel::ClampIndex(int index, bool pinned, int group) const {
  const int n = count();
  const int p = pinned_count();
  if (index < 0 || index > n) index = n;
  if (pinned) return std::min(index, p);
  index = std::max(index, p);
  if (group != 0) {
    if (auto range = GroupRange(group)) {
      return std::clamp(index, range->first, range->second + 1);
    }
  }
  // Ungrouped (or a group with no tabs yet): never between two tabs of the
  // same group. Such a position moves to the end of that group.
  if (index > p && index < n) {
    const int before = tabs_[static_cast<size_t>(index - 1)].group;
    if (before != 0 && before == tabs_[static_cast<size_t>(index)].group) {
      return GroupRange(before)->second + 1;
    }
  }
  return index;
}

int TabStripModel::Insert(int id, int index, bool pinned, int group) {
  if (Contains(id)) return -1;
  if (pinned || !FindGroup(group)) group = 0;
  const int at = ClampIndex(index, pinned, group);
  tabs_.insert(tabs_.begin() + at, TabEntry{id, pinned, group});
  return at;
}

int TabStripModel::IndexBelow(int id, int* group) const {
  const int i = IndexOf(id);
  if (group) *group = 0;
  if (i < 0) return -1;
  const TabEntry& t = tabs_[static_cast<size_t>(i)];
  if (t.pinned) return pinned_count();
  if (group) *group = t.group;
  return i + 1;
}

bool TabStripModel::Remove(int id) {
  const int i = IndexOf(id);
  if (i < 0) return false;
  tabs_.erase(tabs_.begin() + i);
  PruneGroups();
  return true;
}

void TabStripModel::PruneGroups() {
  std::erase_if(groups_, [this](const TabGroup& g) { return !GroupRange(g.id); });
}

bool TabStripModel::Move(int id, int index, int group) {
  const int from = IndexOf(id);
  if (from < 0) return false;
  const std::vector<TabEntry> before = tabs_;
  TabEntry entry = tabs_[static_cast<size_t>(from)];
  tabs_.erase(tabs_.begin() + from);
  if (entry.pinned || !FindGroup(group)) group = 0;
  entry.group = group;
  // An index past the end means "last"; clamp before ClampIndex treats it so.
  index = std::min(index, count());
  const int at = ClampIndex(index, entry.pinned, group);
  tabs_.insert(tabs_.begin() + at, entry);
  PruneGroups();
  return tabs_ != before;
}

bool TabStripModel::MoveBy(int id, int delta) {
  const int i = IndexOf(id);
  if (i < 0 || (delta != -1 && delta != 1)) return false;
  TabEntry& t = tabs_[static_cast<size_t>(i)];
  const int n = count();
  const int p = pinned_count();
  const int j = i + delta;
  if (t.pinned) {
    if (j < 0 || j >= p) return false;
    std::swap(tabs_[static_cast<size_t>(i)], tabs_[static_cast<size_t>(j)]);
    return true;
  }
  if (t.group != 0) {
    const auto range = GroupRange(t.group);
    const bool at_edge = delta > 0 ? i == range->second : i == range->first;
    if (!at_edge) {
      std::swap(tabs_[static_cast<size_t>(i)], tabs_[static_cast<size_t>(j)]);
      return true;
    }
    // Leave the group, staying at the edge it was moved towards.
    const int group = t.group;
    if (delta > 0 || range->first == range->second) {
      // The last (or only) tab of the group: stays where it is, outside it.
      t.group = 0;
    } else {
      TabEntry entry = t;
      entry.group = 0;
      tabs_.erase(tabs_.begin() + i);
      tabs_.insert(tabs_.begin() + GroupRange(group)->first, entry);
    }
    PruneGroups();
    return true;
  }
  if (j < p || j >= n) return false;
  const int neighbour_group = tabs_[static_cast<size_t>(j)].group;
  if (neighbour_group == 0) {
    std::swap(tabs_[static_cast<size_t>(i)], tabs_[static_cast<size_t>(j)]);
    return true;
  }
  const TabGroup* g = FindGroup(neighbour_group);
  if (g && !g->collapsed) {
    t.group = neighbour_group;  // Joins at the edge it touches.
    return true;
  }
  // Jump over the whole collapsed group.
  const auto range = GroupRange(neighbour_group);
  TabEntry entry = t;
  tabs_.erase(tabs_.begin() + i);
  const int at = delta > 0 ? range->second : range->first;  // After erase.
  tabs_.insert(tabs_.begin() + at, entry);
  return true;
}

bool TabStripModel::SetPinned(int id, bool pinned) {
  const int i = IndexOf(id);
  if (i < 0) return false;
  TabEntry entry = tabs_[static_cast<size_t>(i)];
  if (entry.pinned == pinned) return false;
  tabs_.erase(tabs_.begin() + i);
  entry.pinned = pinned;
  entry.group = 0;
  const int at = pinned_count();  // End of the pinned area / first after it.
  tabs_.insert(tabs_.begin() + at, entry);
  PruneGroups();
  return true;
}

bool TabStripModel::AddGroup(const TabGroup& group) {
  if (group.id <= 0 || FindGroup(group.id)) return false;
  TabGroup g = group;
  g.title = SanitizeGroupTitle(g.title);
  if (!IsValidGroupColor(g.color)) g.color = std::string(kDefaultGroupColor);
  groups_.push_back(std::move(g));
  return true;
}

bool TabStripModel::CreateGroup(const TabGroup& group,
                                const std::vector<int>& ids) {
  if (ids.empty() || group.id <= 0 || FindGroup(group.id)) return false;
  std::set<int> unique;
  for (int id : ids) {
    if (!Contains(id)) return false;
    unique.insert(id);
  }
  for (int id : unique) SetPinned(id, false);
  // Selected tabs in list order, removed; the group goes where the first was.
  std::vector<TabEntry> moved;
  int anchor = -1;
  for (int i = 0; i < count(); ++i) {
    if (!unique.count(tabs_[static_cast<size_t>(i)].id)) continue;
    if (anchor < 0) anchor = i;
    moved.push_back(tabs_[static_cast<size_t>(i)]);
  }
  std::erase_if(tabs_, [&](const TabEntry& t) { return unique.count(t.id) > 0; });
  PruneGroups();
  const int at = ClampIndex(anchor, false, 0);
  for (TabEntry& t : moved) t.group = group.id;
  tabs_.insert(tabs_.begin() + at, moved.begin(), moved.end());
  AddGroup(group);
  return true;
}

bool TabStripModel::AddToGroup(int group_id, const std::vector<int>& ids) {
  if (!FindGroup(group_id) || !GroupRange(group_id)) return false;
  bool changed = false;
  for (int id : ids) {
    const TabEntry* t = Find(id);
    if (!t || t->group == group_id) continue;
    SetPinned(id, false);
    TabEntry entry = *Find(id);
    tabs_.erase(tabs_.begin() + IndexOf(id));
    PruneGroups();
    entry.group = group_id;
    tabs_.insert(tabs_.begin() + GroupRange(group_id)->second + 1, entry);
    changed = true;
  }
  return changed;
}

bool TabStripModel::RemoveFromGroup(const std::vector<int>& ids) {
  // Highest index first, so the tabs keep their relative order after the
  // group (each lands right after the group, before the ones done earlier).
  std::vector<std::pair<int, int>> order;  // (index, id)
  for (int id : ids) {
    const int i = IndexOf(id);
    if (i >= 0 && tabs_[static_cast<size_t>(i)].group != 0) order.emplace_back(i, id);
  }
  std::sort(order.begin(), order.end());
  order.erase(std::unique(order.begin(), order.end()), order.end());
  for (auto it = order.rbegin(); it != order.rend(); ++it) {
    const int i = IndexOf(it->second);
    TabEntry entry = tabs_[static_cast<size_t>(i)];
    const int group = entry.group;
    tabs_.erase(tabs_.begin() + i);
    entry.group = 0;
    const auto range = GroupRange(group);
    tabs_.insert(tabs_.begin() + (range ? range->second + 1 : i), entry);
  }
  PruneGroups();
  return !order.empty();
}

bool TabStripModel::Ungroup(int group_id) {
  if (!FindGroup(group_id)) return false;
  for (TabEntry& t : tabs_) {
    if (t.group == group_id) t.group = 0;
  }
  PruneGroups();
  std::erase_if(groups_, [&](const TabGroup& g) { return g.id == group_id; });
  return true;
}

bool TabStripModel::UpdateGroup(int group_id,
                                const std::optional<std::string>& title,
                                const std::optional<std::string>& color,
                                std::optional<bool> collapsed) {
  TabGroup* g = MutableGroup(group_id);
  if (!g || (color && !IsValidGroupColor(*color))) return false;
  if (title) g->title = SanitizeGroupTitle(*title);
  if (color) g->color = *color;
  if (collapsed) g->collapsed = *collapsed;
  return true;
}

bool TabStripModel::MoveGroup(int group_id, int index) {
  if (!GroupRange(group_id)) return false;
  const std::vector<TabEntry> before = tabs_;
  std::vector<TabEntry> block;
  for (const TabEntry& t : tabs_) {
    if (t.group == group_id) block.push_back(t);
  }
  std::erase_if(tabs_, [&](const TabEntry& t) { return t.group == group_id; });
  const int n = count();
  const int p = pinned_count();
  int at = (index < 0 || index > n) ? n : std::max(index, p);
  if (at > p && at < n) {
    const int other = tabs_[static_cast<size_t>(at - 1)].group;
    if (other != 0 && other == tabs_[static_cast<size_t>(at)].group) {
      const auto range = GroupRange(other);
      at = (at - range->first) <= (range->second + 1 - at) ? range->first
                                                            : range->second + 1;
    }
  }
  tabs_.insert(tabs_.begin() + at, block.begin(), block.end());
  return tabs_ != before;
}

std::vector<int> TabStripModel::OthersOf(int id) const {
  std::vector<int> out;
  if (!Contains(id)) return out;
  for (const TabEntry& t : tabs_) {
    if (t.id != id && !t.pinned) out.push_back(t.id);
  }
  return out;
}

bool TabStripModel::LeavesNoTab(const std::vector<int>& ids) const {
  if (tabs_.empty() || ids.empty()) return false;
  return std::all_of(tabs_.begin(), tabs_.end(), [&](const TabEntry& t) {
    return std::find(ids.begin(), ids.end(), t.id) != ids.end();
  });
}

bool TabStripModel::LeavesOnlyPinned(const std::vector<int>& ids) const {
  auto closing = [&](int id) { return std::find(ids.begin(), ids.end(), id) != ids.end(); };
  bool closes_unpinned = false, pinned_remain = false;
  for (const TabEntry& t : tabs_) {
    if (t.pinned) {
      pinned_remain = pinned_remain || !closing(t.id);
    } else if (closing(t.id)) {
      closes_unpinned = true;
    } else {
      return false;  // An unpinned tab stays.
    }
  }
  return closes_unpinned && pinned_remain;
}

std::vector<int> TabStripModel::Below(int id) const {
  std::vector<int> out;
  const int i = IndexOf(id);
  if (i < 0) return out;
  for (int k = i + 1; k < count(); ++k) {
    if (!tabs_[static_cast<size_t>(k)].pinned) out.push_back(tabs_[static_cast<size_t>(k)].id);
  }
  return out;
}

std::vector<int> TabStripModel::Above(int id) const {
  std::vector<int> out;
  const int i = IndexOf(id);
  for (int k = 0; k < i; ++k) {
    if (!tabs_[static_cast<size_t>(k)].pinned) out.push_back(tabs_[static_cast<size_t>(k)].id);
  }
  return out;
}

bool TabStripModel::MoveMany(const std::vector<int>& ids, int index, int group) {
  const std::set<int> want(ids.begin(), ids.end());
  std::vector<TabEntry> moved;
  for (const TabEntry& t : tabs_) {
    if (want.count(t.id)) moved.push_back(t);
  }
  if (moved.empty()) return false;
  const std::vector<TabEntry> before = tabs_;
  tabs_.erase(std::remove_if(tabs_.begin(), tabs_.end(), [&](const TabEntry& t) { return want.count(t.id) > 0; }),
              tabs_.end());
  // The group may have lost every tab just now; it is still known until PruneGroups.
  const bool known_group = group != 0 && FindGroup(group) != nullptr;
  int at = -1;
  for (TabEntry& e : moved) {
    e.group = e.pinned || !known_group ? 0 : group;
    const int wanted = at < 0 ? (index < 0 ? count() : std::min(index, count())) : at + 1;
    at = ClampIndex(wanted, e.pinned, e.group);
    tabs_.insert(tabs_.begin() + at, e);
  }
  PruneGroups();
  return tabs_ != before;
}

std::vector<int> TabStripModel::Duplicates(
    int keep_id, int active_id,
    const std::function<std::string(int)>& url_of) const {
  // For each URL: the tab to keep, chosen by preference.
  std::map<std::string, int> keeper;
  std::map<std::string, int> counts;
  auto rank = [&](const TabEntry& t) {
    if (t.id == keep_id) return 0;
    if (t.id == active_id) return 1;
    if (t.pinned) return 2;
    return 3;
  };
  for (const TabEntry& t : tabs_) {
    const std::string key = DuplicateKey(url_of(t.id));
    if (key.empty()) continue;
    ++counts[key];
    auto it = keeper.find(key);
    if (it == keeper.end() || rank(t) < rank(*Find(it->second))) keeper[key] = t.id;
  }
  std::vector<int> out;
  for (const TabEntry& t : tabs_) {
    const std::string key = DuplicateKey(url_of(t.id));
    if (key.empty() || counts[key] < 2 || keeper[key] == t.id || t.pinned) continue;
    out.push_back(t.id);
  }
  return out;
}

int TabStripModel::NearestOutsideGroup(int group_id) const {
  const auto range = GroupRange(group_id);
  if (!range) return 0;
  for (int i = range->second + 1; i < count(); ++i) {
    if (!IsHidden(tabs_[static_cast<size_t>(i)].id)) return tabs_[static_cast<size_t>(i)].id;
  }
  for (int i = range->first - 1; i >= 0; --i) {
    if (!IsHidden(tabs_[static_cast<size_t>(i)].id)) return tabs_[static_cast<size_t>(i)].id;
  }
  return 0;
}

bool TabStripModel::Valid() const {
  std::set<int> ids;
  bool unpinned_seen = false;
  std::set<int> closed_groups;  // Groups whose range has ended.
  int last_group = 0;
  for (const TabEntry& t : tabs_) {
    if (!ids.insert(t.id).second) return false;
    if (t.pinned) {
      if (unpinned_seen || t.group != 0) return false;
    } else {
      unpinned_seen = true;
    }
    if (t.group != last_group) {
      if (last_group != 0) closed_groups.insert(last_group);
      if (t.group != 0 && (closed_groups.count(t.group) || !FindGroup(t.group))) {
        return false;
      }
      last_group = t.group;
    }
  }
  std::set<int> group_ids;
  for (const TabGroup& g : groups_) {
    if (g.id <= 0 || !group_ids.insert(g.id).second || !GroupRange(g.id)) return false;
  }
  return true;
}

}  // namespace veyra::tabs
