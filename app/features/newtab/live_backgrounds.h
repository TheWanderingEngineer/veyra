// Process-wide downloader and cache of the new tab page's live (video) backgrounds (NTP-003; the library NTP-006, only the clip in use on disk NTP-007;
// catalog and rules in core/live_catalog.h, bridge docs/bridge/newtab.md "Live backgrounds"). One instance serves
// every profile: each profile's newtab feature registers as a listener and forwards newtab.live events to its pages.
//
//  - Files: <user data root>/Veyra/backgrounds/<file> (shared by the profiles). A download is written to
//    "<file>.part" and renamed only after its size and SHA-256 match the catalog; a ".part" left by an interrupted
//    run is resumed with an HTTP Range request (a server that answers 200 starts it over). At the first use per
//    run the folder is cleaned (core StaleLiveFiles: files no longer in the catalog, wrong sizes).
//  - Only the clip in use stays: once a clip is applied (a profile's config names it and its video is on disk),
//    every other downloaded video that no profile on this device uses is deleted (all profiles' newtab.db, read
//    on a file thread; any profile that cannot be read cancels the cleanup). Also once per run, shortly after the
//    start. Posters stay (small, the library shows them); hover previews are an LRU cache of at most
//    kLivePreviewCacheBytes.
//  - Source: <feed>/backgrounds/<file>, the update feed URL (UpdateClient::FeedUrl; test builds:
//    --veyra-livebg-base-test). Through Chromium's network stack on the global context like the update client:
//    no cookies or stored credentials, no HTTP cache, redirects refused. Nothing is fetched until a page asks:
//    posters of the library cards that come into view, a preview on hover or focus, the video of a clip that is
//    chosen or shown.
//  - Two lanes, one transfer each: videos, and small files (posters and previews, newest request first) so the
//    library's posters never wait behind a video. A network error is retried twice (after 2 s and 8 s, resuming),
//    then reported as failed until asked again. A hash mismatch deletes the file and is not retried by itself.
//  - The veyra://livebg/ origin (live_scheme.h) serves only files this class verified (ServablePath, any thread).
// UI thread unless noted.

#pragma once

#include <cstdint>
#include <cstdio>
#include <deque>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <vector>

#include "app/features/newtab/core/live_catalog.h"
#include "include/cef_values.h"

namespace veyra {

class LiveBackgrounds {
 public:
  class Listener {
   public:
    virtual ~Listener() = default;
    // The state of |id| changed (progress included, at most every 250 ms per file).
    virtual void OnLiveChanged(const std::string& id) = 0;
  };

  static LiveBackgrounds& Get();

  // The first listener prepares the cache folder (on a file thread).
  void AddListener(Listener* listener);
  void RemoveListener(Listener* listener);

  // {available, collections: [Collection], items: [Item]} (docs/bridge/newtab.md). With |posters|: every poster
  // not on disk yet is downloaded (tests; the library asks per card with Posters()).
  CefRefPtr<CefDictionaryValue> List(bool posters);
  // The item of |id| (null if unknown).
  CefRefPtr<CefDictionaryValue> Item(const std::string& id);
  // Queues the posters of |ids| that are not on disk yet (unknown ids are skipped); the number queued.
  int Posters(const std::vector<std::string>& ids);
  // Queues the hover preview of |id| ahead of other small files. False (and |why|) if unknown, without a preview
  // or no server is configured.
  bool Preview(const std::string& id, std::string* why);
  // Queues the poster and the video of |id|. False (and |why|) if unknown or no server is configured.
  bool Download(const std::string& id, std::string* why);
  // Cancels a transfer of |id| and deletes its video.
  bool Remove(const std::string& id, std::string* why);
  // A profile's config now shows |id| (saved by the page or a synced change): once its video is on disk, the
  // videos no profile uses are deleted.
  void Applied(const std::string& id);
  bool Known(const std::string& id) const;
  // Ids of the catalog (to check synced choices off the UI thread).
  std::set<std::string> KnownIds();

  // Any thread: the absolute path of |file| if it is a verified catalog file on disk, else "".
  std::string ServablePath(const std::string& file);

 private:
  enum class State { kNone, kQueued, kDownloading, kVerifying, kReady, kFailed };
  struct FileState {
    State state = State::kNone;
    uint64_t received = 0;  // bytes on disk (resumed part included)
    std::string error;
    int retries = 0;
  };
  class Fetch;
  // One transfer at a time per lane: 0 videos, 1 posters and previews.
  struct Lane {
    std::deque<std::string> queue;
    std::string active;  // file being fetched
    CefRefPtr<Fetch> fetch;
    std::FILE* out = nullptr;
    bool out_checked = false;  // the first data of the response decided append vs. start over
    uint64_t resume_from = 0;
  };

  LiveBackgrounds() = default;
  void Init();
  void RefreshBase();
  void OnScanned(std::set<std::string> ready, std::map<std::string, uint64_t> parts,
                 std::map<std::string, int64_t> preview_times);
  bool Enqueue(const std::string& file, bool first = false);
  int LaneOf(const std::string& file) const;
  void Pump();
  void StartFetch(int lane, const std::string& file);
  void CancelLane(int lane);
  void OnData(int lane, const void* data, size_t size, int status);
  // |network|: the transfer itself failed (connection lost, timeout), whatever the HTTP status was.
  void OnFetchDone(int lane, int status, const std::string& error, bool network);
  void OnVerified(const std::string& file, bool ok, const std::string& error);
  void Fail(const std::string& file, const std::string& error, bool retry);
  void Notify(const std::string& file, bool progress);
  // Deletes |file| (and its .part) from disk and forgets it (not servable any more).
  void Drop(const std::string& file);
  // The cleanup of unused videos (see the file comment); |keep| is the clip just applied ("" at start-up).
  void ScheduleCleanup(const std::string& keep, int64_t delay_ms);
  void RunCleanup(const std::string& keep);
  void EvictPreviews(const std::string& keep);
  std::string PathOf(const std::string& file) const;
  CefRefPtr<CefDictionaryValue> ItemOf(const newtab::LiveBackground& e) const;
  const FileState* StateOf(const std::string& file) const;
  bool IsReady(const std::string& file) const;

  bool initialized_ = false;
  bool scanned_ = false;
  std::set<Listener*> listeners_;
  std::vector<newtab::LiveBackground> catalog_;
  std::string base_;    // feed base URL ("" = not available)
  std::string base_override_;  // test builds: --veyra-livebg-base-test
  std::string folder_;  // <user data root>/Veyra/backgrounds
  std::map<std::string, FileState> files_;  // by file name
  Lane lanes_[2];
  std::map<std::string, int64_t> last_progress_;
  int generation_ = 0;
  // Hover previews: last use (a counter; file times at start-up) for the LRU cache.
  std::map<std::string, uint64_t> preview_used_;
  uint64_t use_tick_ = 0;
  // Cleanup: one at a time; another request meanwhile runs once the first is done.
  bool cleaning_ = false;
  // Videos verified in the last kFreshMs (by id): a clip the page is about to choose once ready is never cleaned.
  std::map<std::string, int64_t> fresh_;
  bool clean_again_ = false;
  std::string clean_again_keep_;

  std::mutex ready_lock_;
  std::map<std::string, std::string> ready_paths_;  // file -> path, verified (any thread, under ready_lock_)
};

}  // namespace veyra
