// "readinglist" feature (RL-001..RL-003, PG-006; docs/bridge/readinglist.md): one profile's reading list and
// reader view.
//
//  - The list lives in <profile>/Veyra/readinglist.db (core/reading_list_store.h) and syncs end-to-end
//    encrypted as the "readinglist" collection (app/features/sync/collections/core/readinglist_sync.h) through
//    ReadingListSyncAccess. Offline copies (stripped page snapshots) stay on this device.
//  - Reader check: when a tab's main frame finished loading an http(s) page, its current DOM is serialized by
//    the renderer (CefFrame::GetSource: native, the page cannot see or change it, no DevTools) and scored on a
//    worker thread (core/page_snapshot.h AnalyzePage, Readability's isProbablyReaderable rule). The sidebar
//    shows the reader chip from the "readinglist.tab" event.
//  - Reader view: veyra://reader/ (ui/src/pages/reader). The page gets the stripped snapshot through the
//    bridge and runs Mozilla Readability on an inert DOMParser document inside Veyra's own page (strict CSP,
//    no page scripts, no network but https images); the web page never sees any of it.
//    veyra://reader/?t=<token> shows a live tab's page (a random token for an in-memory snapshot, also in
//    private windows), veyra://reader/?id=<item> a saved item from its offline copy (works without network).
//
// Privacy: private windows can use the reader view but never add to the list (INC-001: nothing about a private
// tab is written to disk) and never read the profile's list or copies. Nothing about pages (URLs, titles) is
// logged.

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <deque>
#include <map>
#include <memory>
#include <optional>
#include <random>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "app/features/feature.h"
#include "app/features/readinglist/core/page_snapshot.h"
#include "app/features/readinglist/core/reading_list_store.h"
#include "app/features/readinglist/core/reading_list_sync_access.h"
#include "app/features/readinglist/core/reading_list_url.h"
#include "app/services/db/db_worker.h"
#include "app/services/prefs/prefs.h"
#include "include/base/cef_callback.h"
#include "include/base/cef_logging.h"
#include "include/cef_parser.h"
#include "include/cef_task.h"
#include "include/wrapper/cef_closure_task.h"
#include "include/wrapper/cef_helpers.h"

namespace veyra {
namespace {

using readinglist::ArticleInfo;
using readinglist::Entry;
using readinglist::PageMeta;
using readinglist::ReadingListStore;

constexpr char kReaderPrefix[] = "veyra://reader/";
constexpr size_t kMaxTokens = 12;
constexpr int64_t kPendingReaderMs = 2 * 60 * 1000;

// Reader settings (the reader page's controls).
constexpr char kPrefTheme[] = "readinglist.readerTheme";      // system | light | sepia | dark
constexpr char kPrefFont[] = "readinglist.readerFont";        // serif | sans
constexpr char kPrefSize[] = "readinglist.readerSize";        // 15..28 px
constexpr char kPrefWidth[] = "readinglist.readerWidth";      // 0 narrow, 1 medium, 2 wide
constexpr char kPrefSpacing[] = "readinglist.readerSpacing";  // 0 compact, 1 normal, 2 airy
constexpr char kPrefAlign[] = "readinglist.readerAlign";      // start | justify

int64_t NowMs() {
  using namespace std::chrono;
  return duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
}

std::string RandomToken() {
  static constexpr char kHex[] = "0123456789abcdef";
  std::random_device rd;
  std::string out;
  for (int i = 0; i < 32; ++i) out.push_back(kHex[rd() & 0xF]);
  return out;
}

bool StartsWith(const std::string& s, std::string_view prefix) { return s.rfind(prefix, 0) == 0; }

// The value of |key| in the query of a veyra://reader/ URL ("" if none). Values are hex IDs and tokens.
std::string ReaderParam(const std::string& url, const std::string& key) {
  const size_t q = url.find('?');
  if (q == std::string::npos) return {};
  std::string query = url.substr(q + 1);
  if (const size_t hash = query.find('#'); hash != std::string::npos) query.resize(hash);
  size_t start = 0;
  while (start <= query.size()) {
    const size_t amp = query.find('&', start);
    const std::string part = query.substr(start, amp == std::string::npos ? std::string::npos : amp - start);
    if (StartsWith(part, key + "=")) return part.substr(key.size() + 1);
    if (amp == std::string::npos) break;
    start = amp + 1;
  }
  return {};
}

bool IsToken(const std::string& s) {
  return s.size() == 32 && std::all_of(s.begin(), s.end(), [](char c) {
           return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
         });
}

std::string StringArg(const CefRefPtr<CefDictionaryValue>& args, const char* key, size_t max_bytes) {
  if (args->GetType(key) != VTYPE_STRING) return {};
  std::string v = args->GetString(key).ToString();
  if (v.size() > max_bytes) v.clear();
  return v;
}

// JSON numbers arrive as INT when they fit, else DOUBLE.
bool IntArg(const CefRefPtr<CefDictionaryValue>& args, const char* key, int* out) {
  if (args->GetType(key) == VTYPE_INT) {
    *out = args->GetInt(key);
    return true;
  }
  if (args->GetType(key) == VTYPE_DOUBLE) {
    const double d = args->GetDouble(key);
    if (!(d > -1e9 && d < 1e9)) return false;
    *out = static_cast<int>(d);
    return true;
  }
  return false;
}

ArticleInfo InfoOf(const PageMeta& meta, const std::string& url, const std::string& tab_title) {
  ArticleInfo info;
  info.title = !meta.title.empty() ? meta.title : tab_title;
  info.site = !meta.site.empty() ? meta.site : readinglist::SiteOfUrl(url);
  info.excerpt = meta.excerpt;
  info.lead_image = meta.lead_image;
  info.minutes = meta.text_chars ? static_cast<int>(readinglist::EstimateMinutes(meta.text_chars, meta.lang)) : 0;
  info.lang = meta.lang;
  info.dir = meta.dir;
  return info;
}

CefRefPtr<CefDictionaryValue> ItemDict(const Entry& e) {
  CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
  d->SetString("id", e.id);
  d->SetString("url", e.url);
  d->SetString("title", e.info.title);
  d->SetString("site", e.info.site.empty() ? readinglist::SiteOfUrl(e.url) : e.info.site);
  d->SetString("excerpt", e.info.excerpt);
  d->SetString("leadImage", e.info.lead_image);
  d->SetInt("minutes", e.info.minutes);
  d->SetString("lang", e.info.lang);
  d->SetString("dir", e.info.dir);
  d->SetBool("read", e.read);
  d->SetInt("permille", e.permille);
  d->SetDouble("addedMs", static_cast<double>(e.added_ms));
  d->SetDouble("readMs", static_cast<double>(e.read_ms));
  d->SetBool("offline", e.has_offline);
  return d;
}

// A page as the reader check saw it.
struct Capture {
  std::string url;
  std::string title;  // the tab's title
  PageMeta meta;
  std::string html;  // stripped snapshot (only when asked for)
  bool is_private = false;
};

class SourceVisitor : public CefStringVisitor {
 public:
  explicit SourceVisitor(std::function<void(std::shared_ptr<std::string>)> done) : done_(std::move(done)) {}
  void Visit(const CefString& source) override {
    if (!done_) return;
    auto html = std::make_shared<std::string>();
    if (source.length() <= readinglist::kMaxSourceBytes) *html = source.ToString();
    auto done = std::move(done_);
    done_ = nullptr;
    PostToUi([done, html] { done(html); });
  }

