// Favorite live backgrounds (NTP-010): the clips the user marked with the heart in the library, kept whether or not
// their video is on this device (only the clip in use stays downloaded, NTP-007), so a favorite can be found and
// downloaded again in one click from the library's "Favorites" list. CEF-free, unit tested
// (tests/unit/newtab_live_favorites_test.cc).
//
// Stored per profile in prefs, as a set of marks: for every clip ever marked, whether it is a favorite now and when
// that last changed (ms since the epoch). Text form, sorted by id: "+rain-cat@1765000000000 -snow@1765000000500"
// ("+" favorite, "-" removed). Two prefs:
//   newtab.liveFavoritesLocal   this device's marks (device-local)
//   newtab.liveFavorites        the synced copy: the settings collection syncs it like any other pref (settings_sync.h
//                               allow-list; one record, last writer wins)
// Because the synced record is whole-record last-writer-wins, two devices that change favorites before they see each
// other's change would lose one side's change if the record were the only copy. So a device merges: whenever the
// synced pref changes (or differs at start), the local marks and the synced ones are merged mark by mark (the later
// change wins, also for removals: a removal is a mark, not a missing entry); the result becomes the local marks, and
// is written back to the synced pref when it differs from what arrived (so the other device gets this one's changes,
// merges them in turn, and both settle on the same set without writing again). A local toggle updates both prefs.
// Favorites sync whenever the settings collection syncs; the background's own switch (syncBackground) is about the
// background a device shows, not about the library's favorites. Older builds do not list the pref: they ignore it.
//
// At most kMaxFavoriteMarks marks: the oldest removals go first, then the oldest favorites.

#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace veyra::newtab {

inline constexpr char kLiveFavoritesPref[] = "newtab.liveFavorites";
inline constexpr char kLiveFavoritesLocalPref[] = "newtab.liveFavoritesLocal";
inline constexpr size_t kMaxFavoriteMarks = 512;

struct FavoriteMark {
  bool on = false;
  int64_t at = 0;  // ms since the epoch of the last change
  bool operator==(const FavoriteMark&) const = default;
};
using FavoriteMarks = std::map<std::string, FavoriteMark, std::less<>>;

// The marks of |text|; malformed tokens (bad id, sign or time) are skipped, a repeated id keeps its latest mark.
FavoriteMarks ParseFavorites(std::string_view text);
// Canonical text (sorted by id), capped at kMaxFavoriteMarks.
std::string EncodeFavorites(const FavoriteMarks& marks);
// Mark by mark, the later change wins; at the same time, "favorite" wins (both devices converge either way).
FavoriteMarks MergeFavorites(const FavoriteMarks& a, const FavoriteMarks& b);
// Marks |id| (a valid live id) as a favorite or not at |now_ms| (later than its previous mark, so a toggle on a
// device whose clock runs behind still counts). Returns false (and changes nothing) for an invalid id or when the
// mark already says so.
bool SetFavorite(FavoriteMarks& marks, std::string_view id, bool on, int64_t now_ms);
// The favorites (marks that are on), sorted by id.
std::vector<std::string> FavoriteIds(const FavoriteMarks& marks);

}  // namespace veyra::newtab
