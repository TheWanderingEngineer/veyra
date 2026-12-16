#include "app/features/history/history_feature.h"

#include <chrono>
#include <cmath>
#include <limits>
#include <string>
#include <vector>

#include "app/core/profile_files.h"
#include "app/features/history/core/history_store.h"
#include "app/features/history/core/history_sync_access.h"
#include "app/features/history/core/history_url.h"
#include "app/services/db/recovery.h"
#include "app/services/sitedata/site_storage.h"
#include "include/base/cef_callback.h"
#include "include/base/cef_logging.h"
#include "include/cef_request_context.h"
#include "include/cef_task.h"
#include "include/wrapper/cef_closure_task.h"
#include "include/wrapper/cef_helpers.h"

namespace veyra {

using history::HistoryStore;

namespace {

constexpr char kHistoryPageUrl[] = "veyra://history/";
constexpr char kChangedEvent[] = "history.changed";
// Visit times are ms since the epoch; anything beyond year ~33000 is bogus.
constexpr int64_t kMaxTimeMs = 1'000'000'000'000'000;
constexpr int kMaxDeleteIds = 500;
constexpr int64_t kChangedDelayMs = 250;
constexpr int64_t kMaintenanceIntervalMs = 6 * 3600 * 1000;

void PostDelayedToUi(std::function<void()> task, int64_t delay_ms) {
  CefPostDelayedTask(TID_UI, base::BindOnce([](std::function<void()> t) { t(); }, std::move(task)),
                     delay_ms);
}

class NoopCompletion : public CefCompletionCallback {
 public:
  void OnComplete() override {}
  IMPLEMENT_REFCOUNTING(NoopCompletion);
};

// PRIV-022: a history clear also reaches Chromium's own records of visited
// sites. The certificate warnings the user clicked through (in memory) go now,
// as in Chrome; the hidden host lists (app/core/profile_files.h: HTTP/3
// hints, NEL, HSTS, DIPS, ...) go in full at the next start, whatever the
// range (the dialogs say so). Chromium's per-site visit records in the
// profile Preferences (site and media engagement, ...: sitedata::
// VisitRecordPrefs) go now, also whole: they are lists of visited sites, so
// they belong to History (Chromium 158 files engagement under "site data";
// Veyra keeps them with the history they summarize, and a cookies-only clear
// keeps the history they mirror).
void ClearSiteRecords(FeatureHost* host) {
  if (!host) return;
  const int64_t now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                             std::chrono::system_clock::now().time_since_epoch())
                             .count();
  if (!RequestHostListsClear(ProfileDirOfDataDir(host->DataDir()), now_ms)) {
    LOG(WARNING) << "history: cannot ask for the host lists clear";
  }
  // CEF calls OnComplete without a null check: always pass one.
  if (CefRefPtr<CefRequestContext> context = host->RequestContext()) {
    context->ClearCertificateExceptions(new NoopCompletion());
    for (std::string_view name : sitedata::VisitRecordPrefs()) {
      if (!context->HasPreference(std::string(name))) continue;
      CefString error;
      if (!context->SetPreference(std::string(name), nullptr, error)) {
        LOG(WARNING) << "history: cannot clear " << name << ": " << error.ToString();
      }
    }
  }
}

// ------------------------------------------------------------ argument checks
// Bridge arguments are untrusted: every reader checks type and range and
// reports the first problem (HTTP-like 400).

class Args {
 public:
  explicit Args(CefRefPtr<CefDictionaryValue> args) : args_(std::move(args)) {}

  // Required (or optional with |fallback|) string of at most |max_bytes|.
  bool String(const char* key, size_t max_bytes, std::string* out, const char* fallback = nullptr) {
    if (!args_->HasKey(key)) {
      if (fallback) {
        *out = fallback;
        return true;
      }
      return Fail(std::string(key) + " is required");
    }
    if (args_->GetType(key) != VTYPE_STRING) return Fail(std::string(key) + " must be a string");
    *out = args_->GetString(key).ToString();
    if (out->size() > max_bytes) return Fail(std::string(key) + " is too long");
    return true;
  }