 private:
  std::function<void(std::shared_ptr<std::string>)> done_;
  IMPLEMENT_REFCOUNTING(SourceVisitor);
};

class ReadingListFeature : public Feature {
 public:
  ReadingListFeature() = default;
  ~ReadingListFeature() override { Shutdown(); }

  std::string_view name() const override { return "readinglist"; }

  void Start(FeatureHost& host) override {
    host_ = &host;
    prefs::Prefs& prefs = host.Prefs();
    if (!prefs.IsRegistered(kPrefTheme)) {
      prefs.Register(kPrefTheme, std::string("system"));
      prefs.Register(kPrefFont, std::string("serif"));
      prefs.Register(kPrefSize, int64_t{19});
      prefs.Register(kPrefWidth, int64_t{1});
      prefs.Register(kPrefSpacing, int64_t{1});
      prefs.Register(kPrefAlign, std::string("start"));
    }
    const std::string dir = host.DataDir();
    if (dir.empty()) {
      LOG(ERROR) << "readinglist: no data folder; the reading list is unavailable";
      return;
    }
    worker_ = std::make_unique<db::DbWorker>(dir + "/readinglist.db", ReadingListStore::Migrations(),
                                             [](const std::string& error) { LOG(ERROR) << "readinglist: " << error; });
    sync_access_ = std::make_unique<SyncAccess>(this);
    sync_key_ = dir;
    readinglist::ReadingListSyncAccessRegistry()[sync_key_] = sync_access_.get();
    const int64_t now = NowMs();
    PostStore([now](ReadingListStore& store) { store.PurgeTombstones(now); });
    RefreshSaved();
  }

  void Shutdown() override {
    if (sync_access_) {
      auto& registry = readinglist::ReadingListSyncAccessRegistry();
      auto it = registry.find(sync_key_);
      if (it != registry.end() && it->second == sync_access_.get()) registry.erase(it);
      sync_observer_ = nullptr;
    }
    if (worker_) {
      worker_->Shutdown();
      worker_.reset();
    }
    *alive_ = false;
    frames_.clear();
    host_ = nullptr;
  }

  // ------------------------------------------------------------------ Tab events

  void OnTabNavigated(const TabInfo& info, NavigationKind) override {
    frames_.erase(info.tab_id);
    TabState& s = tabs_[info.tab_id];
    s = TabState();
    s.url = info.url;
    s.window_id = info.window_id;
    SendTabState(info);
  }

  void OnTabLoaded(const TabInfo& info, CefRefPtr<CefFrame> frame, int http_status) override {
    TabState& s = tabs_[info.tab_id];
    s.url = info.url;
    s.window_id = info.window_id;
    s.private_tab = info.is_private;
    if (!readinglist::IsSaveableUrl(info.url) || !frame || (http_status >= 400)) {
      SendTabState(info);
      return;
    }
    frames_[info.tab_id] = frame;
    const std::string id = readinglist::ItemIdForUrl(info.url);
    const bool saved = !info.is_private && saved_ids_.count(id);
    const bool pending = PendingReader(id);
    const int gen = ++s.gen;
    const int tab_id = info.tab_id;
    CaptureTab(info, /*with_html=*/saved, [this, tab_id, gen, id, saved, pending](std::shared_ptr<Capture> c) {
      auto it = tabs_.find(tab_id);
      if (!c || it == tabs_.end() || it->second.gen != gen) return;
      it->second.checked = true;
      it->second.readerable = c->meta.readerable;
      it->second.minutes = c->meta.text_chars
                               ? static_cast<int>(readinglist::EstimateMinutes(c->meta.text_chars, c->meta.lang))
                               : 0;
      SendTabState(tab_id);
      if (saved && !c->is_private) StoreCopy(*c, id, /*replace=*/false, pending ? tab_id : 0);
    });
  }

