#include "app/features/session/core/session_types.h"

#include <algorithm>

#include "app/core/internal_pages.h"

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
  if (IsVeyraUrl(url)) return !InternalPageHost(url).empty();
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

}  // namespace veyra::session