  // Integer number in [min, max]. JSON numbers above 2^31 arrive as doubles.
  bool Int(const char* key, int64_t min, int64_t max, int64_t* out, const int64_t* fallback = nullptr) {
    if (!args_->HasKey(key) || args_->GetType(key) == VTYPE_NULL) {
      if (fallback) {
        *out = *fallback;
        return true;
      }
      return Fail(std::string(key) + " is required");
    }
    int64_t value = 0;
    if (!ToInt(args_->GetValue(key), &value)) return Fail(std::string(key) + " must be an integer");
    if (value < min || value > max) return Fail(std::string(key) + " is out of range");
    *out = value;
    return true;
  }

  bool IntList(const char* key, size_t max_items, std::vector<int64_t>* out) {
    if (args_->GetType(key) != VTYPE_LIST) return Fail(std::string(key) + " must be a list");
    CefRefPtr<CefListValue> list = args_->GetList(key);
    if (list->GetSize() == 0 || list->GetSize() > max_items) {
      return Fail(std::string(key) + " must have 1.." + std::to_string(max_items) + " items");
    }
    for (size_t i = 0; i < list->GetSize(); ++i) {
      int64_t v = 0;
      if (!ToInt(list->GetValue(i), &v) || v < 1) return Fail(std::string(key) + " must hold positive integers");
      out->push_back(v);
    }
    return true;
  }

  const std::string& error() const { return error_; }

 private:
  static bool ToInt(CefRefPtr<CefValue> v, int64_t* out) {
    if (v->GetType() == VTYPE_INT) {
      *out = v->GetInt();
      return true;
    }
    if (v->GetType() == VTYPE_DOUBLE) {
      const double d = v->GetDouble();
      if (!std::isfinite(d) || d != std::floor(d) || std::fabs(d) > 9.0e15) return false;
      *out = static_cast<int64_t>(d);
      return true;
    }
    return false;
  }

  bool Fail(std::string message) {
    if (error_.empty()) error_ = std::move(message);
    return false;
  }

  CefRefPtr<CefDictionaryValue> args_;
  std::string error_;
};

// ------------------------------------------------------------- JSON replies

CefRefPtr<CefDictionaryValue> Ok() {
  CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
  d->SetBool("ok", true);
  return d;
}

}  // namespace

// UI-thread state that posted tasks may touch after the feature is gone.
struct HistoryFeature::Shared {
  FeatureHost* host = nullptr;   // Static singleton (window code); outlives us.
  HistoryFeature* feature = nullptr;  // Valid while |alive|.
  bool alive = false;
  bool change_pending = false;
  // Sync's local-change observer (history_sync_access.h), or empty.
  std::function<void()> sync_observer;
};

namespace {

// Coalesces bursts of writes (navigations, title updates) into one event.
// |from_sync|: sync wrote the change, so sync's own observer is not told.
void NotifyChanged(const std::shared_ptr<HistoryFeature::Shared>& shared, bool from_sync = false) {
  CEF_REQUIRE_UI_THREAD();
  if (shared->alive && !from_sync && shared->sync_observer) shared->sync_observer();
  if (!shared->alive || shared->change_pending) return;
  shared->change_pending = true;
  PostDelayedToUi(
      [shared] {
        shared->change_pending = false;
        if (shared->alive && shared->host) shared->host->Broadcast(kChangedEvent, CefDictionaryValue::Create());
      },
      kChangedDelayMs);
}

}  // namespace

// Sync's view of this profile's history (history_sync_access.h).
class HistoryFeature::SyncAccess : public history::HistorySyncAccess {
 public:
  SyncAccess(HistoryFeature* feature, std::shared_ptr<Shared> shared) : feature_(feature), shared_(std::move(shared)) {}
  void PostDb(std::function<void(db::Database*)> task) override {
    db::DbWorker* worker = feature_->worker_.get();
    if (!worker) {
      task(nullptr);
      return;
    }
    worker->Post([worker, task = std::move(task)](db::Database& db) { task(worker->healthy() ? &db : nullptr); });
  }
  void ChangedFromSync() override { NotifyChanged(shared_, /*from_sync=*/true); }
  void ChangedLocally() override { NotifyChanged(shared_, /*from_sync=*/false); }
  void SetLocalChangeObserver(std::function<void()> observer) override { shared_->sync_observer = std::move(observer); }

