#include "app/features/readinglist/core/reading_list_store.h"

#include <algorithm>
#include <utility>

#include "app/features/readinglist/core/reading_list_url.h"

namespace veyra::readinglist {
namespace {

const std::vector<db::Migration> kMigrations = {
    {1,
     "CREATE TABLE items ("
     " id TEXT PRIMARY KEY,"
     " url TEXT NOT NULL DEFAULT '',"
     " alive INTEGER NOT NULL DEFAULT 1,"
     " added_ms INTEGER NOT NULL DEFAULT 0,"
     " title TEXT NOT NULL DEFAULT '', site TEXT NOT NULL DEFAULT '', excerpt TEXT NOT NULL DEFAULT '',"
     " lead_image TEXT NOT NULL DEFAULT '', minutes INTEGER NOT NULL DEFAULT 0,"
     " lang TEXT NOT NULL DEFAULT '', dir TEXT NOT NULL DEFAULT '',"
     " read INTEGER NOT NULL DEFAULT 0, read_ms INTEGER NOT NULL DEFAULT 0,"
     " permille INTEGER NOT NULL DEFAULT 0, progress_ms INTEGER NOT NULL DEFAULT 0,"
     " deleted_ms INTEGER NOT NULL DEFAULT 0,"
     " add_hlc INTEGER NOT NULL DEFAULT 0, add_dev TEXT NOT NULL DEFAULT '',"
     " info_hlc INTEGER NOT NULL DEFAULT 0, info_dev TEXT NOT NULL DEFAULT '',"
     " state_hlc INTEGER NOT NULL DEFAULT 0, state_dev TEXT NOT NULL DEFAULT '',"
     " progress_hlc INTEGER NOT NULL DEFAULT 0, progress_dev TEXT NOT NULL DEFAULT '',"
     " del_hlc INTEGER NOT NULL DEFAULT 0, del_dev TEXT NOT NULL DEFAULT '',"
     " dirty INTEGER NOT NULL DEFAULT 0,"
     " extra TEXT NOT NULL DEFAULT '');"
     "CREATE INDEX items_by_added ON items(alive, added_ms DESC);"
     "CREATE TABLE offline ("
     " id TEXT PRIMARY KEY,"
     " html TEXT NOT NULL,"
     " base_url TEXT NOT NULL DEFAULT '',"
     " bytes INTEGER NOT NULL,"
     " saved_ms INTEGER NOT NULL,"
     " opened_ms INTEGER NOT NULL DEFAULT 0);"},
};

constexpr char kColumns[] =
    "i.id, i.url, i.alive, i.added_ms, i.title, i.site, i.excerpt, i.lead_image, i.minutes, i.lang, i.dir, i.read, "
    "i.read_ms, i.permille, i.progress_ms, i.deleted_ms, i.add_hlc, i.add_dev, i.info_hlc, i.info_dev, i.state_hlc, "
    "i.state_dev, i.progress_hlc, i.progress_dev, i.del_hlc, i.del_dev, i.dirty, i.extra, "
    "(SELECT COUNT(*) FROM offline o WHERE o.id = i.id)";

// HLCs fit a signed 64-bit integer (48-bit milliseconds << 16).
int64_t ToDb(uint64_t v) { return static_cast<int64_t>(v); }
uint64_t FromDb(int64_t v) { return static_cast<uint64_t>(v); }

Entry Read(const db::Statement& s) {
  Entry e;
  int c = 0;
  e.id = s.ColumnText(c++);
  e.url = s.ColumnText(c++);
  e.alive = s.ColumnInt(c++) != 0;
  e.added_ms = s.ColumnInt64(c++);
  e.info.title = s.ColumnText(c++);
  e.info.site = s.ColumnText(c++);
  e.info.excerpt = s.ColumnText(c++);
  e.info.lead_image = s.ColumnText(c++);
  e.info.minutes = s.ColumnInt(c++);
  e.info.lang = s.ColumnText(c++);
  e.info.dir = s.ColumnText(c++);
  e.read = s.ColumnInt(c++) != 0;
  e.read_ms = s.ColumnInt64(c++);
  e.permille = s.ColumnInt(c++);
  e.progress_ms = s.ColumnInt64(c++);
  e.deleted_ms = s.ColumnInt64(c++);
  auto stamp = [&](Stamp* st) {
    st->hlc = FromDb(s.ColumnInt64(c++));
    st->device = s.ColumnText(c++);
  };
  stamp(&e.add);
  stamp(&e.info_stamp);
  stamp(&e.state);
  stamp(&e.progress);
  stamp(&e.del);
  e.dirty = s.ColumnInt(c++);
  e.extra = s.ColumnText(c++);
  e.has_offline = s.ColumnInt(c++) != 0;
  return e;
}

bool HttpsUrl(const std::string& url) { return url.rfind("https://", 0) == 0 && IsSaveableUrl(url); }

}  // namespace

ArticleInfo CleanInfo(const ArticleInfo& in) {
  ArticleInfo out;
  out.title = CleanText(in.title, kMaxTitleBytes);
  out.site = CleanText(in.site, kMaxSiteBytes);
  out.excerpt = CleanText(in.excerpt, kMaxExcerptBytes);
  out.lead_image = HttpsUrl(in.lead_image) ? in.lead_image : std::string();
  out.minutes = std::clamp(in.minutes, 0, 999);
  out.lang = CleanText(in.lang, 35);
  for (char c : out.lang) {
    const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-';
    if (!ok) {
      out.lang.clear();
      break;
    }
  }
  out.dir = in.dir == "rtl" || in.dir == "ltr" ? in.dir : std::string();
  return out;
}

const std::vector<db::Migration>& ReadingListStore::Migrations() { return kMigrations; }

std::vector<Entry> ReadingListStore::Query(const char* where_and_order, const std::string& arg) {
  std::vector<Entry> out;
  auto st = db_.Prepare(std::string("SELECT ") + kColumns + " FROM items i " + where_and_order + ";");
  if (!st) return out;
  if (!arg.empty()) st->Bind(1, arg);
  while (st->Step()) out.push_back(Read(*st));
  return out;
}

std::vector<Entry> ReadingListStore::List() {
  return Query("WHERE i.alive = 1 ORDER BY i.added_ms DESC, i.id");
}

std::vector<Entry> ReadingListStore::All() { return Query("ORDER BY i.id"); }

std::vector<Entry> ReadingListStore::DirtyEntries() { return Query("WHERE i.dirty <> 0 ORDER BY i.id"); }

std::optional<Entry> ReadingListStore::Get(const std::string& id) {
  if (id.empty()) return std::nullopt;
  std::vector<Entry> r = Query("WHERE i.id = ?", id);
  if (r.empty()) return std::nullopt;
  return std::move(r.front());
}

std::optional<Entry> ReadingListStore::FindByUrl(const std::string& url) {
  std::optional<Entry> e = Get(ItemIdForUrl(url));
  if (!e || !e->alive) return std::nullopt;
  return e;
}

bool ReadingListStore::Write(const Entry& e) {
  auto st = db_.Prepare(
      "INSERT OR REPLACE INTO items(id, url, alive, added_ms, title, site, excerpt, lead_image, minutes, lang, dir, "
      "read, read_ms, permille, progress_ms, deleted_ms, add_hlc, add_dev, info_hlc, info_dev, state_hlc, state_dev, "
      "progress_hlc, progress_dev, del_hlc, del_dev, dirty, extra) "
      "VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?);");
  if (!st) return false;
  int c = 1;
  st->Bind(c++, e.id).Bind(c++, e.url).Bind(c++, e.alive ? 1 : 0).Bind(c++, e.added_ms);
  st->Bind(c++, e.info.title).Bind(c++, e.info.site).Bind(c++, e.info.excerpt).Bind(c++, e.info.lead_image);
  st->Bind(c++, e.info.minutes).Bind(c++, e.info.lang).Bind(c++, e.info.dir);
  st->Bind(c++, e.read ? 1 : 0).Bind(c++, e.read_ms).Bind(c++, e.permille).Bind(c++, e.progress_ms);
  st->Bind(c++, e.deleted_ms);
  for (const Stamp* s : {&e.add, &e.info_stamp, &e.state, &e.progress, &e.del}) {
    st->Bind(c++, ToDb(s->hlc)).Bind(c++, s->device);
  }
  st->Bind(c++, e.dirty).Bind(c++, e.extra);
  return st->Run();
}

std::optional<Entry> ReadingListStore::Add(const std::string& url, const ArticleInfo& info, int64_t now_ms,
                                           bool* created) {
  if (created) *created = false;
  const std::string id = ItemIdForUrl(url);
  if (id.empty()) return std::nullopt;
  const ArticleInfo clean = CleanInfo(info);
  std::optional<Entry> existing = Get(id);
  if (existing && existing->alive) {
    // Already saved: keep its place and state; fill in what it lacked.
    Entry e = *existing;
    ArticleInfo merged = e.info;
    if (merged.title.empty()) merged.title = clean.title;
    if (merged.site.empty()) merged.site = clean.site;
    if (merged.excerpt.empty()) merged.excerpt = clean.excerpt;
    if (merged.lead_image.empty()) merged.lead_image = clean.lead_image;
    if (merged.minutes == 0) merged.minutes = clean.minutes;
    if (merged.lang.empty()) merged.lang = clean.lang;
    if (merged.dir.empty()) merged.dir = clean.dir;
    if (!(merged == e.info)) {
      e.info = merged;
      e.dirty |= kDirtyInfo;
      if (!Write(e)) return std::nullopt;
    }
    return e;
  }
  Entry e = existing.value_or(Entry());
  e.id = id;
  e.url = url;
  e.alive = true;
  e.added_ms = now_ms;
  e.info = clean;
  e.read = false;
  e.read_ms = 0;
  e.permille = 0;
  e.progress_ms = 0;
  e.deleted_ms = 0;
  // A revived item: the add comes after the delete; the units it had before the delete are gone anyway.
  e.dirty |= kDirtyAdd | kDirtyInfo;
  if (existing) e.dirty |= kDirtyState | kDirtyProgress;
  if (!Write(e)) return std::nullopt;
  if (created) *created = true;
  return Get(id);
}

bool ReadingListStore::Remove(const std::string& id, int64_t now_ms) {
  std::optional<Entry> e = Get(id);
  if (!e || !e->alive) return false;
  DeleteOffline(id);
  // Never stamped by sync and never deleted before: nobody else knows the item.
  if (e->add.hlc == 0 && e->del.hlc == 0 && e->info_stamp.hlc == 0 && e->state.hlc == 0 && e->progress.hlc == 0) {
    auto st = db_.Prepare("DELETE FROM items WHERE id = ?;");
    return st && st->Bind(1, id).Run();
  }
  Entry t;
  t.id = e->id;
  t.alive = false;
  t.added_ms = e->added_ms;
  t.deleted_ms = now_ms;
  t.add = e->add;
  t.info_stamp = e->info_stamp;
  t.state = e->state;
  t.progress = e->progress;
  t.del = e->del;
  // Pending local units are dropped by the delete (a delete stamp after every known add is enough).
  t.dirty = kDirtyDelete;
  t.extra = e->extra;
  return Write(t);
}

bool ReadingListStore::SetRead(const std::string& id, bool read, int64_t now_ms) {
  std::optional<Entry> e = Get(id);
  if (!e || !e->alive) return false;
  if (e->read == read) return true;
  e->read = read;
  e->read_ms = now_ms;
  e->dirty |= kDirtyState;
  return Write(*e);
}

bool ReadingListStore::SetProgress(const std::string& id, int permille, int64_t now_ms) {
  std::optional<Entry> e = Get(id);
  if (!e || !e->alive) return false;
  permille = std::clamp(permille, 0, 1000);
  if (e->permille == permille) return true;
  e->permille = permille;
  e->progress_ms = now_ms;
  e->dirty |= kDirtyProgress;
  return Write(*e);
}

bool ReadingListStore::SetInfo(const std::string& id, const ArticleInfo& info) {
  std::optional<Entry> e = Get(id);
  if (!e || !e->alive) return false;
  const ArticleInfo clean = CleanInfo(info);
  if (clean == e->info) return true;
  e->info = clean;
  e->dirty |= kDirtyInfo;
  return Write(*e);
}

bool ReadingListStore::PutEntry(const Entry& e) {
  if (!IsItemId(e.id)) return false;
  if (!e.alive) DeleteOffline(e.id);
  return Write(e);
}

int ReadingListStore::PurgeTombstones(int64_t now_ms) {
  auto st = db_.Prepare("DELETE FROM items WHERE alive = 0 AND deleted_ms < ?;");
  if (!st || !st->Bind(1, now_ms - kTombstoneRetentionMs).Run()) return 0;
  return db_.Changes();
}

bool ReadingListStore::SaveOffline(const std::string& id, const std::string& html, const std::string& base_url,
                                   int64_t now_ms, int64_t budget_bytes) {
  std::optional<Entry> e = Get(id);
  if (!e || !e->alive || html.empty()) return false;
  const int64_t bytes = static_cast<int64_t>(html.size());
  if (bytes > budget_bytes) return false;
  if (!db_.BeginTransaction()) return false;
  DeleteOffline(id);
  // Make room: read items' copies first (least recently opened), then the oldest copies.
  int64_t used = OfflineBytes();
  if (used + bytes > budget_bytes) {
    auto victims = db_.Prepare(
        "SELECT o.id, o.bytes FROM offline o LEFT JOIN items i ON i.id = o.id "
        "ORDER BY IFNULL(i.read, 1) DESC, MAX(o.opened_ms, o.saved_ms) ASC, o.id;");
    std::vector<std::pair<std::string, int64_t>> drop;
    if (victims) {
      while (used + bytes > budget_bytes && victims->Step()) {
        drop.emplace_back(victims->ColumnText(0), victims->ColumnInt64(1));
        used -= victims->ColumnInt64(1);
      }
    }
    for (const auto& [victim, size] : drop) DeleteOffline(victim);
  }
  auto st = db_.Prepare(
      "INSERT OR REPLACE INTO offline(id, html, base_url, bytes, saved_ms, opened_ms) VALUES (?, ?, ?, ?, ?, 0);");
  if (!st || !st->Bind(1, id).Bind(2, html).Bind(3, base_url).Bind(4, bytes).Bind(5, now_ms).Run()) {
    db_.Rollback();
    return false;
  }
  return db_.Commit();
}

std::optional<OfflineCopy> ReadingListStore::GetOffline(const std::string& id) {
  auto st = db_.Prepare("SELECT id, html, base_url, bytes, saved_ms, opened_ms FROM offline WHERE id = ?;");
  if (!st) return std::nullopt;
  st->Bind(1, id);
  if (!st->Step()) return std::nullopt;
  OfflineCopy c;
  c.id = st->ColumnText(0);
  c.html = st->ColumnText(1);
  c.base_url = st->ColumnText(2);
  c.bytes = st->ColumnInt64(3);
  c.saved_ms = st->ColumnInt64(4);
  c.opened_ms = st->ColumnInt64(5);
  return c;
}

void ReadingListStore::TouchOffline(const std::string& id, int64_t now_ms) {
  if (auto st = db_.Prepare("UPDATE offline SET opened_ms = ? WHERE id = ?;")) st->Bind(1, now_ms).Bind(2, id).Run();
}

bool ReadingListStore::DeleteOffline(const std::string& id) {
  auto st = db_.Prepare("DELETE FROM offline WHERE id = ?;");
  return st && st->Bind(1, id).Run();
}

int64_t ReadingListStore::OfflineBytes() {
  auto st = db_.Prepare("SELECT IFNULL(SUM(bytes), 0) FROM offline;");
  return st && st->Step() ? st->ColumnInt64(0) : 0;
}

}  // namespace veyra::readinglist
