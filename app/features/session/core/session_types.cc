#include "app/features/session/core/session_types.h"

#include <algorithm>
#include <map>

#include "app/core/internal_pages.h"
#include "app/core/tabs/tab_strip_model.h"
#include "app/features/spaces/core/space_list.h"

namespace veyra::session {
namespace {

bool StartsWithNoCase(std::string_view s, std::string_view prefix) {
  if (s.size() < prefix.size()) return false;
  for (size_t i = 0; i < prefix.size(); ++i) {
    char c = s[i];
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    if (c != prefix[i]) return false;
  }
  return true;
}

// Host of a veyra:// URL ("ui", "newtab", ...), "" otherwise.
std::string_view VeyraHost(std::string_view url) {
  if (!IsVeyraUrl(url)) return {};
  std::string_view rest = url.substr(8);  // "veyra://"
  return rest.substr(0, rest.find_first_of("/?#"));
}

}  // namespace

int SessionData::TabCount() const {
  int n = 0;
  for (const auto& w : windows) n += static_cast<int>(w.tabs.size());
  return n;
}

const SavedTab& ClosedItem::primary() const {
  static const SavedTab kEmpty;
  if (window.tabs.empty()) return kEmpty;
  const int i = std::clamp(window.active_index, 0,
                           static_cast<int>(window.tabs.size()) - 1);
  return window.tabs[static_cast<size_t>(i)];
}

std::string_view StartupModeName(StartupMode mode) {
  switch (mode) {
    case StartupMode::kRestore: return "restore";
    case StartupMode::kPages: return "pages";
    case StartupMode::kNewTab: break;
  }
  return "newtab";
}

std::optional<StartupMode> ParseStartupMode(std::string_view name) {
  if (name == "newtab") return StartupMode::kNewTab;
  if (name == "restore") return StartupMode::kRestore;
  if (name == "pages") return StartupMode::kPages;
  return std::nullopt;
}

bool IsSidebarUrl(std::string_view url) { return VeyraHost(url) == "ui"; }

bool IsNewTabPageUrl(std::string_view url) {
  return InternalPageHost(url) == "newtab";
}

bool IsRestorableUrl(std::string_view url) {
  if (url.empty() || url.size() > kMaxSavedUrlLength) return false;
  // The welcome tour (ONB-001) shows once: a saved session does not bring it back.
  if (IsVeyraUrl(url)) return !InternalPageHost(url).empty() && InternalPageHost(url) != "welcome";
  if (StartsWithNoCase(url, "javascript:")) return false;
  return true;
}

bool IsMeaningfulUrl(std::string_view url) {
  return IsRestorableUrl(url) && !IsNewTabPageUrl(url) &&
         !StartsWithNoCase(url, "about:blank");
}

bool HasMeaningfulTab(const SavedWindow& window) {
  return std::any_of(window.tabs.begin(), window.tabs.end(),
                     [](const SavedTab& t) { return IsMeaningfulUrl(t.url); });
}

bool HasMeaningfulTab(const SessionData& session) {
  return std::any_of(session.windows.begin(), session.windows.end(),
                     [](const SavedWindow& w) { return HasMeaningfulTab(w); });
}

bool IsValidStartupPage(std::string_view url) {
  if (url.empty() || url.size() > kMaxStartupPageLength) return false;
  for (char c : url) {
    const unsigned char u = static_cast<unsigned char>(c);
    if (u <= 0x20 || u == 0x7F) return false;
  }
  if (IsVeyraUrl(url)) return !InternalPageHost(url).empty();
  for (std::string_view scheme : {"http://", "https://"}) {
    if (StartsWithNoCase(url, scheme)) return url.size() > scheme.size();
  }
  return false;
}

std::string TruncateTitle(std::string_view title) {
  if (title.size() <= kMaxSavedTitleLength) return std::string(title);
  size_t end = kMaxSavedTitleLength;
  // Do not cut a UTF-8 sequence: back up over continuation bytes.
  while (end > 0 && (static_cast<unsigned char>(title[end]) & 0xC0) == 0x80) {
    --end;
  }
  return std::string(title.substr(0, end));
}

bool IsSavableFavicon(std::string_view favicon) {
  constexpr std::string_view kPrefix = "data:image/png;base64,";
  if (favicon.size() <= kPrefix.size() || favicon.size() > kMaxSavedFaviconLength ||
      favicon.substr(0, kPrefix.size()) != kPrefix) {
    return false;
  }
  for (char c : favicon.substr(kPrefix.size())) {
    const bool ok = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                    (c >= '0' && c <= '9') || c == '+' || c == '/' || c == '=';
    if (!ok) return false;
  }
  return true;
}

bool IsKnownGroupColor(std::string_view color) {
  return tabs::IsValidGroupColor(color);
}

std::string SanitizeSpaceRef(std::string_view id) {
  return spaces::IsValidSpaceId(id) ? std::string(id) : std::string();
}

void NormalizeGroups(SavedWindow& window) {
  std::map<int, int> renumber;  // old id -> new id
  std::vector<SavedGroup> groups;
  for (SavedTab& tab : window.tabs) {
    if (tab.pinned) tab.group = 0;
    if (tab.group == 0) continue;
    auto it = renumber.find(tab.group);
    if (it == renumber.end()) {
      auto g = std::find_if(window.groups.begin(), window.groups.end(),
                            [&](const SavedGroup& sg) { return sg.id == tab.group; });
      if (g == window.groups.end()) {
        tab.group = 0;
        continue;
      }
      SavedGroup copy = *g;
      copy.id = static_cast<int>(groups.size()) + 1;
      if (copy.title.size() > kMaxSavedGroupTitleLength) {
        copy.title = tabs::SanitizeGroupTitle(copy.title);
      }
      groups.push_back(std::move(copy));
      it = renumber.emplace(tab.group, groups.back().id).first;
    }
    tab.group = it->second;
  }
  window.groups = std::move(groups);
}

void ClearMirrorIds(SavedWindow& window) {
  for (SavedTab& tab : window.tabs) tab.mirror_id.clear();
  for (SavedGroup& group : window.groups) group.mirror_id.clear();
}

void DropGhostTabs(SavedWindow& window) {
  if (std::none_of(window.tabs.begin(), window.tabs.end(), [](const SavedTab& t) { return t.ghost; })) {
    return;
  }
  SavedWindow kept;
  kept.groups = window.groups;
  kept.placement = window.placement;
  int active = 0;  // The active tab, else the nearest kept tab before it.
  for (size_t i = 0; i < window.tabs.size(); ++i) {
    if (window.tabs[i].ghost) continue;
    if (static_cast<int>(i) <= window.active_index) active = static_cast<int>(kept.tabs.size());
    kept.tabs.push_back(window.tabs[i]);
  }
  kept.active_index = active;
  NormalizeGroups(kept);
  window = std::move(kept);
}

void DropGhostTabs(SessionData& session) {
  for (SavedWindow& w : session.windows) DropGhostTabs(w);
  std::erase_if(session.windows, [](const SavedWindow& w) { return w.tabs.empty(); });
}

SavedWindow AsleepWindow(const SavedWindow& window) {
  SavedWindow out;
  out.groups = window.groups;
  out.placement = window.placement;
  for (const SavedTab& t : window.tabs) {
    if (!t.pinned && IsNewTabPageUrl(t.url)) continue;
    out.tabs.push_back(t);
  }
  if (out.tabs.empty()) return SavedWindow{};
  SavedTab ntp;
  ntp.url = "veyra://newtab/";
  ntp.title = "New Tab";
  out.tabs.push_back(std::move(ntp));
  out.active_index = static_cast<int>(out.tabs.size()) - 1;
  NormalizeGroups(out);
  return out;
}

std::string PageNameForNotice(const SavedTab& tab) {
  constexpr size_t kMaxChars = 60;
  std::string name = tab.custom_title;
  if (name.empty()) {
    std::string_view url = tab.url;
    for (std::string_view scheme : {"https://", "http://"}) {
      if (!StartsWithNoCase(url, scheme)) continue;
      std::string_view host = url.substr(scheme.size());
      host = host.substr(0, host.find_first_of("/?#"));
      if (const size_t at = host.rfind('@'); at != std::string_view::npos) host = host.substr(at + 1);
      if (StartsWithNoCase(host, "www.")) host = host.substr(4);
      name = std::string(host);
      break;
    }
  }
  if (name.empty()) name = tab.title;
  if (name.empty()) name = tab.url;
  if (name.size() > kMaxChars) {
    size_t end = kMaxChars;
    while (end > 0 && (static_cast<unsigned char>(name[end]) & 0xC0) == 0x80) --end;
    name = name.substr(0, end) + "\xE2\x80\xA6";  // Ellipsis.
  }
  return name;
}

bool SavedPlacement::valid() const { return width > 0 && height > 0; }

SavedPlacement SanitizePlacement(const SavedPlacement& p) {
  const auto in_range = [](int v) {
    return v > -kMaxPlacementExtent && v < kMaxPlacementExtent;
  };
  if (p.width <= 0 || p.height <= 0 || p.width > kMaxPlacementExtent ||
      p.height > kMaxPlacementExtent || !in_range(p.x) || !in_range(p.y) ||
      p.state < 0 || p.state > 2) {
    SavedPlacement unknown;
    unknown.sidebar_hidden = p.sidebar_hidden;  // Not about the bounds: kept.
    return unknown;
  }
  SavedPlacement out = p;
  // Only a full screen window can be in the system's full screen.
  if (out.state != 2) out.system_fullscreen = false;
  return out;
}

}  // namespace veyra::session