 private:
  HistoryFeature* feature_;
  std::shared_ptr<Shared> shared_;
};

HistoryFeature::HistoryFeature() : shared_(std::make_shared<Shared>()) {}

HistoryFeature::~HistoryFeature() { Shutdown(); }

void HistoryFeature::Start(FeatureHost& host) {
  shared_->host = &host;
  shared_->feature = this;
  shared_->alive = true;
  const std::string dir = host.DataDir();
  // Without a profile folder (should not happen) history stays in memory.
  const std::string path = dir.empty() ? ":memory:" : dir + "/history.db";
  db_path_ = path;
  worker_ = std::make_unique<db::DbWorker>(path, HistoryStore::Migrations(), [](const std::string& error) {
    LOG(ERROR) << "History database unavailable: " << error;
  });
  if (!dir.empty()) {
    sync_access_ = std::make_unique<SyncAccess>(this, shared_);
    sync_key_ = dir;
    history::HistorySyncAccessRegistry()[sync_key_] = sync_access_.get();
  }
  PruneNow();
}

void HistoryFeature::Shutdown() {
  if (!worker_) return;
  if (sync_access_) {
    auto& registry = history::HistorySyncAccessRegistry();
    auto it = registry.find(sync_key_);
    if (it != registry.end() && it->second == sync_access_.get()) registry.erase(it);
    shared_->sync_observer = nullptr;
  }
  shared_->alive = false;
  shared_->feature = nullptr;
  worker_->Shutdown();  // Runs every queued write first.
  worker_.reset();
  store_.reset();
}

void HistoryFeature::Post(std::function<void(HistoryStore&)> task) {
  if (!worker_) return;
  worker_->Post([this, task = std::move(task)](db::Database& db) {
    // The worker is joined before |this| goes away, so |this| is valid here.
    if (!store_) store_ = std::make_unique<HistoryStore>(db);
    task(*store_);
  });
}

// Retention pruning (HIS-004) and frecency refresh, at start and every 6 h.
void HistoryFeature::PruneNow() {
  std::shared_ptr<Shared> shared = shared_;
  // An unreadable database stays unreadable until a restart (REL-005): no
  // more maintenance, and no error logged every 6 hours (PERF-040).
  if (worker_ && worker_->failed()) return;
  Post([shared](HistoryStore& store) {
    const int64_t before = store.VisitCount();
    if (!store.PruneExpired()) LOG(ERROR) << "History retention pruning failed";
    store.RefreshFrecency();
    if (store.VisitCount() != before) PostToUi([shared] { NotifyChanged(shared); });
  });
  PostDelayedToUi(
      [shared] {
        if (shared->alive && shared->feature) shared->feature->PruneNow();
      },
      kMaintenanceIntervalMs);
}

// ------------------------------------------------------------------ events

void HistoryFeature::OnTabNavigated(const TabInfo& info, NavigationKind kind) {
  if (info.is_private) return;  // Private windows are never recorded (INC-001).
  if (info.ghost) return;       // Nor ghost tabs (TAB-017).
  if (kind == NavigationKind::kReload || !history::ShouldRecordUrl(info.url)) return;
  history::Transition transition = history::Transition::kOther;
  switch (kind) {
    case NavigationKind::kTyped: transition = history::Transition::kTyped; break;
    case NavigationKind::kLink: transition = history::Transition::kLink; break;
    case NavigationKind::kBackForward: transition = history::Transition::kBackForward; break;
    default: break;
  }
  const int64_t now = HistoryStore::SystemNowMs();
  std::shared_ptr<Shared> shared = shared_;
  Post([shared, url = info.url, transition, now](HistoryStore& store) {
    if (store.RecordVisit(url, transition, now) == HistoryStore::RecordResult::kRecorded) {
      PostToUi([shared] { NotifyChanged(shared); });
    }
  });
}

