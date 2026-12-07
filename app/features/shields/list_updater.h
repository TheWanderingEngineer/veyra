// Process-wide filter-list updater (SHLD-003): every 24 h (first check no
// sooner than 5 minutes after startup) each enabled list is fetched with
// CefURLRequest on the global request context (Chromium's network stack,
// ARC-007), with If-None-Match / If-Modified-Since, no cookies or stored
// credentials, no HTTP cache. Results go to ShieldsService, which keeps the
// last good copy on any failure. Endpoints: docs/NETWORK_ENDPOINTS.md R3.
// Disabled with --veyra-shields-no-update (tests) and by the autoUpdate
// setting (checks then only run on "Update now"). UI thread only.

#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace veyra {

class ListUpdater {
 public:
  static ListUpdater& Get();

  // Starts the periodic check timer (idempotent). |allow_auto| false: only
  // explicit UpdateNow() calls fetch anything.
  void Start(bool allow_auto);
  void Stop();
  // Fetches every enabled list now (no-op if an update is running).
  void UpdateNow();
  // Fetches one list now (a user list just added, or "Retry"), outside a
  // full update. User lists (SHLD-002) are fetched from their own address
  // only: no redirects are followed (a redirect is reported as an error).
  void FetchList(const std::string& id);

 private:
  class Fetch;
  static void StartFetch(const std::string& id, bool single);
  void Tick(int generation);
  void FetchNext();
  void OnFetched(const std::string& id, bool single, int status, std::string_view body,
                 std::string_view network_error, std::string_view etag,
                 std::string_view last_modified);

  bool started_ = false;
  bool allow_auto_ = false;
  int generation_ = 0;
  int64_t startup_ = 0;
  size_t next_index_ = 0;
  std::vector<std::string> ids_;  // The lists of the running update.
  bool running_ = false;
};

}  // namespace veyra
