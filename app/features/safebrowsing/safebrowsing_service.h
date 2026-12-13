// The dangerous-site lists of the whole process (SAFE-001, docs/adr/0016-local-safe-browsing-lists.md):
// every profile checks against the same lists, like Shields' filter lists, so they are kept once.
//
//   <user data root>/DangerousSites/<id>.txt     the last good copy of each list (atomic replace)
//   <user data root>/DangerousSites/lists.state  update state (Shields' state file format)
//
// Loading and parsing run on a file thread; the parsed lists (core/safe_lists.h Matcher) are swapped in on
// the UI thread, where every check runs. Updates: each list is fetched over https from its fixed address
// (docs/NETWORK_ENDPOINTS.md R21) with app/features/shields/list_download.h: no redirects, no cookies, a
// size cap, If-None-Match / If-Modified-Since; a failed or implausible download keeps the last good copy.
// Automatic checks every 12 h (plus up to 30 min of random jitter per process), the first one no sooner
// than 5 minutes after startup, and only while at least one loaded profile has the protection on.
// UI thread only.

#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "app/features/safebrowsing/core/safe_lists.h"
#include "app/services/shields/list_update.h"

namespace veyra::safebrowsing {

struct ListStatus {
  const ListSpec* spec = nullptr;
  bool present = false;     // A copy is loaded.
  size_t entries = 0;       // Of the loaded copy.
  int64_t updated = 0;      // ms: when the loaded copy was downloaded (0: never).
  std::string error;        // Last update error ("" = fine).
};

class Service {
 public:
  static Service& Get();

  // The first instance starts the service: loads the copies in |data_dir| and starts the update timer.
  // |test_base_url| (test builds): lists come from <test_base_url><id>.txt, plain http allowed, any size
  // of list accepted, no automatic updates.
  void Start(void* instance, const std::string& data_dir, std::string test_base_url);
  // The last instance stops it (pending results are dropped).
  void Stop(void* instance);
  // Whether |instance|'s profile has the protection on: automatic updates only run while one has.
  void SetWanted(void* instance, bool wanted);

  // The list that names |url| (kNone while nothing is loaded).
  Match Check(std::string_view url) const;
  bool loaded() const { return loaded_; }

  // Fetches every list now (no-op while an update runs).
  void UpdateNow();
  bool updating() const { return updating_; }
  int64_t last_check() const { return state_.last_check; }
  int64_t last_attempt() const { return state_.last_attempt; }
  std::vector<ListStatus> Lists() const;
  size_t MemoryBytes() const { return matcher_ ? matcher_->MemoryBytes() : 0; }

  // Runs after every change of the lists or the update state (UI thread).
  int AddObserver(std::function<void()> observer);
  void RemoveObserver(int id);

 private:
  Service() = default;
  void Tick(int generation);
  bool AutoAllowed() const;
  void FetchNext(int generation);
  void OnFetched(int generation, const std::string& id, int status, std::string body, std::string error,
                 std::string etag, std::string last_modified);
  void FinishUpdate();
  void Rebuild();
  void SaveState();
  void Notify();
  std::string ListUrl(const ListSpec& spec) const;

  std::set<void*> instances_;
  std::set<void*> wanted_;
  std::string dir_;
  std::string test_base_url_;
  int generation_ = 0;
  int64_t startup_ = 0;
  int64_t jitter_ = 0;
  bool loaded_ = false;
  bool updating_ = false;
  bool all_ok_ = true;
  size_t next_index_ = 0;
  shields::UpdateState state_;
  std::map<std::string, std::shared_ptr<const ListIndex>, std::less<>> indexes_;
  std::shared_ptr<const Matcher> matcher_;
  std::map<int, std::function<void()>> observers_;
  int next_observer_ = 1;
};

}  // namespace veyra::safebrowsing
