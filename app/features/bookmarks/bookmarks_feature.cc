// Bridge (docs/bridge/bookmarks.md): bookmarks.tree, .children, .lookup,
// .search, .deleted, .add, .update, .move, .remove, .restore, .purge, .sort,
// .open; events bookmarks.changed, bookmarks.editRequested.

#include "app/features/bookmarks/bookmarks_feature.h"

#include <climits>
#include <utility>

#include "app/features/bookmarks/core/bookmark_sync_access.h"
#include "app/features/bookmarks/core/bookmark_url.h"
#include "app/services/prefs/prefs.h"
#include "include/base/cef_logging.h"
#include "include/cef_parser.h"
#include "include/wrapper/cef_helpers.h"

namespace veyra {
namespace {

using bookmarks::BookmarkStore;
using bookmarks::Node;
using bookmarks::Status;
using bookmarks::TreeNode;

constexpr char kManagerUrl[] = "veyra://bookmarks/";
constexpr size_t kMaxQueryBytes = 512;
constexpr int kMaxIndex = 1'000'000;
constexpr size_t kMaxOpen = 100;  // bookmarks.open: tabs per call.

// ------------------------------------------------------------ Arguments

// Positive 32-bit integer id. JSON numbers that fit an int arrive as INT.
bool ReadId(const CefRefPtr<CefDictionaryValue>& args, const char* key, int64_t* out) {
  if (args->GetType(key) != VTYPE_INT) return false;
  const int v = args->GetInt(key);
  if (v <= 0) return false;
  *out = v;
  return true;
}

// Absent -> |fallback|; present -> must be a valid id.
bool ReadOptionalId(const CefRefPtr<CefDictionaryValue>& args, const char* key,
                    int64_t fallback, int64_t* out) {
  if (!args->HasKey(key) || args->GetType(key) == VTYPE_NULL) {
    *out = fallback;
    return true;
  }
  return ReadId(args, key, out);
}

bool ReadIds(const CefRefPtr<CefDictionaryValue>& args, const char* key,
             size_t max, std::vector<int64_t>* out) {
  if (args->GetType(key) != VTYPE_LIST) return false;
  CefRefPtr<CefListValue> list = args->GetList(key);
  const size_t n = list->GetSize();
  if (n == 0 || n > max) return false;
  out->clear();
  for (size_t i = 0; i < n; ++i) {
    if (list->GetType(i) != VTYPE_INT || list->GetInt(i) <= 0) return false;
    out->push_back(list->GetInt(i));
  }
  return true;
}

// Absent -> nullopt in |out| and true; present -> string of at most |max|
// bytes.
bool ReadOptionalString(const CefRefPtr<CefDictionaryValue>& args, const char* key,
                        size_t max, std::optional<std::string>* out) {
  out->reset();
  if (!args->HasKey(key) || args->GetType(key) == VTYPE_NULL) return true;
  if (args->GetType(key) != VTYPE_STRING) return false;
  std::string v = args->GetString(key).ToString();
  if (v.size() > max) return false;
  *out = std::move(v);
  return true;
}

bool ReadOptionalInt(const CefRefPtr<CefDictionaryValue>& args, const char* key,
                     int min, int max, int fallback, int* out) {
  if (!args->HasKey(key) || args->GetType(key) == VTYPE_NULL) {
    *out = fallback;
    return true;
  }
  if (args->GetType(key) != VTYPE_INT) return false;
  const int v = args->GetInt(key);
  if (v < min || v > max) return false;
  *out = v;
  return true;
}

bool ReadOptionalBool(const CefRefPtr<CefDictionaryValue>& args, const char* key,
                      bool fallback, bool* out) {
  if (!args->HasKey(key) || args->GetType(key) == VTYPE_NULL) {
    *out = fallback;
    return true;
  }
  if (args->GetType(key) != VTYPE_BOOL) return false;
  *out = args->GetBool(key);
  return true;
}

// Canonical form of |text| (typed or from a page), or "" if it may not be
// bookmarked. |fixup| adds https:// to scheme-less input.
std::string CanonicalUrl(std::string_view text, bool fixup) {
  const std::string candidate = fixup ? bookmarks::FixupTypedUrl(text) : std::string(text);
  if (candidate.empty() || candidate.size() > bookmarks::kMaxUrlBytes) return {};
  CefURLParts parts;
  if (!CefParseURL(candidate, parts)) return {};
  const std::string spec = CefString(&parts.spec).ToString();
  return bookmarks::IsBookmarkableUrl(spec) ? spec : std::string();
}

// --------------------------------------------------------------- Replies

void ReplyStatus(BridgeCallback callback, Status status) {
  switch (status) {
    case Status::kOk: ReplyOk(callback); return;
    case Status::kNotFound: ReplyError(callback, 404, "not found"); return;
    case Status::kInvalidArgument: ReplyError(callback, 400, "invalid argument"); return;
    case Status::kNotAllowed: ReplyError(callback, 409, "not allowed"); return;
    case Status::kStorageError: ReplyError(callback, 500, "storage error"); return;
  }
}

const char* TypeName(const Node& n) { return n.is_folder() ? "folder" : "url"; }

CefRefPtr<CefDictionaryValue> NodeToDict(const Node& n) {
  CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
  d->SetInt("id", static_cast<int>(n.id));
  d->SetString("guid", n.guid);
  d->SetInt("parentId", static_cast<int>(n.parent_id));
  d->SetInt("index", n.index);
  d->SetString("type", TypeName(n));
  d->SetString("title", n.title);
  if (!n.is_folder()) d->SetString("url", n.url);
  d->SetDouble("created", static_cast<double>(n.created));
  d->SetDouble("modified", static_cast<double>(n.modified));
  if (n.deleted) d->SetDouble("deleted", static_cast<double>(n.deleted));
  if (n.is_root()) d->SetString("root", n.root);
  if (n.is_folder()) d->SetInt("childCount", n.child_count);
  return d;
}

CefRefPtr<CefListValue> NodesToList(const std::vector<Node>& nodes) {
  CefRefPtr<CefListValue> list = CefListValue::Create();
  list->SetSize(nodes.size());
  for (size_t i = 0; i < nodes.size(); ++i) list->SetDictionary(i, NodeToDict(nodes[i]));
  return list;
}

CefRefPtr<CefDictionaryValue> TreeToDict(const TreeNode& t) {
  CefRefPtr<CefDictionaryValue> d = NodeToDict(t.node);
  if (t.node.is_folder()) {
    CefRefPtr<CefListValue> children = CefListValue::Create();
    children->SetSize(t.children.size());
    for (size_t i = 0; i < t.children.size(); ++i) {
      children->SetDictionary(i, TreeToDict(t.children[i]));
    }
    d->SetList("children", children);
  }
  return d;
}

CefRefPtr<CefListValue> IdsToList(const std::vector<int64_t>& ids) {
  CefRefPtr<CefListValue> list = CefListValue::Create();
  list->SetSize(ids.size());
  for (size_t i = 0; i < ids.size(); ++i) list->SetInt(i, static_cast<int>(ids[i]));
  return list;
}

// The bar's contents for the windows (TB-004): live nodes below |nodes|,
// cut off at the bookmarks_bar limits (depth, children per folder, total).
void ToBarItems(const std::vector<TreeNode>& nodes, int depth, size_t* budget,
                std::vector<bookmarks_bar::Item>* out) {
  for (const TreeNode& t : nodes) {
    if (*budget == 0 || out->size() >= bookmarks_bar::kMaxChildren) return;
    --*budget;
    bookmarks_bar::Item item;
    item.id = t.node.id;
    item.parent_id = t.node.parent_id;
    item.title = t.node.title;
    item.folder = t.node.is_folder();
    if (!item.folder) item.url = t.node.url;
    if (item.folder && depth + 1 < bookmarks_bar::kMaxDepth) {
      ToBarItems(t.children, depth + 1, budget, &item.children);
    }
    out->push_back(std::move(item));
  }
}

// Is |id| the bookmarks bar or inside it? (new tab page access)
bool InBookmarksBar(BookmarkStore& store, int64_t id) {
  if (id == bookmarks::kBookmarksBarId) return true;
  for (const Node& a : store.Ancestors(id)) {
    if (a.id == bookmarks::kBookmarksBarId) return true;
  }
  return false;
}

}  // namespace

// Sync's view of this profile's bookmarks (bookmark_sync_access.h).
class BookmarksFeature::SyncAccess : public bookmarks::BookmarkSyncAccess {
 public:
  explicit SyncAccess(BookmarksFeature* feature) : feature_(feature) {}
  void PostDb(std::function<void(db::Database*)> task) override {
    db::DbWorker* worker = feature_->worker_.get();
    if (!worker) {
      task(nullptr);
      return;
    }
    worker->Post([worker, task = std::move(task)](db::Database& db) {
      task(worker->healthy() ? &db : nullptr);
    });
  }
  void ChangedFromSync() override { feature_->RefreshAfterChange(); }
  void ChangedLocally() override { feature_->NotifyChanged(); }
  void SetLocalChangeObserver(std::function<void()> observer) override {
    feature_->sync_observer_ = std::move(observer);
  }