  void OnTabActivated(const TabInfo& info) override {
    auto it = tabs_.find(info.tab_id);
    if (it == tabs_.end() || it->second.url != info.url) {
      TabState& s = tabs_[info.tab_id];
      s = TabState();
      s.url = info.url;
    }
    tabs_[info.tab_id].window_id = info.window_id;
    SendTabState(info);
  }

  void OnTabClosed(const TabInfo& info, bool) override {
    tabs_.erase(info.tab_id);
    frames_.erase(info.tab_id);
  }

  void OnSidebarReady(int window_id) override {
    if (!host_) return;
    for (const TabInfo& t : host_->AllTabs()) {
      if (t.window_id == window_id && t.active) SendTabState(t);
    }
  }

  // ------------------------------------------------------------------ Commands

  std::vector<commands::CommandSpec> Commands() const override {
    return {
        {.id = "readinglist.add",
         .title = "Add page to reading list",
         .category = "Reading list",
         .keywords = "save later read pocket",
         .keys = {"Mod+Shift+D"}},
        {.id = "readinglist.show",
         .title = "Show reading list",
         .category = "Reading list",
         .keywords = "saved articles later",
         .keys = {"Mod+Shift+L"}},
        {.id = "readinglist.reader",
         .title = "Reader view",
         .category = "Reading list",
         .keywords = "reader mode article clean read distraction",
         .win_keys = {"F9"},
         .mac_keys = {"Cmd+Alt+R"}},
    };
  }

  bool RunCommand(std::string_view id, const TabInfo& active) override {
    if (id == "readinglist.add") {
      if (active.tab_id) AddTab(active, nullptr);
      return true;
    }
    if (id == "readinglist.show") {
      if (host_) host_->SendToWindow(active.window_id, "readinglist.showPanel", CefDictionaryValue::Create());
      return true;
    }
    if (id == "readinglist.reader") {
      if (active.tab_id) ToggleReader(active, nullptr);
      return true;
    }
    return false;
  }

  void PageContextItems(const TabInfo& tab, const std::string& link_url, std::vector<PageMenuItem>* items) override {
    if (tab.is_private || !worker_) return;
    const int tab_id = tab.tab_id;
    if (!link_url.empty()) {
      if (!readinglist::IsSaveableUrl(link_url) || saved_ids_.count(readinglist::ItemIdForUrl(link_url))) return;
      auto alive = alive_;
      const int window_id = tab.window_id;
      items->push_back({"Add link to reading list", [this, alive, link_url, window_id] {
                          if (*alive) AddUrl(link_url, ArticleInfo(), nullptr, window_id);
                        }});
      return;
    }
    if (!readinglist::IsSaveableUrl(tab.url)) return;
    auto alive = alive_;
    if (!saved_ids_.count(readinglist::ItemIdForUrl(tab.url))) {
      items->push_back({"Add page to reading list", [this, alive, tab_id] {
                          if (!*alive) return;
                          if (const TabInfo* t = FindTab(tab_id)) AddTab(*t, nullptr);
                        }});
    }
    auto it = tabs_.find(tab_id);
    if (it != tabs_.end() && it->second.readerable) {
      items->push_back({"Open in reader view", [this, alive, tab_id] {
                          if (!*alive) return;
                          if (const TabInfo* t = FindTab(tab_id)) ToggleReader(*t, nullptr);
                        }});
    }
  }

  // ------------------------------------------------------------------ Bridge

  bool AllowCommandFromPage(std::string_view page_host, std::string_view cmd) const override {
    if (page_host == "reader") {
      return cmd == "readinglist.article" || cmd == "readinglist.setInfo" || cmd == "readinglist.setProgress" ||
             cmd == "readinglist.setRead" || cmd == "readinglist.prefs" || cmd == "readinglist.setPrefs" ||
             cmd == "readinglist.openLink" || cmd == "readinglist.exit" || cmd == "readinglist.saveReader";
    }
    // The new tab page's and the Dashboard's (WRK-005) reading list widgets.
    if (page_host == "newtab" || page_host == "dashboard") {
      return cmd == "readinglist.list" || cmd == "readinglist.open" || cmd == "readinglist.showPanel";
    }
    if (page_host == "palette") return cmd == "readinglist.list" || cmd == "readinglist.open";
    return false;
  }

