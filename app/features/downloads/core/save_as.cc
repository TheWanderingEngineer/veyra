#include "app/features/downloads/core/save_as.h"

#include <algorithm>
#include <cctype>
#include <utility>

namespace veyra::downloads {

namespace {

bool StartsWithNoCase(std::string_view s, std::string_view prefix) {
  if (s.size() < prefix.size()) return false;
  for (size_t i = 0; i < prefix.size(); ++i) {
    if (std::tolower(static_cast<unsigned char>(s[i])) != prefix[i]) return false;
  }
  return true;
}

}  // namespace

std::string_view WithoutFragment(std::string_view url) {
  const size_t hash = url.find('#');
  return hash == std::string_view::npos ? url : url.substr(0, hash);
}

bool IsUnmatchableUrl(std::string_view url) {
  return url.empty() || StartsWithNoCase(url, "data:") || StartsWithNoCase(url, "blob:") ||
         StartsWithNoCase(url, "filesystem:");
}

void SaveAsRequests::Expire(int64_t now_ms) {
  requests_.erase(std::remove_if(requests_.begin(), requests_.end(),
                                 [now_ms](const Request& r) {
                                   // A clock step back also ends a request.
                                   return now_ms - r.time_ms > kSaveAsLifetimeMs || now_ms < r.time_ms;
                                 }),
                  requests_.end());
}

void SaveAsRequests::Note(int browser_id, std::string_view url, int64_t now_ms) {
  Expire(now_ms);
  Request r;
  r.browser_id = browser_id;
  r.any = IsUnmatchableUrl(url);
  // data: URLs can be megabytes: never kept.
  if (!r.any) r.url = std::string(WithoutFragment(url));
  r.time_ms = now_ms;
  requests_.push_back(std::move(r));
  if (requests_.size() > kMaxSaveAsRequests) {
    requests_.erase(requests_.begin(), requests_.begin() + (requests_.size() - kMaxSaveAsRequests));
  }
}

bool SaveAsRequests::Take(int browser_id, std::string_view original_url, std::string_view final_url,
                          int64_t now_ms) {
  Expire(now_ms);
  const std::string_view first = WithoutFragment(original_url);
  const std::string_view last = WithoutFragment(final_url);
  auto exact = std::find_if(requests_.begin(), requests_.end(), [&](const Request& r) {
    return r.browser_id == browser_id && !r.any && !r.url.empty() && (r.url == first || r.url == last);
  });
  if (exact != requests_.end()) {
    requests_.erase(exact);
    return true;
  }
  auto any = std::find_if(requests_.begin(), requests_.end(),
                          [&](const Request& r) { return r.browser_id == browser_id && r.any; });
  if (any != requests_.end()) {
    requests_.erase(any);
    return true;
  }
  return false;
}

}  // namespace veyra::downloads