void HistoryFeature::OnTabTitleChanged(const TabInfo& info) {
  if (info.is_private) return;  // Private windows are never recorded (INC-001).
  if (info.ghost) return;       // Nor ghost tabs (TAB-017).
  if (info.title.empty() || !history::ShouldRecordUrl(info.url)) return;
  if (history::IsLiveTitle(info.url, info.title)) return;  // A running timer's countdown (WRK-006).
  std::shared_ptr<Shared> shared = shared_;
  Post([shared, url = info.url, title = info.title](HistoryStore& store) {
    if (store.SetTitle(url, title)) PostToUi([shared] { NotifyChanged(shared); });
  });
}

// History page in a new foreground tab: Ctrl+H, or Cmd+Y on macOS (where
// Cmd+H hides the app), like Chrome (KEY-001).
std::vector<commands::CommandSpec> HistoryFeature::Commands() const {
  return {{.id = "history.open",
           .title = "History",
           .category = "Pages",
           .keywords = "visited pages recent",
           .win_keys = {"Ctrl+H"},
           .mac_keys = {"Cmd+Y"}}};
}

bool HistoryFeature::RunCommand(std::string_view id, const TabInfo& active) {
  if (id != "history.open") return false;
  if (shared_->host) {
    shared_->host->OpenUrl(kHistoryPageUrl, OpenDisposition::kForegroundTab, active.tab_id);
  }
  return true;
}

// ----------------------------------------------------------------- bridge

bool HistoryFeature::AllowCommandFromPage(std::string_view page_host, std::string_view cmd) const {
  if (page_host == "newtab") return cmd == "history.topSites";
  // Command palette (KEY-003/KEY-004 "#"): search only.
  if (page_host == "palette") return cmd == "history.search";
  if (page_host == "history") {
    return cmd == "history.search" || cmd == "history.delete" || cmd == "history.deleteVisits" ||
           cmd == "history.deleteRange" || cmd == "history.deleteHost" || cmd == "history.clearAll" ||
           cmd == "history.getSettings" || cmd == "history.addExcludedHost" ||
           cmd == "history.removeExcludedHost";
  }
  if (page_host == "settings") {
    return cmd == "history.getSettings" || cmd == "history.setRetention" ||
           cmd == "history.addExcludedHost" || cmd == "history.removeExcludedHost" ||
           cmd == "history.deleteRange" || cmd == "history.clearAll";
  }
  return false;
}