 private:
  BookmarksFeature* feature_;
};

BookmarksFeature::BookmarksFeature() : alive_(std::make_shared<bool>(true)) {}

BookmarksFeature::~BookmarksFeature() { Shutdown(); }

void BookmarksFeature::Start(FeatureHost& host) {
  host_ = &host;
  // TB-004: the bookmarks bar is off until the user turns it on (per
  // profile; the windows show it, the settings page edits it).
  if (!host.Prefs().IsRegistered(bookmarks_bar::kShowBarPref)) {
    host.Prefs().Register(bookmarks_bar::kShowBarPref, false);
  }
  const std::string dir = host.DataDir();
  if (dir.empty()) {
    LOG(ERROR) << "bookmarks: no data folder; bookmarks are unavailable";
    return;
  }
  worker_ = std::make_unique<db::DbWorker>(
      dir + "/bookmarks.db", BookmarkStore::Migrations(),
      [](const std::string& error) { LOG(ERROR) << "bookmarks: " << error; });
  sync_access_ = std::make_unique<SyncAccess>(this);
  sync_key_ = dir;
  bookmarks::BookmarkSyncAccessRegistry()[sync_key_] = sync_access_.get();
  // Drop Recently deleted entries older than 30 days (BMK-005).
  PostStore([](BookmarkStore& store) {
    const int purged = store.PurgeExpired();
    if (purged > 0) VLOG(1) << "bookmarks: purged " << purged << " expired entries";
  });
  RefreshKeywords();
  RefreshBar();
}

void BookmarksFeature::Shutdown() {
  if (sync_access_) {
    auto& registry = bookmarks::BookmarkSyncAccessRegistry();
    auto it = registry.find(sync_key_);
    if (it != registry.end() && it->second == sync_access_.get()) registry.erase(it);
    sync_observer_ = nullptr;
  }
  if (worker_) {
    worker_->Shutdown();  // Runs every queued write first.
    worker_.reset();
  }
  if (alive_) *alive_ = false;
}

bool BookmarksFeature::PostStore(StoreTask task, BridgeCallback on_unavailable) {
  if (!worker_) return false;
  db::DbWorker* worker = worker_.get();
  worker_->Post([worker, task = std::move(task), on_unavailable](db::Database& db) {
    if (!worker->healthy()) {  // Logged once by the worker.
      if (on_unavailable) {
        PostToUi([on_unavailable] {
          ReplyError(on_unavailable, 503, "bookmarks are unavailable");
        });
      }
      return;
    }
    BookmarkStore store(db);
    task(store);
  });
  return true;
}

void BookmarksFeature::PostUi(std::function<void(BookmarksFeature&)> task) {
  std::shared_ptr<bool> alive = alive_;
  BookmarksFeature* self = this;
  PostToUi([alive, self, task = std::move(task)] {
    if (*alive) task(*self);
  });
}

void BookmarksFeature::NotifyChanged() {
  RefreshAfterChange();
  if (sync_observer_) sync_observer_();
}

void BookmarksFeature::RefreshAfterChange() {
  if (host_) host_->Broadcast("bookmarks.changed", CefDictionaryValue::Create());
  // URL edits, deletes and restores change what the keywords open.
  RefreshKeywords();
  RefreshBar();
}

int64_t BookmarksFeature::DefaultParentId() const {
  // BMK-001 / TB-004: while the bookmarks bar is shown, new bookmarks land on
  // it (where the user can see them); otherwise in "Other bookmarks".
  return host_ && host_->Prefs().GetBool(bookmarks_bar::kShowBarPref) ? bookmarks::kBookmarksBarId
                                                                      : bookmarks::kOtherBookmarksId;
}

void BookmarksFeature::RefreshBar() {
  PostStore([this](BookmarkStore& store) {
    const std::vector<TreeNode> tree = store.Tree(bookmarks::kBookmarksBarId);
    auto items = std::make_shared<std::vector<bookmarks_bar::Item>>();
    size_t budget = bookmarks_bar::kMaxNodes;
    if (!tree.empty()) ToBarItems(tree.front().children, 0, &budget, items.get());
    PostUi([items](BookmarksFeature& self) {
      if (self.host_) self.host_->SetBookmarksBar(std::move(*items));
    });
  });
}

void BookmarksFeature::RefreshKeywords() {
  PostStore([this](BookmarkStore& store) {
    auto entries = std::make_shared<std::vector<bookmarks::KeywordEntry>>(store.Keywords());
    PostUi([entries](BookmarksFeature& self) {
      if (!self.host_) return;
      std::vector<SearchKeyword> keywords;
      for (const bookmarks::KeywordEntry& e : *entries) {
        keywords.push_back({e.keyword, e.title.empty() ? e.keyword : e.title, e.url,
                            "bookmark:" + std::to_string(e.id)});
      }
      self.host_->SetSearchKeywords("bookmarks", std::move(keywords));
    });
  });
}

// ------------------------------------------------------------ Shortcuts

// KEY-001: Ctrl/Cmd+D bookmarks the page; the manager is Ctrl+Shift+O, or
// Cmd+Option+B on macOS (like Chrome).
std::vector<commands::CommandSpec> BookmarksFeature::Commands() const {
  return {
      {.id = "bookmarks.add",
       .title = "Bookmark this page",
       .category = "Bookmarks",
       .keywords = "star save favorite",
       .keys = {"Mod+D"}},
      {.id = "bookmarks.manager",
       .title = "Bookmark manager",
       .category = "Bookmarks",
       .keywords = "bookmarks organize folders",
       .win_keys = {"Ctrl+Shift+O"},
       .mac_keys = {"Cmd+Alt+B"}},
  };
}

bool BookmarksFeature::RunCommand(std::string_view id, const TabInfo& active) {
  if (id == "bookmarks.add") {
    if (active.tab_id != 0) ToggleBookmark(active);
    return true;
  }
  if (id == "bookmarks.manager") {
    if (host_) host_->OpenUrl(kManagerUrl, OpenDisposition::kForegroundTab, active.tab_id);
    return true;
  }
  return false;
}

// Ctrl+D: bookmarks the page (on the bookmarks bar while it is shown, else
// in "Other bookmarks", DefaultParentId) unless it already is bookmarked; either way asks the UI to show the editor for it (BMK-001).
void BookmarksFeature::ToggleBookmark(const TabInfo& tab) {
  const std::string url = CanonicalUrl(tab.url, /*fixup=*/false);
  if (url.empty()) return;  // about:blank, chrome://, data:, ...
  const std::string title = tab.title.empty() ? url : tab.title;
  const int64_t parent = DefaultParentId();
  const bool posted = PostStore([this, url, title, parent, is_private = tab.is_private](BookmarkStore& store) {
    std::vector<Node> existing = store.FindByUrl(url);
    int64_t id = existing.empty() ? 0 : existing.front().id;
    bool created = false;
    if (id == 0) {
      created = store.AddBookmark(parent, -1, title, url, &id) == Status::kOk;
      if (!created) return;
    }
    PostUi([id, created, is_private](BookmarksFeature& self) {
      if (created) self.NotifyChanged();
      if (created && self.host_) self.host_->Cue("bookmark", is_private);  // SFX-001
      CefRefPtr<CefDictionaryValue> data = CefDictionaryValue::Create();
      data->SetInt("id", static_cast<int>(id));
      data->SetBool("created", created);
      if (self.host_) self.host_->Broadcast("bookmarks.editRequested", data);
    });
  });
  if (!posted) LOG(WARNING) << "bookmarks: storage unavailable";
}

// --------------------------------------------------------------- Bridge

bool BookmarksFeature::AllowCommandFromPage(std::string_view page_host,
                                            std::string_view cmd) const {
  if (page_host == "bookmarks") return cmd.substr(0, 10) == "bookmarks.";
  // New tab page: read-only, bookmarks bar only (checked in HandleCommand).
  if (page_host == "newtab") return cmd == "bookmarks.tree" || cmd == "bookmarks.children";
  // Command palette (KEY-003/KEY-004 "*"): search only.
  if (page_host == "palette") return cmd == "bookmarks.search";
  return false;
}

void BookmarksFeature::HandleCommand(const BridgeRequest& request,
                                     BridgeCallback callback) {
  CEF_REQUIRE_UI_THREAD();
  const std::string& cmd = request.cmd;
  const CefRefPtr<CefDictionaryValue>& args = request.args;
  const bool newtab = request.page_host == "newtab";
  auto bad = [&](const char* what) { ReplyError(callback, 400, what); };
  auto unavailable = [&] { ReplyError(callback, 500, "storage unavailable"); };
  auto post = [&](StoreTask task) { return PostStore(std::move(task), callback); };
  // Replies |status| on the UI thread, then broadcasts bookmarks.changed if
  // something was written.
  auto reply_write = [this, callback](Status status) {
    PostUi([callback, status](BookmarksFeature& self) {
      ReplyStatus(callback, status);
      if (status == Status::kOk) self.NotifyChanged();
    });
  };

  if (cmd == "bookmarks.tree") {
    int64_t root = 0;
    bool folders_only = false;
    int depth = 0;
    if (!ReadOptionalId(args, "root", newtab ? bookmarks::kBookmarksBarId : 0, &root) ||
        !ReadOptionalBool(args, "foldersOnly", false, &folders_only) ||
        !ReadOptionalInt(args, "depth", 0, bookmarks::kMaxDepth, 0, &depth)) {
      return bad("expected {root?: id, foldersOnly?: bool, depth?: 0..64}");
    }
    if (!post([this, callback, root, folders_only, depth, newtab](BookmarkStore& store) {
          if (newtab && !InBookmarksBar(store, root)) {
            PostUi([callback](BookmarksFeature&) { ReplyError(callback, 403, "forbidden"); });
            return;
          }
          auto tree = std::make_shared<std::vector<TreeNode>>(
              store.Tree(root, folders_only, depth));
          const bool missing = root != 0 && tree->empty();
          PostUi([callback, tree, missing](BookmarksFeature&) {
            if (missing) return ReplyError(callback, 404, "not found");
            CefRefPtr<CefListValue> roots = CefListValue::Create();
            roots->SetSize(tree->size());
            for (size_t i = 0; i < tree->size(); ++i) roots->SetDictionary(i, TreeToDict((*tree)[i]));
            CefRefPtr<CefDictionaryValue> out = CefDictionaryValue::Create();
            out->SetList("roots", roots);
            ReplyDictionary(callback, out);
          });
        })) {
      unavailable();
    }
    return;
  }

  if (cmd == "bookmarks.children") {
    int64_t id = 0;
    if (!ReadId(args, "id", &id)) return bad("expected {id}");
    if (!post([this, callback, id, newtab](BookmarkStore& store) {
          if (newtab && !InBookmarksBar(store, id)) {
            PostUi([callback](BookmarksFeature&) { ReplyError(callback, 403, "forbidden"); });
            return;
          }
          std::optional<Node> folder = store.Get(id);
          if (!folder || !folder->is_folder() || folder->deleted) {
            PostUi([callback](BookmarksFeature&) { ReplyError(callback, 404, "not found"); });
            return;
          }
          auto items = std::make_shared<std::vector<Node>>(store.Children(id));
          auto path = std::make_shared<std::vector<Node>>(store.Ancestors(id));
          PostUi([callback, folder = *folder, items, path](BookmarksFeature&) {
            CefRefPtr<CefDictionaryValue> out = CefDictionaryValue::Create();
            out->SetDictionary("folder", NodeToDict(folder));
            out->SetList("items", NodesToList(*items));
            out->SetList("path", NodesToList(*path));
            ReplyDictionary(callback, out);
          });
        })) {
      unavailable();
    }
    return;
  }

  if (cmd == "bookmarks.lookup") {
    std::optional<std::string> raw;
    if (!ReadOptionalString(args, "url", bookmarks::kMaxUrlBytes, &raw) || !raw) {
      return bad("expected {url: string}");
    }
    const std::string url = CanonicalUrl(*raw, /*fixup=*/false);
    if (url.empty()) {
      // Not bookmarkable (about:blank, chrome://...): never bookmarked.
      CefRefPtr<CefDictionaryValue> out = CefDictionaryValue::Create();
      out->SetBool("bookmarked", false);
      out->SetBool("bookmarkable", false);
      out->SetList("items", CefListValue::Create());
      return ReplyDictionary(callback, out);
    }
    if (!post([this, callback, url](BookmarkStore& store) {
          auto items = std::make_shared<std::vector<Node>>(store.FindByUrl(url));
          PostUi([callback, items, url](BookmarksFeature&) {
            CefRefPtr<CefDictionaryValue> out = CefDictionaryValue::Create();
            out->SetBool("bookmarked", !items->empty());
            out->SetBool("bookmarkable", true);
            out->SetString("url", url);
            out->SetList("items", NodesToList(*items));
            ReplyDictionary(callback, out);
          });
        })) {
      unavailable();
    }
    return;
  }

  if (cmd == "bookmarks.search") {
    std::optional<std::string> query;
    int limit = 100;
    if (!ReadOptionalString(args, "query", kMaxQueryBytes, &query) || !query ||
        !ReadOptionalInt(args, "limit", 1, 500, 100, &limit)) {
      return bad("expected {query: string <= 512, limit?: 1..500}");
    }
    if (!post([this, callback, q = *query, limit](BookmarkStore& store) {
          auto items = std::make_shared<std::vector<Node>>(store.Search(q, limit));
          PostUi([callback, items](BookmarksFeature&) {
            CefRefPtr<CefDictionaryValue> out = CefDictionaryValue::Create();
            out->SetList("items", NodesToList(*items));
            ReplyDictionary(callback, out);
          });
        })) {
      unavailable();
    }
    return;
  }

  if (cmd == "bookmarks.deleted") {
    if (!post([this, callback](BookmarkStore& store) {
          const bool purged = store.PurgeExpired() > 0;
          auto items = std::make_shared<std::vector<Node>>(store.RecentlyDeleted());
          PostUi([callback, items, purged](BookmarksFeature& self) {
            CefRefPtr<CefDictionaryValue> out = CefDictionaryValue::Create();
            out->SetList("items", NodesToList(*items));
            out->SetDouble("retentionDays", 30);
            ReplyDictionary(callback, out);
            if (purged) self.NotifyChanged();
          });
        })) {
      unavailable();
    }
    return;
  }

  if (cmd == "bookmarks.add") {
    int64_t parent = 0;
    int index = -1;
    std::optional<std::string> type, title, raw_url;
    if (!ReadOptionalId(args, "parentId", DefaultParentId(), &parent) ||
        !ReadOptionalInt(args, "index", -1, kMaxIndex, -1, &index) ||
        !ReadOptionalString(args, "type", 8, &type) ||
        !ReadOptionalString(args, "title", bookmarks::kMaxTitleBytes, &title) ||
        !ReadOptionalString(args, "url", bookmarks::kMaxUrlBytes, &raw_url)) {
      return bad("expected {type?: 'url'|'folder', parentId?: id, index?: int, title?: string, url?: string}");
    }
    const bool folder = type && *type == "folder";
    if (type && !folder && *type != "url") return bad("type must be 'url' or 'folder'");
    std::string url;
    if (!folder) {
      url = raw_url ? CanonicalUrl(*raw_url, /*fixup=*/true) : std::string();
      if (url.empty()) return bad("url missing or not allowed");
    } else if (raw_url) {
      return bad("folders have no url");
    }
    std::string name = title.value_or(std::string());
    if (folder && bookmarks::CleanTitle(name).empty()) name = "New folder";
    if (!folder && bookmarks::CleanTitle(name).empty()) name = url;
    if (!post([this, callback, parent, index, folder, name, url,
               is_private = request.is_private](BookmarkStore& store) {
          int64_t id = 0;
          const Status status = folder ? store.AddFolder(parent, index, name, &id)
                                       : store.AddBookmark(parent, index, name, url, &id);
          PostUi([callback, status, id, folder, is_private](BookmarksFeature& self) {
            if (status != Status::kOk) return ReplyStatus(callback, status);
            CefRefPtr<CefDictionaryValue> out = CefDictionaryValue::Create();
            out->SetInt("id", static_cast<int>(id));
            ReplyDictionary(callback, out);
            self.NotifyChanged();
            if (!folder && self.host_) self.host_->Cue("bookmark", is_private);  // SFX-001
          });
        })) {
      unavailable();
    }
    return;
  }

  if (cmd == "bookmarks.update") {
    int64_t id = 0;
    std::optional<std::string> title, raw_url;
    if (!ReadId(args, "id", &id) ||
        !ReadOptionalString(args, "title", bookmarks::kMaxTitleBytes, &title) ||
        !ReadOptionalString(args, "url", bookmarks::kMaxUrlBytes, &raw_url) ||
        (!title && !raw_url)) {
      return bad("expected {id, title?: string, url?: string}");
    }
    std::optional<std::string> url;
    if (raw_url) {
      url = CanonicalUrl(*raw_url, /*fixup=*/true);
      if (url->empty()) return bad("url not allowed");
    }
    if (!post([id, title, url, reply_write](BookmarkStore& store) {
          reply_write(store.Update(id, title, url));
        })) {
      unavailable();
    }
    return;
  }

  // OMN-006: {id, keyword: "" | keyword}. 409 if another bookmark has it.
  if (cmd == "bookmarks.setKeyword") {
    int64_t id = 0;
    std::optional<std::string> raw;
    if (!ReadId(args, "id", &id) || !ReadOptionalString(args, "keyword", 64, &raw) || !raw) {
      return bad("expected {id, keyword: string}");
    }
    std::string keyword;
    if (!raw->empty()) {
      keyword = NormalizeKeyword(*raw);
      if (keyword.empty()) {
        return bad("keyword: 1-32 letters, digits, '.', '-' or '_'; not a local host name");
      }
    }
    if (!post([id, keyword, reply_write](BookmarkStore& store) {
          reply_write(store.SetKeyword(id, keyword));
        })) {
      unavailable();
    }
    return;
  }

  // OMN-006: every live bookmark keyword, {items: [{id, keyword}]}.
  if (cmd == "bookmarks.keywords") {
    if (!post([this, callback](BookmarkStore& store) {
          auto entries =
              std::make_shared<std::vector<bookmarks::KeywordEntry>>(store.Keywords());
          PostUi([callback, entries](BookmarksFeature&) {
            CefRefPtr<CefListValue> list = CefListValue::Create();
            for (const bookmarks::KeywordEntry& e : *entries) {
              CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
              d->SetInt("id", static_cast<int>(e.id));
              d->SetString("keyword", e.keyword);
              list->SetDictionary(list->GetSize(), d);
            }
            CefRefPtr<CefDictionaryValue> out = CefDictionaryValue::Create();
            out->SetList("items", list);
            ReplyDictionary(callback, out);
          });
        })) {
      unavailable();
    }
    return;
  }

  if (cmd == "bookmarks.move") {
    std::vector<int64_t> ids;
    int64_t parent = 0;
    int index = -1;
    if (!ReadIds(args, "ids", bookmarks::kMaxBatch, &ids) || !ReadId(args, "parentId", &parent) ||
        !ReadOptionalInt(args, "index", -1, kMaxIndex, -1, &index)) {
      return bad("expected {ids: id[1..1000], parentId: id, index?: int}");
    }
    if (!post([ids, parent, index, reply_write](BookmarkStore& store) {
          reply_write(store.Move(ids, parent, index));
        })) {
      unavailable();
    }
    return;
  }

  if (cmd == "bookmarks.remove") {
    std::vector<int64_t> ids;
    if (!ReadIds(args, "ids", bookmarks::kMaxBatch, &ids)) return bad("expected {ids: id[1..1000]}");
    if (!post([this, callback, ids](BookmarkStore& store) {
          auto removed = std::make_shared<std::vector<int64_t>>();
          const Status status = store.Remove(ids, removed.get());
          PostUi([callback, status, removed](BookmarksFeature& self) {
            if (status != Status::kOk) return ReplyStatus(callback, status);
            CefRefPtr<CefDictionaryValue> out = CefDictionaryValue::Create();
            out->SetList("removed", IdsToList(*removed));
            ReplyDictionary(callback, out);
            self.NotifyChanged();
          });
        })) {
      unavailable();
    }
    return;
  }

  if (cmd == "bookmarks.restore") {
    std::vector<int64_t> ids;
    if (!ReadIds(args, "ids", bookmarks::kMaxBatch, &ids)) return bad("expected {ids: id[1..1000]}");
    if (!post([this, callback, ids](BookmarkStore& store) {
          auto restored = std::make_shared<std::vector<bookmarks::RestoreResult>>();
          const Status status = store.Restore(ids, restored.get());
          PostUi([callback, status, restored](BookmarksFeature& self) {
            if (status != Status::kOk) return ReplyStatus(callback, status);
            CefRefPtr<CefListValue> list = CefListValue::Create();
            list->SetSize(restored->size());
            for (size_t i = 0; i < restored->size(); ++i) {
              CefRefPtr<CefDictionaryValue> r = CefDictionaryValue::Create();
              r->SetInt("id", static_cast<int>((*restored)[i].id));
              r->SetInt("parentId", static_cast<int>((*restored)[i].parent_id));
              list->SetDictionary(i, r);
            }
            CefRefPtr<CefDictionaryValue> out = CefDictionaryValue::Create();
            out->SetList("restored", list);
            ReplyDictionary(callback, out);
            self.NotifyChanged();
          });
        })) {
      unavailable();
    }
    return;
  }

  if (cmd == "bookmarks.purge") {
    std::vector<int64_t> ids;
    if (!ReadIds(args, "ids", bookmarks::kMaxBatch, &ids)) return bad("expected {ids: id[1..1000]}");
    if (!post([this, callback, ids](BookmarkStore& store) {
          int purged = 0;
          const Status status = store.Purge(ids, &purged);
          PostUi([callback, status, purged](BookmarksFeature& self) {
            if (status != Status::kOk) return ReplyStatus(callback, status);
            CefRefPtr<CefDictionaryValue> out = CefDictionaryValue::Create();
            out->SetInt("purged", purged);
            ReplyDictionary(callback, out);
            self.NotifyChanged();
          });
        })) {
      unavailable();
    }
    return;
  }

  if (cmd == "bookmarks.sort") {
    int64_t id = 0;
    std::optional<std::string> by;
    if (!ReadId(args, "id", &id) || !ReadOptionalString(args, "by", 16, &by)) {
      return bad("expected {id, by?: 'title'|'url'|'newest'|'oldest'}");
    }
    bookmarks::SortOrder order = bookmarks::SortOrder::kTitle;
    const std::string key = by.value_or("title");
    if (key == "url") order = bookmarks::SortOrder::kUrl;
    else if (key == "newest") order = bookmarks::SortOrder::kNewest;
    else if (key == "oldest") order = bookmarks::SortOrder::kOldest;
    else if (key != "title") return bad("by must be 'title', 'url', 'newest' or 'oldest'");
    if (!post([id, order, reply_write](BookmarkStore& store) {
          reply_write(store.SortFolder(id, order));
        })) {
      unavailable();
    }
    return;
  }

  if (cmd == "bookmarks.open") {
    std::vector<int64_t> ids;
    std::optional<std::string> where;
    if (!ReadIds(args, "ids", kMaxOpen, &ids) || !ReadOptionalString(args, "where", 16, &where)) {
      return bad("expected {ids: id[1..100], where?: 'current'|'tab'|'background'|'window'}");
    }
    const std::string w = where.value_or("tab");
    OpenDisposition disposition = OpenDisposition::kForegroundTab;
    if (w == "current") disposition = OpenDisposition::kCurrentTab;
    else if (w == "background") disposition = OpenDisposition::kBackgroundTab;
    else if (w == "window") disposition = OpenDisposition::kNewWindow;
    else if (w != "tab") return bad("where must be 'current', 'tab', 'background' or 'window'");
    if (disposition == OpenDisposition::kCurrentTab && ids.size() != 1) {
      return bad("'current' opens exactly one bookmark");
    }
    const int tab_id = request.tab_id;
    // "Open in new window" from a private window stays private (INC-001).
    const bool is_private = request.is_private;
    if (!post([this, callback, ids, disposition, tab_id, is_private](BookmarkStore& store) {
          auto urls = std::make_shared<std::vector<std::string>>();
          for (int64_t id : ids) {
            std::optional<Node> node = store.Get(id);
            if (node && !node->deleted && !node->is_folder() &&
                bookmarks::IsBookmarkableUrl(node->url)) {
              urls->push_back(node->url);
            }
          }
          PostUi([callback, urls, disposition, tab_id, is_private](BookmarksFeature& self) {
            if (urls->empty() || !self.host_) return ReplyError(callback, 404, "not found");
            if (disposition == OpenDisposition::kNewWindow) {
              self.host_->OpenWindow(*urls, 0, is_private);
            } else {
              for (size_t i = 0; i < urls->size(); ++i) {
                // Several bookmarks: the first in front, the rest behind it.
                const OpenDisposition d =
                    i == 0 ? disposition : OpenDisposition::kBackgroundTab;
                self.host_->OpenUrl((*urls)[i], d, tab_id);
              }
            }
            ReplyOk(callback);
          });
        })) {
      unavailable();
    }
    return;
  }

  ReplyError(callback, 404, "unknown command");
}

VEYRA_REGISTER_FEATURE(BookmarksFeature);

}  // namespace veyra
