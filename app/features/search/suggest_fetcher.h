// Fetches remote search suggestions through Chromium's network stack
// (CefURLRequest, ARC-007) for the search feature (OMN-003, OMN-007).
//
// One request per window at most: a new Request() for a window cancels the
// one before it (its callback gets "cancelled"), and each request waits
// kSuggestDebounceMs before it is sent, so a burst of keystrokes sends one
// request for the last one. Requests carry no cookies or stored credentials
// (UR_FLAG_ALLOW_STORED_CREDENTIALS not set), skip the HTTP cache, refuse
// redirects and time out after kSuggestTimeoutMs. Endpoint register:
// docs/NETWORK_ENDPOINTS.md R4. UI thread only.

#pragma once

#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "include/cef_request_context.h"

namespace veyra::search {

class SuggestFetcher {
 public:
  // |status|: "ok" (items may be empty), "cancelled", "error", "timeout".
  using Done = std::function<void(std::vector<std::string> items, const std::string& status)>;

  SuggestFetcher();
  ~SuggestFetcher();
  SuggestFetcher(const SuggestFetcher&) = delete;
  SuggestFetcher& operator=(const SuggestFetcher&) = delete;

  // Replaces |window_id|'s pending request. |done| runs exactly once (on the
  // UI thread), unless the fetcher is destroyed first (CancelAll runs it).
  // |query| is what the reply is matched against (ParseSuggestResponse).
  void Request(int window_id, std::string url, std::string query,
               CefRefPtr<CefRequestContext> context, Done done);
  // Cancels |window_id|'s pending request ("cancelled").
  void Cancel(int window_id);
  void CancelAll();

  struct Pending;

 private:
  void Start(std::weak_ptr<Pending> weak);

  std::map<int, std::shared_ptr<Pending>> pending_;
  std::shared_ptr<bool> alive_ = std::make_shared<bool>(true);
};

}  // namespace veyra::search
