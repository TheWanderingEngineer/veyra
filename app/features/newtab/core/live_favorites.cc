#include "app/features/newtab/core/live_favorites.h"

#include <algorithm>
#include <charconv>

#include "app/features/newtab/core/live_catalog.h"

namespace veyra::newtab {
namespace {

// Latest mark wins; at the same time a favorite wins.
bool Newer(const FavoriteMark& a, const FavoriteMark& b) { return a.at > b.at || (a.at == b.at && a.on && !b.on); }

// Drops the oldest removals, then the oldest favorites, until at most kMaxFavoriteMarks remain.
FavoriteMarks Capped(const FavoriteMarks& marks) {
  if (marks.size() <= kMaxFavoriteMarks) return marks;
  std::vector<std::pair<std::string, FavoriteMark>> list(marks.begin(), marks.end());
  std::stable_sort(list.begin(), list.end(), [](const auto& x, const auto& y) {
    if (x.second.on != y.second.on) return x.second.on;  // favorites first
    return x.second.at > y.second.at;                     // newest first
  });
  list.resize(kMaxFavoriteMarks);
  return FavoriteMarks(list.begin(), list.end());
}

}  // namespace

FavoriteMarks ParseFavorites(std::string_view text) {
  FavoriteMarks out;
  if (text.size() > kMaxFavoriteMarks * 64) return out;
  size_t i = 0;
  while (i < text.size()) {
    while (i < text.size() && text[i] == ' ') ++i;
    size_t end = text.find(' ', i);
    if (end == std::string_view::npos) end = text.size();
    const std::string_view token = text.substr(i, end - i);
    i = end;
    if (token.size() < 4 || (token[0] != '+' && token[0] != '-')) continue;
    const size_t at = token.rfind('@');
    if (at == std::string_view::npos || at < 2) continue;
    const std::string_view id = token.substr(1, at - 1);
    const std::string_view time = token.substr(at + 1);
    int64_t ms = 0;
    auto [ptr, ec] = std::from_chars(time.data(), time.data() + time.size(), ms);
    if (ec != std::errc() || ptr != time.data() + time.size() || ms < 0 || !IsValidLiveId(id)) continue;
    const FavoriteMark mark{token[0] == '+', ms};
    auto it = out.find(id);
    if (it == out.end()) {
      out.emplace(std::string(id), mark);
    } else if (Newer(mark, it->second)) {
      it->second = mark;
    }
  }
  return Capped(out);
}

std::string EncodeFavorites(const FavoriteMarks& marks) {
  std::string out;
  for (const auto& [id, mark] : Capped(marks)) {
    if (!out.empty()) out += ' ';
    out += mark.on ? '+' : '-';
    out += id;
    out += '@';
    out += std::to_string(mark.at);
  }
  return out;
}

FavoriteMarks MergeFavorites(const FavoriteMarks& a, const FavoriteMarks& b) {
  FavoriteMarks out = a;
  for (const auto& [id, mark] : b) {
    auto it = out.find(id);
    if (it == out.end()) {
      out.emplace(id, mark);
    } else if (Newer(mark, it->second)) {
      it->second = mark;
    }
  }
  return Capped(out);
}

bool SetFavorite(FavoriteMarks& marks, std::string_view id, bool on, int64_t now_ms) {
  if (!IsValidLiveId(id)) return false;
  auto it = marks.find(id);
  if (it == marks.end()) {
    if (!on) return false;  // never marked: nothing to remove
    marks.emplace(std::string(id), FavoriteMark{true, now_ms});
  } else {
    if (it->second.on == on) return false;
    it->second = FavoriteMark{on, std::max(now_ms, it->second.at + 1)};
  }
  marks = Capped(marks);
  return true;
}

std::vector<std::string> FavoriteIds(const FavoriteMarks& marks) {
  std::vector<std::string> out;
  for (const auto& [id, mark] : marks) {
    if (mark.on) out.push_back(id);
  }
  return out;
}

}  // namespace veyra::newtab