  void HandleCommand(const BridgeRequest& request, BridgeCallback callback) override {
    CEF_REQUIRE_UI_THREAD();
    const std::string& cmd = request.cmd;
    const CefRefPtr<CefDictionaryValue>& args = request.args;
    // Reader settings and the live-page reader work in private windows; the list does not (INC-001).
    if (cmd == "readinglist.prefs") return ReplyDictionary(callback, PrefsDict());
    if (cmd == "readinglist.setPrefs") return SetPrefs(args, callback);
    if (cmd == "readinglist.article") return Article(request, callback);
    if (cmd == "readinglist.openLink") return OpenLink(request, callback);
    if (cmd == "readinglist.exit") return Exit(request, callback);
    if (cmd == "readinglist.toggleReader") {
      int tab_id = 0;
      const TabInfo* tab = IntArg(args, "tabId", &tab_id) ? FindTab(tab_id) : nullptr;
      if (!tab) return ReplyError(callback, 400, "bad tabId");
      return ToggleReader(*tab, callback);
    }
    if (cmd == "readinglist.tabState") {
      int tab_id = 0;
      const TabInfo* tab = IntArg(args, "tabId", &tab_id) ? FindTab(tab_id) : nullptr;
      if (!tab) return ReplyError(callback, 400, "bad tabId");
      return ReplyDictionary(callback, TabStateDict(*tab));
    }
    if (request.is_private) return ReplyError(callback, 403, "not in private windows");
    if (cmd == "readinglist.showPanel") {
      // The new tab widget's "Show all": the calling window's sidebar opens the sheet (open: never closes it).
      if (host_ && request.window_id) {
        CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
        d->SetBool("open", true);
        host_->SendToWindow(request.window_id, "readinglist.showPanel", d);
      }
      return ReplyOk(callback);
    }
    if (!worker_) return ReplyError(callback, 503, "reading list unavailable");

    if (cmd == "readinglist.list") {
      PostStore(
          [this, callback](ReadingListStore& store) {
            auto items = std::make_shared<std::vector<Entry>>(store.List());
            PostUi([items, callback](ReadingListFeature&) {
              CefRefPtr<CefListValue> list = CefListValue::Create();
              for (const Entry& e : *items) list->SetDictionary(list->GetSize(), ItemDict(e));
              CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
              d->SetList("items", list);
              ReplyDictionary(callback, d);
            });
          },
          callback);
      return;
    }
    if (cmd == "readinglist.add") {
      int tab_id = 0;
      if (IntArg(args, "tabId", &tab_id)) {
        const TabInfo* tab = FindTab(tab_id);
        if (!tab) return ReplyError(callback, 400, "bad tabId");
        if (tab->is_private) return ReplyError(callback, 403, "not in private windows");
        return AddTab(*tab, callback);
      }
      const std::string url = StringArg(args, "url", readinglist::kMaxUrlBytes);
      if (!readinglist::IsSaveableUrl(url)) return ReplyError(callback, 400, "bad url");
      ArticleInfo info;
      info.title = StringArg(args, "title", 4096);
      return AddUrl(url, info, callback);
    }
    if (cmd == "readinglist.saveReader") {
      const std::string token = StringArg(args, "t", 64);
      auto it = tokens_.find(token);
      if (it == tokens_.end() || it->second.capture->is_private) return ReplyError(callback, 404, "no such page");
      std::shared_ptr<Capture> c = it->second.capture;
      return AddCapture(*c, callback);
    }
    const std::string id = StringArg(args, "id", 64);
    if (!readinglist::IsItemId(id)) return ReplyError(callback, 400, "bad id");
    if (cmd == "readinglist.remove") {
      const int64_t now = NowMs();
      return Mutate(callback, [id, now](ReadingListStore& store) { return store.Remove(id, now); });
    }
    if (cmd == "readinglist.setRead") {
      if (args->GetType("read") != VTYPE_BOOL) return ReplyError(callback, 400, "bad read");
      const bool read = args->GetBool("read");
      const int64_t now = NowMs();
      return Mutate(callback, [id, read, now](ReadingListStore& store) {
        std::optional<Entry> e = store.Get(id);
        if (!e || !e->alive) return false;
        if (e->read == read) return true;
        return store.SetRead(id, read, now);
      });
    }
    if (cmd == "readinglist.setProgress") {
      int permille = 0;
      if (!IntArg(args, "permille", &permille)) return ReplyError(callback, 400, "bad permille");
      permille = std::clamp(permille, 0, 1000);
      const int64_t now = NowMs();
      return Mutate(
          callback,
          [id, permille, now](ReadingListStore& store) {
            std::optional<Entry> e = store.Get(id);
            if (!e || !e->alive) return false;
            // Small moves are not worth a sync record.
            if (std::abs(e->permille - permille) < 5) return true;
            return store.SetProgress(id, permille, now);
          },
          /*quiet=*/true);
    }
    if (cmd == "readinglist.setInfo") {
      ArticleInfo info;
      info.title = StringArg(args, "title", 4096);
      info.site = StringArg(args, "site", 1024);
      info.excerpt = StringArg(args, "excerpt", 8192);
      info.lead_image = StringArg(args, "leadImage", readinglist::kMaxUrlBytes);
      int minutes = 0;
      if (IntArg(args, "minutes", &minutes)) info.minutes = std::clamp(minutes, 0, 999);
      info.lang = StringArg(args, "lang", 64);
      info.dir = StringArg(args, "dir", 8);
      return Mutate(callback, [id, info](ReadingListStore& store) {
        std::optional<Entry> e = store.Get(id);
        if (!e || !e->alive) return false;
        ArticleInfo merged = readinglist::CleanInfo(info);
        // Keep what the reader could not tell.
        if (merged.title.empty()) merged.title = e->info.title;
        if (merged.site.empty()) merged.site = e->info.site;
        if (merged.excerpt.empty()) merged.excerpt = e->info.excerpt;
        if (merged.lead_image.empty()) merged.lead_image = e->info.lead_image;
        if (merged.lang.empty()) merged.lang = e->info.lang;
        if (merged.dir.empty()) merged.dir = e->info.dir;
        if (merged == e->info) return true;
        return store.SetInfo(id, merged);
      });
    }
    if (cmd == "readinglist.open") {
      const bool reader = args->GetType("reader") == VTYPE_BOOL && args->GetBool("reader");
      const std::string how = StringArg(args, "disposition", 16);
      const OpenDisposition disposition = how == "background" ? OpenDisposition::kBackgroundTab
                                          : how == "current"  ? OpenDisposition::kCurrentTab
                                                              : OpenDisposition::kForegroundTab;
      const int tab_id = request.tab_id;
      PostStore(
          [this, id, reader, disposition, tab_id, callback](ReadingListStore& store) {
            std::optional<Entry> e = store.Get(id);
            PostUi([e, id, reader, disposition, tab_id, callback](ReadingListFeature& self) {
              if (!e || !e->alive || !self.host_) return ReplyError(callback, 404, "no such item");
              if (reader && e->has_offline) {
                self.host_->OpenUrl(std::string(kReaderPrefix) + "?id=" + id, disposition, tab_id);
              } else {
                // Without a copy: the page loads, its copy is kept, then the tab switches to the reader.
                if (reader) self.pending_reader_[id] = NowMs() + kPendingReaderMs;
                self.host_->OpenUrl(e->url, disposition, tab_id);
              }
              ReplyOk(callback);
            });
          },
          callback);
      return;
    }
    ReplyError(callback, 404, "unknown command");
  }

