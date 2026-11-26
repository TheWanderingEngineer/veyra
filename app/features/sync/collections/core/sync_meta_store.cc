#include "app/features/sync/collections/core/sync_meta_store.h"

#include <memory>
#include <utility>

namespace veyra::sync {

const std::vector<db::Migration>& SyncMetaStore::Migrations() {
  static const std::vector<db::Migration> migrations = {
      {1,
       "CREATE TABLE kv ("
       "  ns TEXT NOT NULL,"
       "  key TEXT NOT NULL,"
       "  value TEXT NOT NULL,"
       "  PRIMARY KEY (ns, key)) WITHOUT ROWID;"},
  };
  return migrations;
}

void SyncMetaStore::Load(const std::string& ns, std::function<void(std::map<std::string, std::string>)> done) {
  auto post_ui = post_ui_;
  post_db_([ns, post_ui, done = std::move(done)](db::Database* db) {
    auto values = std::make_shared<std::map<std::string, std::string>>();
    if (db) {
      if (auto s = db->Prepare("SELECT key, value FROM kv WHERE ns = ?;")) {
        s->Bind(1, ns);
        while (s->Step()) (*values)[s->ColumnText(0)] = s->ColumnText(1);
      }
    }
    post_ui([values, done] { done(std::move(*values)); });
  });
}

void SyncMetaStore::Put(const std::string& ns, const std::string& key, const std::string& value) {
  post_db_([ns, key, value](db::Database* db) {
    if (!db) return;
    if (auto s = db->Prepare("INSERT OR REPLACE INTO kv(ns, key, value) VALUES (?, ?, ?);")) {
      s->Bind(1, ns).Bind(2, key).Bind(3, value).Run();
    }
  });
}

void SyncMetaStore::Erase(const std::string& ns, const std::string& key) {
  post_db_([ns, key](db::Database* db) {
    if (!db) return;
    if (auto s = db->Prepare("DELETE FROM kv WHERE ns = ? AND key = ?;")) s->Bind(1, ns).Bind(2, key).Run();
  });
}

}  // namespace veyra::sync
