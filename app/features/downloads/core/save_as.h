// "Save link / image / video as" requests (DL-002, CTX-001). CEF-free; unit
// tested in tests/unit/downloads_save_as_test.cc.
//
// Like Chrome, a download started by a "Save ... as" menu item always shows
// the save dialog, while ordinary downloads follow downloads.askWhere. CEF
// does not say which downloads were started that way: Chromium marks them
// (DownloadUrlParameters::set_prompt) but CefDownloadItem has no accessor
// for it, and once Veyra's CefDownloadHandler decides the target, Chromium's
// own prompt logic never runs. So the window remembers the menu command
// (VeyraWindow::OnContextMenuCommand, which CEF calls just before Chromium
// executes its own item, and Veyra's own Alloy-menu items before they call
// StartDownload) as (browser, URL, time), and the downloads feature asks for
// a download of that browser whose first or final URL is that URL, within a
// short time. Each request is used once.
//
// Covers: DL-002 (ask where for "Save ... as")

#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace veyra::downloads {

// A request is forgotten this long after the menu command (the download
// starts once the server answers; a request that never became a download,
// e.g. the server refused it, must not make a later download ask).
inline constexpr int64_t kSaveAsLifetimeMs = 30'000;
// At most this many requests are kept (the oldest go first).
inline constexpr size_t kMaxSaveAsRequests = 16;

// The URL without its #fragment (Chromium downloads the URL without it).
std::string_view WithoutFragment(std::string_view url);

// A request whose URL cannot be compared with the download's: no URL (a
// canvas, or an image Chromium saves from its own pixels: SaveImageAt) or a
// data:/blob:/filesystem: URL. Such a request matches the next download of
// the same browser.
bool IsUnmatchableUrl(std::string_view url);

class SaveAsRequests {
 public:
  // A "Save ... as" item was picked in |browser_id| for |url| (may be empty).
  void Note(int browser_id, std::string_view url, int64_t now_ms);

  // True (and the request is used up) if a download of |browser_id| with
  // |original_url| (first URL of the redirect chain) and |final_url| was
  // started by a remembered request. Requests with a comparable URL are
  // preferred over unmatchable ones.
  bool Take(int browser_id, std::string_view original_url, std::string_view final_url, int64_t now_ms);

  size_t size() const { return requests_.size(); }

 private:
  struct Request {
    int browser_id = 0;
    std::string url;  // Without the fragment; empty if unmatchable.
    bool any = false;  // IsUnmatchableUrl.
    int64_t time_ms = 0;
  };
  void Expire(int64_t now_ms);

  std::vector<Request> requests_;  // Oldest first.
};

}  // namespace veyra::downloads