 private:
  struct TabState {
    std::string url;
    int window_id = 0;
    bool private_tab = false;
    bool checked = false;
    bool readerable = false;
    int minutes = 0;
    int gen = 0;
  };
  struct Token {
    std::shared_ptr<Capture> capture;
    int64_t created_ms = 0;
  };

  class SyncAccess : public readinglist::ReadingListSyncAccess {
   public:
    explicit SyncAccess(ReadingListFeature* feature) : feature_(feature) {}
    void PostDb(std::function<void(db::Database*)> task) override {
      db::DbWorker* worker = feature_->worker_.get();
      if (!worker) {
        task(nullptr);
        return;
      }
      worker->Post([worker, task = std::move(task)](db::Database& db) { task(worker->healthy() ? &db : nullptr); });
    }
    void ChangedFromSync() override { feature_->Changed(/*local=*/false); }
    void SetLocalChangeObserver(std::function<void()> observer) override {
      feature_->sync_observer_ = std::move(observer);
    }

   private:
    ReadingListFeature* feature_;
  };

  using StoreTask = std::function<void(ReadingListStore&)>;

  bool PostStore(StoreTask task, BridgeCallback on_unavailable = nullptr) {
    if (!worker_) {
      if (on_unavailable) ReplyError(on_unavailable, 503, "reading list unavailable");
      return false;
    }
    db::DbWorker* worker = worker_.get();
    worker_->Post([worker, task = std::move(task), on_unavailable](db::Database& db) {
      if (!worker->healthy()) {
        if (on_unavailable) {
          PostToUi([on_unavailable] { ReplyError(on_unavailable, 503, "reading list unavailable"); });
        }
        return;
      }
      ReadingListStore store(db);
      task(store);
    });
    return true;
  }

  void PostUi(std::function<void(ReadingListFeature&)> task) {
    auto alive = alive_;
    ReadingListFeature* self = this;
    PostToUi([alive, self, task = std::move(task)] {
      if (*alive) task(*self);
    });
  }

  // Runs |change| on the DB thread; replies ok / 404 and tells everyone.
  void Mutate(BridgeCallback callback, std::function<bool(ReadingListStore&)> change, bool quiet = false) {
    PostStore(
        [this, change = std::move(change), callback, quiet](ReadingListStore& store) {
          const bool ok = change(store);
          PostUi([ok, callback, quiet](ReadingListFeature& self) {
            if (!ok) return ReplyError(callback, 404, "no such item");
            self.Changed(/*local=*/true, quiet);
            ReplyOk(callback);
          });
        },
        callback);
  }

  // After every change: the sidebar and pages refresh, the chip state follows, sync uploads local changes.
  void Changed(bool local, bool quiet = false) {
    if (!quiet && host_) host_->Broadcast("readinglist.changed", CefDictionaryValue::Create());
    RefreshSaved();
    if (local && sync_observer_) sync_observer_();
  }

  void RefreshSaved() {
    PostStore([this](ReadingListStore& store) {
      auto ids = std::make_shared<std::set<std::string>>();
      for (const Entry& e : store.List()) ids->insert(e.id);
      PostUi([ids](ReadingListFeature& self) {
        const bool differ = *ids != self.saved_ids_;
        self.saved_ids_ = std::move(*ids);
        if (differ && self.host_) {
          for (const TabInfo& t : self.host_->AllTabs()) {
            if (t.active) self.SendTabState(t);
          }
        }
      });
    });
  }

  const TabInfo* FindTab(int tab_id) {
    if (!host_) return nullptr;
    tab_cache_ = host_->AllTabs();
    for (const TabInfo& t : tab_cache_) {
      if (t.tab_id == tab_id) return &t;
    }
    return nullptr;
  }

  bool PendingReader(const std::string& id) {
    auto it = pending_reader_.find(id);
    if (it == pending_reader_.end()) return false;
    if (it->second < NowMs()) {
      pending_reader_.erase(it);
      return false;
    }
    return true;
  }

