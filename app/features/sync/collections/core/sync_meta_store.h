// Small persistent key/value table for collection adapters whose own store has no room for sync
// state (settings, tabs from other devices). One SQLite file per profile
// (<profile>/Veyra/sync_collections.db in the app, ":memory:" in tests), used through a DB runner.
// Reads are loaded once per namespace; writes are fire-and-forget, in order.
//
// Threading: UI thread; |post_db| tasks run on the database's thread.

#pragma once

#include <functional>
#include <map>
#include <string>
#include <vector>

#include "app/services/db/database.h"

namespace veyra::sync {

class SyncMetaStore {
 public:
  using PostDb = std::function<void(std::function<void(db::Database*)>)>;
  using PostUi = std::function<void(std::function<void()>)>;

  SyncMetaStore(PostDb post_db, PostUi post_ui) : post_db_(std::move(post_db)), post_ui_(std::move(post_ui)) {}

  static const std::vector<db::Migration>& Migrations();

  // Every key of |ns| (empty map if the database is unavailable).
  void Load(const std::string& ns, std::function<void(std::map<std::string, std::string>)> done);
  void Put(const std::string& ns, const std::string& key, const std::string& value);
  void Erase(const std::string& ns, const std::string& key);

 private:
  PostDb post_db_;
  PostUi post_ui_;
};

}  // namespace veyra::sync
