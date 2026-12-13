// One plain download of a list file (Shields filter lists, SHLD-003; the dangerous-site lists, SAFE-001):
// a GET with CefURLRequest on the global request context (Chromium's network stack, ARC-007), no cookies or
// stored credentials, no HTTP cache (conditional headers are the caller's), no retry on 5xx, a size cap
// (the download is cancelled past it) and optionally no redirects. UI thread.

#pragma once

#include <cstddef>
#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace veyra {

struct ListDownloadResult {
  int status = 0;              // HTTP status; 0 when |error| is set.
  std::string body;            // Empty when |error| is set.
  std::string error;           // "" or a short reason: "list too large", "network error <n>", a redirect.
  bool too_large = false;      // The size cap was hit.
  bool redirected = false;     // |stop_on_redirect| and the server answered with a redirect (not 304).
  std::string location;        // Its Location header (at most 300 bytes + "...").
  std::string etag;
  std::string last_modified;
};

struct ListDownloadRequest {
  std::string url;
  std::vector<std::pair<std::string, std::string>> headers;  // e.g. If-None-Match.
  size_t max_bytes = 0;
  bool stop_on_redirect = false;
};

// Starts the download; |done| runs on the UI thread with the result.
void DownloadList(ListDownloadRequest request, std::function<void(ListDownloadResult)> done);

}  // namespace veyra