  // Serializes the tab's current DOM and analyzes it on a worker thread. |done| gets null when the page is not
  // available (still loading, gone, too large).
  void CaptureTab(const TabInfo& tab, bool with_html, std::function<void(std::shared_ptr<Capture>)> done) {
    auto it = frames_.find(tab.tab_id);
    if (it == frames_.end() || !it->second || !it->second->IsValid() || !readinglist::IsSaveableUrl(tab.url)) {
      done(nullptr);
      return;
    }
    auto base = std::make_shared<Capture>();
    base->url = tab.url;
    base->title = tab.title;
    base->is_private = tab.is_private;
    auto alive = alive_;
    it->second->GetSource(new SourceVisitor([alive, base, with_html, done](std::shared_ptr<std::string> html) {
      if (!*alive) return;
      if (html->empty()) return done(nullptr);
      CefPostTask(TID_FILE_USER_BLOCKING,
                  base::BindOnce(
                      [](std::shared_ptr<bool> alive, std::shared_ptr<Capture> c, std::shared_ptr<std::string> html,
                         bool with_html, std::function<void(std::shared_ptr<Capture>)> done) {
                        c->meta = readinglist::AnalyzePage(*html, c->url);
                        if (with_html) c->html = readinglist::StripForSnapshot(*html);
                        html.reset();
                        PostToUi([alive, c, done] {
                          if (*alive) done(c);
                        });
                      },
                      alive, base, html, with_html, done));
    }));
  }

  // Keeps |c| as the offline copy of item |id| (RL-003; never for private tabs). |reader_tab|: switch that tab
  // to the reader afterwards (an item opened "in reader" without a copy).
  void StoreCopy(const Capture& c, const std::string& id, bool replace, int reader_tab) {
    if (c.is_private || c.html.empty()) return;
    const std::string url = c.url;
    const std::string html = c.html;
    const ArticleInfo info = InfoOf(c.meta, c.url, c.title);
    const int64_t now = NowMs();
    PostStore([this, url, html, info, id, replace, reader_tab, now](ReadingListStore& store) {
      std::optional<Entry> e = store.Get(id);
      if (!e || !e->alive) return;
      bool changed = false;
      if (replace || !e->has_offline) store.SaveOffline(id, html, url, now);
      // Fill in what an item saved from a link (or on another device) lacked.
      std::optional<Entry> after = store.Add(e->url, info, now);
      changed = after && !(after->info == e->info);
      PostUi([changed, id, reader_tab](ReadingListFeature& self) {
        if (changed) self.Changed(/*local=*/true);
        else if (self.host_) self.host_->Broadcast("readinglist.changed", CefDictionaryValue::Create());
        if (reader_tab && self.host_) {
          self.pending_reader_.erase(id);
          self.host_->OpenUrl(std::string(kReaderPrefix) + "?id=" + id, OpenDisposition::kCurrentTab, reader_tab);
        }
      });
    });
  }

  // |callback| null: a shortcut or menu item; the window that asked (|tab|'s) shows the confirmation.
  void AddTab(const TabInfo& tab, BridgeCallback callback) {
    const int window_id = callback ? 0 : tab.window_id;
    if (tab.is_private) {
      if (callback) ReplyError(callback, 403, "not in private windows");
      return;
    }
    if (StartsWith(tab.url, kReaderPrefix)) {
      // The reader page of a live tab: save its page.
      auto it = tokens_.find(ReaderParam(tab.url, "t"));
      if (it != tokens_.end()) return AddCapture(*it->second.capture, callback, window_id);
      if (callback) ReplyError(callback, 400, "cannot save this page");
      return;
    }
    if (!readinglist::IsSaveableUrl(tab.url)) {
      if (callback) ReplyError(callback, 400, "cannot save this page");
      return;
    }
    const std::string url = tab.url;
    const std::string title = tab.title;
    auto alive = alive_;
    CaptureTab(tab, /*with_html=*/true, [this, alive, url, title, callback, window_id](std::shared_ptr<Capture> c) {
      if (!*alive) return;
      if (c) return AddCapture(*c, callback, window_id);
      ArticleInfo info;
      info.title = title;
      AddUrl(url, info, callback, window_id);  // The copy is kept when the page loads next time.
    });
  }

  void AddCapture(const Capture& c, BridgeCallback callback, int window_id = 0) {
    if (c.is_private) {
      if (callback) ReplyError(callback, 403, "not in private windows");
      return;
    }
    const ArticleInfo info = InfoOf(c.meta, c.url, c.title);
    const std::string url = c.url;
    const std::string html = c.html;
    const int64_t now = NowMs();
    const bool posted = PostStore(
        [this, url, info, html, now, callback, window_id](ReadingListStore& store) {
          bool created = false;
          std::optional<Entry> e = store.Add(url, info, now, &created);
          if (e && !html.empty() && store.SaveOffline(e->id, html, url, now)) e = store.Get(e->id);
          PostUi([e, created, callback, window_id](ReadingListFeature& self) { self.Added(e, created, callback, window_id); });
        },
        callback);
    (void)posted;
  }

  void AddUrl(const std::string& url, const ArticleInfo& given, BridgeCallback callback, int window_id = 0) {
    ArticleInfo info = given;
    if (info.site.empty()) info.site = readinglist::SiteOfUrl(url);
    const int64_t now = NowMs();
    PostStore(
        [this, url, info, now, callback, window_id](ReadingListStore& store) {
          bool created = false;
          std::optional<Entry> e = store.Add(url, info, now, &created);
          PostUi([e, created, callback, window_id](ReadingListFeature& self) { self.Added(e, created, callback, window_id); });
        },
        callback);
  }

