// The watchers of the system clipboard (clip_platform.h): shared by the Windows and macOS implementations, which
// start their OS watch with the first watcher and stop it with the last. UI thread only.

#pragma once

#include <algorithm>
#include <utility>
#include <vector>

#include "app/features/clipshare/clip_platform.h"

namespace veyra::clipshare::platform::internal {

class WatcherList {
 public:
  int Add(Watcher watcher) {
    const int id = ++next_id_;
    list_.emplace_back(id, std::move(watcher));
    return id;
  }
  // False if |id| was not there.
  bool Remove(int id) {
    const auto it = std::find_if(list_.begin(), list_.end(), [id](const auto& e) { return e.first == id; });
    if (it == list_.end()) return false;
    list_.erase(it);
    return true;
  }
  bool empty() const { return list_.empty(); }
  // Every watcher hears |change| once; one removed by an earlier callback is skipped, one added meanwhile waits for
  // the next change.
  void Notify(const Change& change) {
    const std::vector<std::pair<int, Watcher>> now = list_;
    for (const auto& [id, watcher] : now) {
      const bool still = std::any_of(list_.begin(), list_.end(), [id = id](const auto& e) { return e.first == id; });
      if (still && watcher) watcher(change);
    }
  }

 private:
  std::vector<std::pair<int, Watcher>> list_;
  int next_id_ = 0;
};

inline WatcherList& Watchers() {
  static WatcherList* list = new WatcherList();  // lives until exit
  return *list;
}

}  // namespace veyra::clipshare::platform::internal
