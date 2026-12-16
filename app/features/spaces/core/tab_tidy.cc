#include "app/features/spaces/core/tab_tidy.h"

#include <algorithm>
#include <map>

#include "app/core/tabs/tab_strip_model.h"

namespace veyra::spaces {
namespace {

std::string Lower(std::string_view s) {
  std::string out(s);
  for (char& c : out) {
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
  }
  return out;
}

bool Offerable(const TidyTab& t) {
  return !t.active && !t.pinned && !t.audible && !t.keep_awake && !t.mirrored && !t.ghost && !t.new_tab_page;
}

int64_t IdleMs(const TidyTab& t, int64_t now_ms) {
  if (t.active || t.last_used_ms <= 0) return 0;
  return std::max<int64_t>(0, now_ms - t.last_used_ms);
}

}  // namespace

int AutoCloseDays(std::string_view choice) {
  if (choice == "1d") return 1;
  if (choice == "3d") return 3;
  if (choice == "7d") return 7;
  if (choice == "14d") return 14;
  if (choice == "30d") return 30;
  return 0;
}

bool ParseSortMode(std::string_view name, SortMode* out) {
  if (name == "site") {
    *out = SortMode::kSite;
  } else if (name == "title") {
    *out = SortMode::kTitle;
  } else if (name == "lastUsed") {
    *out = SortMode::kLastUsed;
  } else {
    return false;
  }
  return true;
}

std::string SortSite(std::string_view url) {
  const size_t sep = url.find("://");
  if (sep == std::string_view::npos) return Lower(url);
  std::string_view rest = url.substr(sep + 3);
  rest = rest.substr(0, rest.find_first_of("/?#"));
  if (const size_t at = rest.rfind('@'); at != std::string_view::npos) rest.remove_prefix(at + 1);
  if (!rest.empty() && rest.front() != '[') rest = rest.substr(0, rest.find(':'));
  std::string host = Lower(rest);
  if (host.rfind("www.", 0) == 0) host.erase(0, 4);
  return host.empty() ? Lower(url) : host;
}

std::vector<int> SortedOrder(const std::vector<TidyTab>& tabs, SortMode mode) {
  // Index in the current order breaks ties (stable).
  std::map<int, size_t> position;
  for (size_t i = 0; i < tabs.size(); ++i) position[tabs[i].id] = i;
  auto less = [&](const TidyTab& a, const TidyTab& b) {
    switch (mode) {
      case SortMode::kSite: {
        const std::string sa = SortSite(a.url), sb = SortSite(b.url);
        if (sa != sb) return sa < sb;
        const std::string ta = Lower(a.title), tb = Lower(b.title);
        if (ta != tb) return ta < tb;
        break;
      }
      case SortMode::kTitle: {
        const std::string ta = Lower(a.title), tb = Lower(b.title);
        if (ta != tb) return ta < tb;
        const std::string sa = SortSite(a.url), sb = SortSite(b.url);
        if (sa != sb) return sa < sb;
        break;
      }
      case SortMode::kLastUsed: {
        // Most recently used first; the active tab counts as used now.
        const int64_t ua = a.active ? INT64_MAX : a.last_used_ms;
        const int64_t ub = b.active ? INT64_MAX : b.last_used_ms;
        if (ua != ub) return ua > ub;
        break;
      }
    }
    return position[a.id] < position[b.id];
  };
  std::vector<int> out;
  std::vector<int> group_order;
  std::map<int, std::vector<TidyTab>> groups;
  std::vector<TidyTab> loose;
  for (const TidyTab& t : tabs) {
    if (t.pinned) {
      out.push_back(t.id);
    } else if (t.group != 0) {
      if (!groups.count(t.group)) group_order.push_back(t.group);
      groups[t.group].push_back(t);
    } else {
      loose.push_back(t);
    }
  }
  for (int g : group_order) {
    std::vector<TidyTab>& members = groups[g];
    std::stable_sort(members.begin(), members.end(), less);
    for (const TidyTab& t : members) out.push_back(t.id);
  }
  std::stable_sort(loose.begin(), loose.end(), less);
  for (const TidyTab& t : loose) out.push_back(t.id);
  return out;
}

std::vector<CleanupCandidate> CleanupCandidates(const std::vector<TidyTab>& tabs, int64_t now_ms, int days) {
  days = std::clamp(days, kMinCleanupDays, kMaxCleanupDays);
  const int64_t limit = days * kDayMs;
  // Duplicates: per page, the copy kept is the active one, else the most recently used (else the first).
  std::map<std::string, const TidyTab*> keeper;
  std::map<std::string, int> count;
  auto score = [](const TidyTab& t) { return t.active ? INT64_MAX : t.last_used_ms; };
  for (const TidyTab& t : tabs) {
    if (!tabs::IsDuplicateCheckUrl(t.url)) continue;
    const std::string key = tabs::DuplicateKey(t.url);
    ++count[key];
    auto it = keeper.find(key);
    // A copy that cannot be offered (pinned, playing, ...) is kept first: the others are its duplicates.
    const bool better = it == keeper.end() || (!Offerable(t) && Offerable(*it->second)) ||
                        (Offerable(t) == Offerable(*it->second) && score(t) > score(*it->second));
    if (better) keeper[key] = &t;
  }
  std::vector<CleanupCandidate> out;
  for (const TidyTab& t : tabs) {
    if (!Offerable(t)) continue;
    CleanupCandidate c;
    c.id = t.id;
    c.idle_ms = IdleMs(t, now_ms);
    c.stale = t.last_used_ms > 0 && c.idle_ms >= limit;
    if (tabs::IsDuplicateCheckUrl(t.url)) {
      const std::string key = tabs::DuplicateKey(t.url);
      c.duplicate = count[key] > 1 && keeper[key] != &t;
    }
    if (c.stale || c.duplicate) out.push_back(c);
  }
  return out;
}

std::vector<int> AutoCloseIds(const std::vector<TidyTab>& tabs, int64_t now_ms, int days) {
  std::vector<int> out;
  for (const CleanupCandidate& c : CleanupCandidates(tabs, now_ms, days)) {
    if (c.stale) out.push_back(c.id);
  }
  return out;
}

}  // namespace veyra::spaces