  void Added(const std::optional<Entry>& e, bool created, BridgeCallback callback, int window_id) {
    if (!e) {
      if (callback) ReplyError(callback, 500, "could not save");
      return;
    }
    Changed(/*local=*/true);
    if (host_ && window_id) {
      CefRefPtr<CefDictionaryValue> d = ItemDict(*e);
      d->SetBool("created", created);
      d->SetInt("windowId", window_id);
      host_->SendToWindow(window_id, "readinglist.added", d);
    }
    if (callback) {
      CefRefPtr<CefDictionaryValue> d = ItemDict(*e);
      d->SetBool("created", created);
      ReplyDictionary(callback, d);
    }
  }

  // Opens the reader for a web tab, or leaves it for the reader page.
  void ToggleReader(const TabInfo& tab, BridgeCallback callback) {
    if (!host_) return;
    if (StartsWith(tab.url, kReaderPrefix)) {
      const std::string url = OriginalUrl(tab.url);
      if (!url.empty()) host_->OpenUrl(url, OpenDisposition::kCurrentTab, tab.tab_id);
      if (callback) ReplyOk(callback);
      return;
    }
    if (!readinglist::IsSaveableUrl(tab.url)) {
      if (callback) ReplyError(callback, 400, "no reader view for this page");
      return;
    }
    const int tab_id = tab.tab_id;
    const std::string url = tab.url;
    auto alive = alive_;
    CaptureTab(tab, /*with_html=*/true, [this, alive, tab_id, url, callback](std::shared_ptr<Capture> c) {
      if (!*alive || !host_) return;
      if (!c || c->html.empty()) {
        if (callback) ReplyError(callback, 409, "the page is not ready");
        return;
      }
      const TabInfo* now = FindTab(tab_id);
      if (!now || now->url != url) {
        if (callback) ReplyError(callback, 409, "the page changed");
        return;
      }
      const std::string token = AddToken(c);
      host_->OpenUrl(std::string(kReaderPrefix) + "?t=" + token, OpenDisposition::kCurrentTab, tab_id);
      if (callback) ReplyOk(callback);
    });
  }

  std::string AddToken(std::shared_ptr<Capture> c) {
    while (tokens_.size() >= kMaxTokens) {
      auto oldest = std::min_element(tokens_.begin(), tokens_.end(), [](const auto& a, const auto& b) {
        return a.second.created_ms < b.second.created_ms;
      });
      tokens_.erase(oldest);
    }
    std::string token = RandomToken();
    tokens_[token] = Token{std::move(c), NowMs()};
    return token;
  }

  // The page a reader URL shows ("" if unknown).
  std::string OriginalUrl(const std::string& reader_url) {
    auto it = tokens_.find(ReaderParam(reader_url, "t"));
    if (it != tokens_.end()) return it->second.capture->url;
    auto u = item_urls_.find(ReaderParam(reader_url, "id"));
    return u != item_urls_.end() ? u->second : std::string();
  }

  void Article(const BridgeRequest& request, BridgeCallback callback) {
    const std::string token = StringArg(request.args, "t", 64);
    if (!token.empty()) {
      auto it = tokens_.find(token);
      if (!IsToken(token) || it == tokens_.end() || it->second.capture->is_private != request.is_private) {
        return ReplyError(callback, 404, "this reader page expired");
      }
      const Capture& c = *it->second.capture;
      CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
      d->SetString("url", c.url);
      d->SetString("html", c.html);
      d->SetString("title", c.meta.title.empty() ? c.title : c.meta.title);
      d->SetString("site", c.meta.site.empty() ? readinglist::SiteOfUrl(c.url) : c.meta.site);
      d->SetString("lang", c.meta.lang);
      d->SetString("dir", c.meta.dir);
      d->SetBool("private", c.is_private);
      d->SetBool("offline", false);
      const std::string id = readinglist::ItemIdForUrl(c.url);
      if (c.is_private || !saved_ids_.count(id) || !worker_) {
        d->SetBool("saved", false);
        return ReplyDictionary(callback, d);
      }
      // A saved page: the reader tracks its progress.
      PostStore(
          [id, d, callback](ReadingListStore& store) {
            std::optional<Entry> e = store.Get(id);
            PostToUi([e, d, callback] {
              d->SetBool("saved", e && e->alive);
              if (e && e->alive) d->SetDictionary("item", ItemDict(*e));
              ReplyDictionary(callback, d);
            });
          },
          callback);
      return;
    }
    if (request.is_private) return ReplyError(callback, 403, "not in private windows");
    const std::string id = StringArg(request.args, "id", 64);
    if (!readinglist::IsItemId(id)) return ReplyError(callback, 400, "bad id");
    const int64_t now = NowMs();
    PostStore(
        [this, id, now, callback](ReadingListStore& store) {
          std::optional<Entry> e = store.Get(id);
          std::optional<readinglist::OfflineCopy> copy;
          if (e && e->alive) copy = store.GetOffline(id);
          if (copy) store.TouchOffline(id, now);
          PostUi([e, copy, id, callback](ReadingListFeature& self) {
            if (!e || !e->alive) return ReplyError(callback, 404, "no such item");
            self.item_urls_[id] = e->url;
            CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
            d->SetString("url", e->url);
            d->SetString("html", copy ? copy->html : std::string());
            d->SetString("title", e->info.title);
            d->SetString("site", e->info.site.empty() ? readinglist::SiteOfUrl(e->url) : e->info.site);
            d->SetString("lang", e->info.lang);
            d->SetString("dir", e->info.dir);
            d->SetBool("private", false);
            d->SetBool("offline", true);
            d->SetBool("saved", true);
            d->SetDouble("savedMs", copy ? static_cast<double>(copy->saved_ms) : 0.0);
            d->SetDictionary("item", ItemDict(*e));
            ReplyDictionary(callback, d);
          });
        },
        callback);
  }