void HistoryFeature::HandleCommand(const BridgeRequest& request, BridgeCallback callback) {
  CEF_REQUIRE_UI_THREAD();
  const std::string& cmd = request.cmd;
  Args args(request.args);
  std::shared_ptr<Shared> shared = shared_;
  auto bad_args = [&] { ReplyError(callback, 400, args.error()); };

  // Runs a write on the database thread, replies {ok:true} (or 500) and
  // announces history.changed.
  // |erases|: the user deleted history, so the local backups (REL-003) that
  // still hold it are deleted too; the next daily backup starts fresh.
  auto write = [&](std::function<bool(HistoryStore&)> op, bool erases = false) {
    Post([shared, callback, op = std::move(op), erases, path = db_path_](HistoryStore& store) {
      const bool ok = op(store);
      if (ok && erases && path != ":memory:") db::DeleteBackups(path);
      PostToUi([shared, callback, ok] {
        if (!ok) {
          ReplyError(callback, 500, "storage error");
          return;
        }
        ReplyDictionary(callback, Ok());
        NotifyChanged(shared);
      });
    });
  };

  if (!worker_) {
    ReplyError(callback, 500, "history unavailable");
    return;
  }
  // REL-004: a database that could not be opened answers "unavailable"
  // instead of empty results that look like an empty history. Address-bar
  // suggestions just come back empty (no error in the omnibox).
  if (worker_->failed() && cmd != "history.suggest") {
    ReplyError(callback, 503, "history is unavailable");
    return;
  }

  if (cmd == "history.suggest") {
    std::string text;
    int64_t limit = 0;
    const int64_t default_limit = 8;
    if (!args.String("text", history::kMaxQueryBytes, &text) || !args.Int("limit", 1, 20, &limit, &default_limit)) {
      return bad_args();
    }
    Post([callback, text, limit](HistoryStore& store) {
      auto result = std::make_shared<history::SuggestResult>(store.Suggest(text, static_cast<int>(limit)));
      PostToUi([callback, result] {
        CefRefPtr<CefListValue> items = CefListValue::Create();
        for (size_t i = 0; i < result->items.size(); ++i) {
          const history::UrlRow& row = result->items[i];
          CefRefPtr<CefDictionaryValue> item = CefDictionaryValue::Create();
          item->SetString("url", row.url);
          item->SetString("title", row.title);
          item->SetInt("visitCount", row.visit_count);
          item->SetInt("typedCount", row.typed_count);
          item->SetDouble("lastVisit", static_cast<double>(row.last_visit));
          items->SetDictionary(i, item);
        }
        CefRefPtr<CefDictionaryValue> out = CefDictionaryValue::Create();
        out->SetList("items", items);
        if (result->inline_completion.empty()) {
          out->SetNull("inline");
        } else {
          CefRefPtr<CefDictionaryValue> inl = CefDictionaryValue::Create();
          inl->SetString("completion", result->inline_completion);
          inl->SetString("url", result->inline_url);
          out->SetDictionary("inline", inl);
        }
        ReplyDictionary(callback, out);
      });
    });
    return;
  }

  if (cmd == "history.search") {
    std::string query;
    int64_t before = -1, before_id = 0, limit = 0;
    const int64_t none = -1, zero = 0, default_limit = 100;
    if (!args.String("query", history::kMaxQueryBytes, &query, "") ||
        !args.Int("before", 0, kMaxTimeMs, &before, &none) ||
        !args.Int("beforeId", 0, std::numeric_limits<int64_t>::max() / 2, &before_id, &zero) ||
        !args.Int("limit", 1, 200, &limit, &default_limit)) {
      return bad_args();
    }
    Post([callback, query, before, before_id, limit](HistoryStore& store) {
      auto page = std::make_shared<history::SearchPage>(
          store.Search(query, before, before_id, static_cast<int>(limit)));
      PostToUi([callback, page] {
        CefRefPtr<CefListValue> items = CefListValue::Create();
        for (size_t i = 0; i < page->items.size(); ++i) {
          const history::VisitRow& row = page->items[i];
          CefRefPtr<CefDictionaryValue> item = CefDictionaryValue::Create();
          item->SetDouble("id", static_cast<double>(row.id));
          item->SetString("url", row.url);
          item->SetString("title", row.title);
          item->SetDouble("time", static_cast<double>(row.time));
          items->SetDictionary(i, item);
        }
        CefRefPtr<CefDictionaryValue> out = CefDictionaryValue::Create();
        out->SetList("items", items);
        if (page->has_more && !page->items.empty()) {
          CefRefPtr<CefDictionaryValue> next = CefDictionaryValue::Create();
          next->SetDouble("before", static_cast<double>(page->items.back().time));
          next->SetDouble("beforeId", static_cast<double>(page->items.back().id));
          out->SetDictionary("next", next);
        } else {
          out->SetNull("next");
        }
        ReplyDictionary(callback, out);
      });
    });
    return;
  }

  if (cmd == "history.topSites") {
    int64_t limit = 0;
    if (!args.Int("limit", 1, 24, &limit)) return bad_args();
    Post([callback, limit](HistoryStore& store) {
      auto sites = std::make_shared<std::vector<history::TopSite>>(store.TopSites(static_cast<int>(limit)));
      PostToUi([callback, sites] {
        CefRefPtr<CefListValue> items = CefListValue::Create();
        for (size_t i = 0; i < sites->size(); ++i) {
          CefRefPtr<CefDictionaryValue> item = CefDictionaryValue::Create();
          item->SetString("url", (*sites)[i].url);
          item->SetString("title", (*sites)[i].title);
          item->SetInt("visitCount", (*sites)[i].visit_count);
          items->SetDictionary(i, item);
        }
        CefRefPtr<CefDictionaryValue> out = CefDictionaryValue::Create();
        out->SetList("items", items);
        ReplyDictionary(callback, out);
      });
    });
    return;
  }

  if (cmd == "history.delete") {
    std::string url;
    if (!args.String("url", history::kMaxUrlBytes, &url)) return bad_args();
    if (url.empty()) {
      ReplyError(callback, 400, "url is empty");
      return;
    }
    write([url](HistoryStore& store) { return store.DeleteUrl(url); }, true);
    return;
  }

  if (cmd == "history.deleteVisits") {
    std::vector<int64_t> ids;
    if (!args.IntList("ids", kMaxDeleteIds, &ids)) return bad_args();
    write([ids](HistoryStore& store) { return store.DeleteVisits(ids); }, true);
    return;
  }

  if (cmd == "history.deleteRange") {
    int64_t from = 0, to = 0;
    if (!args.Int("from", 0, kMaxTimeMs, &from) || !args.Int("to", 0, kMaxTimeMs, &to)) return bad_args();
    if (from > to) {
      ReplyError(callback, 400, "from must not be after to");
      return;
    }
    // hostLists: the time-range dialogs (not "Remove day") also clear the
    // host lists (ClearSiteRecords).
    const cef_value_type_t lists = request.args->GetType("hostLists");
    if (lists != VTYPE_INVALID && lists != VTYPE_NULL && lists != VTYPE_BOOL) {
      ReplyError(callback, 400, "hostLists must be a boolean");
      return;
    }
    if (lists == VTYPE_BOOL && request.args->GetBool("hostLists")) ClearSiteRecords(shared->host);
    write([from, to](HistoryStore& store) { return store.DeleteRange(from, to); }, true);
    return;
  }

  if (cmd == "history.deleteHost" || cmd == "history.addExcludedHost" || cmd == "history.removeExcludedHost") {
    std::string raw;
    if (!args.String("host", history::kMaxUrlBytes, &raw)) return bad_args();
    const std::string host = history::NormalizeHostInput(raw);
    if (host.empty()) {
      ReplyError(callback, 400, "host is not valid");
      return;
    }
    if (cmd == "history.deleteHost") {
      write([host](HistoryStore& store) { return store.DeleteHost(host); }, true);
    } else if (cmd == "history.addExcludedHost") {
      write([host](HistoryStore& store) { return store.AddExcludedHost(host); });
    } else {
      write([host](HistoryStore& store) { return store.RemoveExcludedHost(host); });
    }
    return;
  }

  if (cmd == "history.clearAll") {
    ClearSiteRecords(shared->host);
    write([](HistoryStore& store) { return store.ClearAll(); }, true);
    return;
  }

  if (cmd == "history.setRetention") {
    int64_t days = 0;
    if (!args.Int("days", 0, history::kMaxRetentionDays, &days)) return bad_args();
    write([days](HistoryStore& store) {
      return store.SetRetentionDays(static_cast<int>(days)) && store.PruneExpired();
    });
    return;
  }

  if (cmd == "history.getSettings") {
    Post([callback](HistoryStore& store) {
      const int days = store.RetentionDays();
      auto hosts = std::make_shared<std::vector<std::string>>(store.ExcludedHosts());
      PostToUi([callback, days, hosts] {
        CefRefPtr<CefListValue> list = CefListValue::Create();
        for (size_t i = 0; i < hosts->size(); ++i) list->SetString(i, (*hosts)[i]);
        CefRefPtr<CefDictionaryValue> out = CefDictionaryValue::Create();
        out->SetInt("retentionDays", days);
        out->SetList("excludedHosts", list);
        ReplyDictionary(callback, out);
      });
    });
    return;
  }

  ReplyError(callback, 404, "unknown command");
}

VEYRA_REGISTER_FEATURE(HistoryFeature);

}  // namespace veyra
