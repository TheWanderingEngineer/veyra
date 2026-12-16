#include "app/features/import/core/import_apply.h"

#include <memory>
#include <set>
#include <unordered_set>

#include "app/features/history/core/history_store.h"
#include "app/features/history/core/history_url.h"

namespace veyra::importer {
namespace {

// A folder that exists already or is created when the first new item goes into it, so an import that finds
// nothing new creates no empty folders. Folders are matched by name in the same parent, which makes a repeated
// import fill the same folders instead of making copies.
struct LazyFolder {
  LazyFolder* parent = nullptr;
  std::string title;
  int64_t id = 0;          // 0 until it exists (resolved or created).
  bool created = false;    // Made by this import.
};

class BookmarkWriter {
 public:
  BookmarkWriter(bookmarks::BookmarkStore& store, BookmarkImportResult* result) : store_(store), r_(result) {}

  LazyFolder* Root(int64_t id) {
    auto f = std::make_unique<LazyFolder>();
    f->id = id;
    folders_.push_back(std::move(f));
    return folders_.back().get();
  }
  LazyFolder* Child(LazyFolder* parent, const std::string& title) {
    auto f = std::make_unique<LazyFolder>();
    f->parent = parent;
    f->title = title;
    folders_.push_back(std::move(f));
    return folders_.back().get();
  }

  // Makes |f| exist: an existing folder of the same name in its (existing) parent, else a new one at the end.
  bool Ensure(LazyFolder* f) {
    if (f->id) return true;
    if (!f->parent || !Ensure(f->parent)) return false;
    if (!f->parent->created) {
      for (const bookmarks::Node& n : store_.Children(f->parent->id)) {
        if (n.is_folder() && n.title == f->title) {
          f->id = n.id;
          return true;
        }
      }
    }
    int64_t id = 0;
    if (store_.AddFolder(f->parent->id, -1, f->title, &id) != bookmarks::Status::kOk || !id) {
      ++r_->failed;
      return false;
    }
    f->id = id;
    f->created = true;
    ++r_->folders;
    if (!f->parent->created) r_->undo_ids.push_back(id);
    return true;
  }

  void Add(LazyFolder* into, const std::vector<bookmarks::ImportedNode>& nodes) {
    for (const bookmarks::ImportedNode& node : nodes) {
      if (node.folder) {
        Add(Child(into, node.title), node.children);
        continue;
      }
      if (!seen_.insert(node.url).second || !store_.FindByUrl(node.url).empty()) {
        ++r_->duplicates;
        continue;
      }
      if (!Ensure(into)) continue;
      int64_t id = 0;
      if (store_.AddBookmark(into->id, -1, node.title, node.url, &id) != bookmarks::Status::kOk) {
        ++r_->failed;
        continue;
      }
      ++r_->added;
      if (!into->created) r_->undo_ids.push_back(id);
    }
  }

 private:
  bookmarks::BookmarkStore& store_;
  BookmarkImportResult* r_;
  std::vector<std::unique_ptr<LazyFolder>> folders_;
  std::unordered_set<std::string> seen_;  // Addresses of this import (each once).
};

}  // namespace

BookmarkImportResult ApplyBookmarks(bookmarks::BookmarkStore& store, const ParsedBookmarks& parsed, BookmarkMode mode,
                                    const std::string& folder_title) {
  BookmarkImportResult r;
  if (!parsed.ok) return r;
  BookmarkWriter w(store, &r);
  if (mode == BookmarkMode::kFolder) {
    LazyFolder* top = w.Child(w.Root(bookmarks::kOtherBookmarksId), folder_title);
    w.Add(top, parsed.bar);
    w.Add(w.Child(top, "Other bookmarks"), parsed.other);
    w.Add(w.Child(top, "Mobile bookmarks"), parsed.mobile);
  } else {
    w.Add(w.Root(bookmarks::kBookmarksBarId), parsed.bar);
    LazyFolder* other = w.Root(bookmarks::kOtherBookmarksId);
    w.Add(other, parsed.other);
    w.Add(other, parsed.mobile);
  }
  r.ok = true;
  return r;
}

HistoryImportResult ApplyHistory(db::Database& db, const std::vector<ChromiumVisit>& visits, int64_t now_ms) {
  HistoryImportResult r;
  history::HistoryStore store(db, [now_ms] { return now_ms; });
  const int64_t cutoff = now_ms - static_cast<int64_t>(store.RetentionDays()) * history::kMsPerDay;
  db::Transaction tx(db);
  if (!tx.active()) return r;
  auto exists = db.Prepare(
      "SELECT 1 FROM visits v JOIN urls u ON u.id = v.url_id WHERE u.url = ?1 AND v.time = ?2 LIMIT 1;");
  auto upsert = db.Prepare(
      "INSERT INTO urls(url, url_key, host, title, visit_count, typed_count, last_visit)"
      " VALUES (?1, ?2, ?3, ?4, 1, ?5, ?6)"
      " ON CONFLICT(url) DO UPDATE SET visit_count = visit_count + 1,"
      "   typed_count = typed_count + excluded.typed_count,"
      "   last_visit = max(last_visit, excluded.last_visit),"
      "   title = CASE WHEN title = '' THEN excluded.title ELSE title END"
      " RETURNING id;");
  auto visit = db.Prepare("INSERT INTO visits(url_id, time, transition) VALUES (?1, ?2, ?3);");
  if (!exists || !upsert || !visit) return r;
  std::set<int64_t> pages;
  for (const ChromiumVisit& v : visits) {
    if (!history::ShouldRecordUrl(v.url) || v.time_ms <= 0 || v.time_ms < cutoff) {
      ++r.skipped;
      continue;
    }
    const std::string host = history::HostOf(v.url);
    if (!host.empty() && store.IsExcluded(host)) {
      ++r.skipped;
      continue;
    }
    exists->Reset();
    exists->Bind(1, v.url).Bind(2, v.time_ms);
    if (exists->Step()) {
      ++r.duplicates;
      continue;
    }
    std::string title = v.title.size() > history::kMaxTitleBytes ? std::string() : v.title;
    if (title == v.url) title.clear();
    const int typed = v.typed ? 1 : 0;
    upsert->Reset();
    upsert->Bind(1, v.url).Bind(2, history::UrlKey(v.url)).Bind(3, host).Bind(4, title).Bind(5, typed).Bind(6, v.time_ms);
    if (!upsert->Step()) return r;
    const int64_t url_id = upsert->ColumnInt64(0);
    while (upsert->Step()) {
    }
    visit->Reset();
    const auto transition = v.typed ? history::Transition::kTyped : history::Transition::kLink;
    if (!visit->Bind(1, url_id).Bind(2, v.time_ms).Bind(3, static_cast<int>(transition)).Run()) return r;
    ++r.added;
    pages.insert(url_id);
  }
  exists.reset();
  upsert.reset();
  visit.reset();
  if (!store.RefreshFrecency()) return r;
  if (!tx.Commit()) return r;
  r.pages = static_cast<int>(pages.size());
  r.ok = true;
  return r;
}

}  // namespace veyra::importer