  void OpenLink(const BridgeRequest& request, BridgeCallback callback) {
    const std::string url = StringArg(request.args, "url", readinglist::kMaxUrlBytes);
    // Only web links (the article's own links); never veyra://, javascript:, file:.
    if (!readinglist::IsSaveableUrl(url) || !host_) return ReplyError(callback, 400, "bad url");
    const std::string how = StringArg(request.args, "disposition", 16);
    const OpenDisposition d = how == "background" ? OpenDisposition::kBackgroundTab
                              : how == "tab"      ? OpenDisposition::kForegroundTab
                              : how == "window"   ? OpenDisposition::kNewWindow
                                                  : OpenDisposition::kCurrentTab;
    host_->OpenUrl(url, d, request.tab_id);
    ReplyOk(callback);
  }

  void Exit(const BridgeRequest& request, BridgeCallback callback) {
    if (!host_ || !request.tab_id) return ReplyError(callback, 400, "no tab");
    const TabInfo* tab = FindTab(request.tab_id);
    if (!tab) return ReplyError(callback, 400, "no tab");
    const std::string url = OriginalUrl(tab->url);
    if (url.empty()) return ReplyError(callback, 404, "unknown page");
    host_->OpenUrl(url, OpenDisposition::kCurrentTab, request.tab_id);
    ReplyOk(callback);
  }

  CefRefPtr<CefDictionaryValue> PrefsDict() {
    CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
    if (!host_) return d;
    prefs::Prefs& p = host_->Prefs();
    d->SetString("theme", p.GetString(kPrefTheme));
    d->SetString("font", p.GetString(kPrefFont));
    d->SetInt("size", static_cast<int>(p.GetInt(kPrefSize)));
    d->SetInt("width", static_cast<int>(p.GetInt(kPrefWidth)));
    d->SetInt("spacing", static_cast<int>(p.GetInt(kPrefSpacing)));
    d->SetString("align", p.GetString(kPrefAlign));
    return d;
  }

  void SetPrefs(const CefRefPtr<CefDictionaryValue>& args, BridgeCallback callback) {
    if (!host_) return ReplyError(callback, 503, "unavailable");
    prefs::Prefs& p = host_->Prefs();
    const std::string theme = StringArg(args, "theme", 16);
    if (theme == "system" || theme == "light" || theme == "sepia" || theme == "dark") p.Set(kPrefTheme, theme);
    const std::string font = StringArg(args, "font", 16);
    if (font == "serif" || font == "sans") p.Set(kPrefFont, font);
    const std::string align = StringArg(args, "align", 16);
    if (align == "start" || align == "justify") p.Set(kPrefAlign, align);
    int v = 0;
    if (IntArg(args, "size", &v)) p.Set(kPrefSize, int64_t{std::clamp(v, 15, 28)});
    if (IntArg(args, "width", &v)) p.Set(kPrefWidth, int64_t{std::clamp(v, 0, 2)});
    if (IntArg(args, "spacing", &v)) p.Set(kPrefSpacing, int64_t{std::clamp(v, 0, 2)});
    CefRefPtr<CefDictionaryValue> d = PrefsDict();
    host_->Broadcast("readinglist.prefs", d->Copy(false));
    ReplyDictionary(callback, d);
  }

  CefRefPtr<CefDictionaryValue> TabStateDict(const TabInfo& tab) {
    CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
    d->SetInt("tabId", tab.tab_id);
    d->SetInt("windowId", tab.window_id);
    const bool reader = StartsWith(tab.url, kReaderPrefix);
    const bool web = readinglist::IsSaveableUrl(tab.url);
    auto it = tabs_.find(tab.tab_id);
    const bool same = it != tabs_.end() && it->second.url == tab.url;
    d->SetBool("reader", reader);
    d->SetBool("readerable", same && it->second.readerable);
    d->SetInt("minutes", same ? it->second.minutes : 0);
    d->SetBool("canSave", web && !tab.is_private && worker_ != nullptr);
    std::string page = web ? tab.url : reader ? OriginalUrl(tab.url) : std::string();
    d->SetBool("saved", !tab.is_private && !page.empty() && saved_ids_.count(readinglist::ItemIdForUrl(page)));
    return d;
  }

  void SendTabState(const TabInfo& tab) {
    if (host_) host_->SendToWindow(tab.window_id, "readinglist.tab", TabStateDict(tab));
  }
  void SendTabState(int tab_id) {
    if (const TabInfo* t = FindTab(tab_id)) SendTabState(*t);
  }

  FeatureHost* host_ = nullptr;
  std::unique_ptr<db::DbWorker> worker_;
  std::unique_ptr<SyncAccess> sync_access_;
  std::string sync_key_;
  std::function<void()> sync_observer_;
  std::shared_ptr<bool> alive_ = std::make_shared<bool>(true);
  std::set<std::string> saved_ids_;
  std::map<int, TabState> tabs_;
  std::map<int, CefRefPtr<CefFrame>> frames_;
  std::map<std::string, Token> tokens_;
  std::map<std::string, std::string> item_urls_;  // item ID -> URL of items shown in a reader page
  std::map<std::string, int64_t> pending_reader_;  // item ID -> until when (ms)
  std::vector<TabInfo> tab_cache_;
};

}  // namespace

VEYRA_REGISTER_FEATURE(ReadingListFeature);

}  // namespace veyra
