// Process-wide downloader and cache of the new tab page's live (video) backgrounds (NTP-003; catalog and rules in
// core/live_catalog.h, bridge docs/bridge/newtab.md "Live backgrounds"). One instance serves every profile: each
// profile's newtab feature registers as a listener and forwards newtab.live events to its pages.
//
//  - Files: <user data root>/Veyra/backgrounds/<file> (shared by the profiles). A download is written to
//    "<file>.part" and renamed only after its size and SHA-256 match the catalog; a ".part" left by an interrupted
//    run is resumed with an HTTP Range request (a server that answers 200 starts it over). At the first use per
//    run the folder is cleaned (core StaleLiveFiles: files no longer in the catalog, wrong sizes).
//  - Source: <feed>/backgrounds/<file>, the update feed URL (UpdateClient::FeedUrl; test builds:
//    --veyra-livebg-base-test). Through Chromium's network stack on the global context like the update client:
//    no cookies or stored credentials, no HTTP cache, redirects refused. Nothing is fetched until a page asks
//    (the Customize panel lists the posters, a page shows or the user picks a live background).
//  - One transfer at a time, posters before videos; a network error is retried twice (after 2 s and 8 s, resuming),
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

  // {available, items: [Item]} (docs/bridge/newtab.md). With |posters|: posters not on disk yet are downloaded.
  CefRefPtr<CefDictionaryValue> List(bool posters);
  // The item of |id| (null if unknown).
  CefRefPtr<CefDictionaryValue> Item(const std::string& id);
  // Queues the poster and the video of |id|. False (and |why|) if unknown or no server is configured.
  bool Download(const std::string& id, std::string* why);
  // Cancels a transfer of |id| and deletes its files.
  bool Remove(const std::string& id, std::string* why);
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

  LiveBackgrounds() = default;
  void Init();
  void RefreshBase();
  void OnScanned(std::set<std::string> ready, std::map<std::string, uint64_t> parts);
  bool Enqueue(const std::string& file);
  void Pump();
  void StartFetch(const std::string& file);
  void OnData(const void* data, size_t size, int status);
  // |network|: the transfer itself failed (connection lost, timeout), whatever the HTTP status was.
  void OnFetchDone(int status, const std::string& error, bool network);
  void OnVerified(const std::string& file, bool ok, const std::string& error);
  void Fail(const std::string& file, const std::string& error, bool retry);
  void Notify(const std::string& file, bool progress);
  std::string PathOf(const std::string& file) const;
  CefRefPtr<CefDictionaryValue> ItemOf(const newtab::LiveBackground& e) const;
  const FileState* StateOf(const std::string& file) const;

  bool initialized_ = false;
  bool scanned_ = false;
  std::set<Listener*> listeners_;
  std::vector<newtab::LiveBackground> catalog_;
  std::string base_;    // feed base URL ("" = not available)
  std::string base_override_;  // test builds: --veyra-livebg-base-test
  std::string folder_;  // <user data root>/Veyra/backgrounds
  std::map<std::string, FileState> files_;  // by file name
  std::deque<std::string> queue_;
  std::string active_;  // file being fetched
  CefRefPtr<Fetch> fetch_;
  std::FILE* out_ = nullptr;
  bool out_checked_ = false;  // the first data of the response decided append vs. start over
  uint64_t resume_from_ = 0;
  std::map<std::string, int64_t> last_progress_;
  int generation_ = 0;

  std::mutex ready_lock_;
  std::map<std::string, std::string> ready_paths_;  // file -> path, verified (any thread, under ready_lock_)
};

}  // namespace veyra
