#include "app/features/downloads/core/download_gesture.h"

#include <algorithm>
#include <iterator>
#include <utility>

namespace veyra::downloads {

namespace {

// cef_transition_type_t values (duplicated so this file stays CEF-free).
constexpr uint32_t kSourceMask = 0xFF;
constexpr uint32_t kExplicit = 1;          // Address bar, LoadURL (a tab Veyra opens).
constexpr uint32_t kAutoBookmark = 2;
constexpr uint32_t kGenerated = 5;         // Address-bar search.
constexpr uint32_t kKeyword = 9;
constexpr uint32_t kKeywordGenerated = 10;

constexpr size_t kMaxWebDownloads = 64;
constexpr size_t kMaxChainsPerBrowser = 16;
constexpr size_t kMaxChainUrls = 24;

// Fragments are not sent with requests.
std::string_view WithoutFragment(std::string_view url) { return url.substr(0, url.find('#')); }

bool SameUrl(std::string_view a, std::string_view b) {
  return !a.empty() && WithoutFragment(a) == WithoutFragment(b);
}

}  // namespace

bool IsBrowserInitiatedTransition(uint32_t transition) {
  // Links, forms, frames, script-opened windows and reloads can all come from
  // the page (a page can reload itself, or go back): they count only with
  // Chromium's user-gesture bit.
  const uint32_t source = transition & kSourceMask;
  return source == kExplicit || source == kAutoBookmark || source == kGenerated || source == kKeyword ||
         source == kKeywordGenerated;
}

void GestureTracker::Expire(int64_t now_ms) {
  while (!web_downloads_.empty() &&
         (now_ms - web_downloads_.front().second > kGestureWindowMs || web_downloads_.size() > kMaxWebDownloads)) {
    web_downloads_.pop_front();
  }
  for (auto it = chains_.begin(); it != chains_.end();) {
    auto& list = it->second;
    // The newest main-frame chain older than the window stays: it is the page
    // the tab shows (its age is checked at lookup).
    while (list.size() > kMaxChainsPerBrowser ||
           (list.size() > 1 && now_ms - list.front().start_ms > 10 * kGestureWindowMs)) {
      list.pop_front();
    }
    it = list.empty() ? chains_.erase(it) : std::next(it);
  }
}

void GestureTracker::NoteWebDownload(std::string url, int64_t now_ms) {
  web_downloads_.emplace_back(std::move(url), now_ms);
  Expire(now_ms);
}

void GestureTracker::NoteNavigation(int browser_id, bool main_frame, std::string url, bool user, bool is_redirect,
                                    int64_t now_ms) {
  auto& list = chains_[browser_id];
  if (is_redirect) {
    // Continues the frame's latest chain (same main_frame-ness).
    for (auto it = list.rbegin(); it != list.rend(); ++it) {
      if (it->main_frame != main_frame) continue;
      if (it->urls.size() < kMaxChainUrls) it->urls.push_back(std::move(url));
      return;
    }
  }
  Chain chain;
  chain.urls.push_back(std::move(url));
  chain.user = user;
  chain.main_frame = main_frame;
  chain.start_ms = now_ms;
  list.push_back(std::move(chain));
  Expire(now_ms);
}

void GestureTracker::Forget(int browser_id) { chains_.erase(browser_id); }

GestureTracker::Answer GestureTracker::Lookup(int browser_id, std::string_view original_url, std::string_view url,
                                              int64_t now_ms) const {
  const auto matches = [&](std::string_view u) { return SameUrl(u, original_url) || SameUrl(u, url); };
  // No CanDownload for it: Veyra started it for the user (Save as, Retry).
  const bool from_page = std::any_of(web_downloads_.begin(), web_downloads_.end(), [&](const auto& w) {
    return now_ms - w.second <= kGestureWindowMs && matches(w.first);
  });
  if (!from_page) return Answer::kUser;

  auto it = chains_.find(browser_id);
  if (it == chains_.end()) return Answer::kAskPage;
  const auto& list = it->second;
  // The download's own navigation chain, if it came from one (newest first).
  const Chain* own = nullptr;
  for (auto c = list.rbegin(); c != list.rend() && !own; ++c) {
    if (now_ms - c->start_ms > kGestureWindowMs) break;
    if (std::any_of(c->urls.begin(), c->urls.end(), matches)) own = &*c;
  }
  if (own && own->user) return Answer::kUser;
  // The page the download came from: the newest main-frame chain that is not
  // the download itself. Opened by the user within the window: not a
  // drive-by (a "download starts in 5 seconds" page).
  for (auto c = list.rbegin(); c != list.rend(); ++c) {
    if (&*c == own || !c->main_frame) continue;
    if (std::any_of(c->urls.begin(), c->urls.end(), matches)) continue;  // An earlier try of the same download.
    if (c->user && now_ms - c->start_ms <= kGestureWindowMs) return Answer::kUser;
    break;
  }
  return Answer::kAskPage;
}

size_t GestureTracker::SizeForTest() const {
  size_t n = web_downloads_.size();
  for (const auto& [id, list] : chains_) n += list.size();
  return n;
}

}  // namespace veyra::downloads
