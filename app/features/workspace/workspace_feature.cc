// "workspace" feature (WRK-001..006; docs/bridge/workspace.md): the documents behind the workspace tab pages
// (veyra://kanban/, canvas, mindmap, dashboard, pomodoro; one document per tab, veyra://<kind>/?id=<id>), the
// sidebar's "new" menu (its order and hidden items: pref appearance.workspaceMenu), the palette's "New …" commands
// and two things a page cannot do well itself:
//  - stay awake: a page with a save in flight or a running timer says so (workspace.busy / workspace.alarm) and
//    is not put to sleep meanwhile (Feature::KeepTabAwake, MEM-001/002);
//  - keep time in the background: Chromium throttles a hidden page's timers (down to one wake-up a minute), so the
//    Pomodoro page asks the browser for its alarm and its once-a-second tick (workspace.alarm), which arrive as
//    events on the page's subscription however long it has been hidden.
//
// Storage: <profile>/Veyra/workspace.db (core/workspace_store.h) on a DbWorker (REL-002/004/005/009: health,
// recovery and the daily verified backup come with every *.db of the profile, app/features/reliability). Deleted
// documents stay 30 days ("recently deleted", workspace.restore), then the purge at start and once a day removes
// them. Nothing about documents (titles, data) is logged.
//
// Private windows: the pages work there too; documents are the user's own content (like bookmarks), kept in the
// profile, and never recorded in history from a private window (the history feature's rule).

#include <algorithm>
#include <chrono>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "app/core/internal_pages.h"
#include "app/features/feature.h"
#include "app/features/workspace/core/workspace_menu.h"
#include "app/features/workspace/core/workspace_store.h"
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

using workspace::Doc;
using workspace::DocMeta;
using workspace::Kind;
using workspace::WorkspaceStore;

constexpr int64_t kDayMs = 24LL * 60 * 60 * 1000;
constexpr int64_t kTickMs = 1000;
// An alarm further away than this is refused (a Pomodoro session is at most a few hours).
constexpr int64_t kMaxAlarmAheadMs = kDayMs;

int64_t NowMs() {
  using namespace std::chrono;
  return duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
}

void Later(std::function<void()> fn, int64_t delay_ms) {
  CefPostDelayedTask(TID_UI, base::BindOnce([](std::function<void()> f) { f(); }, std::move(fn)),
                     std::max<int64_t>(0, delay_ms));
}

std::string StringArg(const CefRefPtr<CefDictionaryValue>& args, const char* key, size_t max_bytes = 4096) {
  if (args->GetType(key) != VTYPE_STRING) return {};
  std::string v = args->GetString(key).ToString();
  if (v.size() > max_bytes) v.clear();
  return v;
}

// JSON numbers arrive as INT when they fit, else DOUBLE.
std::optional<int64_t> NumberArg(const CefRefPtr<CefDictionaryValue>& args, const char* key) {
  if (args->GetType(key) == VTYPE_INT) return args->GetInt(key);
  if (args->GetType(key) == VTYPE_DOUBLE) {
    const double d = args->GetDouble(key);
    if (d >= -9.0e15 && d <= 9.0e15) return static_cast<int64_t>(d);
  }
  return std::nullopt;
}

bool BoolArg(const CefRefPtr<CefDictionaryValue>& args, const char* key) {
  return args->GetType(key) == VTYPE_BOOL && args->GetBool(key);
}

// The page instance id (workspace.save "instance"): [0-9a-z]{1,32}, else "".
std::string InstanceArg(const CefRefPtr<CefDictionaryValue>& args) {
  std::string v = StringArg(args, "instance", 32);
  for (char c : v) {
    if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z'))) return {};
  }
  return v;
}

// |args|' "data" as JSON text: "" if absent, nullopt if it is not an object or too large.
std::optional<std::string> DataArg(const CefRefPtr<CefDictionaryValue>& args, bool* present) {
  *present = args->HasKey("data");
  if (!*present) return std::string();
  if (args->GetType("data") != VTYPE_DICTIONARY) return std::nullopt;
  CefRefPtr<CefValue> v = CefValue::Create();
  v->SetDictionary(args->GetDictionary("data")->Copy(false));
  std::string json = CefWriteJSON(v, JSON_WRITER_DEFAULT).ToString();
  if (json.empty() || json.size() > workspace::kMaxDataBytes) return std::nullopt;
  return json;
}

class WorkspaceFeature : public Feature {
 public:
  std::string_view name() const override { return "workspace"; }

  void Start(FeatureHost& host) override {
    host_ = &host;
    host.Prefs().Register(workspace::kMenuPref, prefs::Value(workspace::DefaultMenuPref()));
    const std::string dir = host.DataDir();
    if (dir.empty()) {
      LOG(ERROR) << "workspace: no data folder; workspace documents are unavailable";
      return;
    }
    worker_ = std::make_unique<db::DbWorker>(dir + "/workspace.db", WorkspaceStore::Migrations(),
                                             [](const std::string& error) { LOG(ERROR) << "workspace: " << error; });
    Purge();
  }

  void Shutdown() override {
    *alive_ = false;
    if (worker_) {
      worker_->Shutdown();
      worker_.reset();
    }
    busy_.clear();
    alarms_.clear();
    host_ = nullptr;
  }

  // ------------------------------------------------------------------ Tabs

  void OnTabNavigated(const TabInfo& info, NavigationKind) override { Forget(info.tab_id); }
  void OnTabClosed(const TabInfo& info, bool) override { Forget(info.tab_id); }

  bool KeepTabAwake(const TabInfo& tab) const override {
    return busy_.contains(tab.tab_id) || alarms_.contains(tab.tab_id);
  }

  // ------------------------------------------------------------------ Commands (palette, shortcuts)

  std::vector<commands::CommandSpec> Commands() const override {
    return {
        {.id = "workspace.newKanban", .title = "New Kanban board", .category = "Workspace",
         .keywords = "kanban board tasks cards todo columns trello"},
        {.id = "workspace.newCanvas", .title = "New canvas", .category = "Workspace",
         .keywords = "canvas whiteboard draw sketch board"},
        {.id = "workspace.newMindmap", .title = "New mind map", .category = "Workspace",
         .keywords = "mind map mindmap ideas brainstorm tree"},
        {.id = "workspace.newDashboard", .title = "New dashboard", .category = "Workspace",
         .keywords = "dashboard widgets overview"},
        {.id = "workspace.newPomodoro", .title = "New Pomodoro timer", .category = "Workspace",
         .keywords = "pomodoro focus timer tomato work break"},
    };
  }

  bool RunCommand(std::string_view id, const TabInfo& active) override {
    static constexpr std::pair<std::string_view, Kind> kIds[] = {
        {"workspace.newKanban", Kind::kKanban},       {"workspace.newCanvas", Kind::kCanvas},
        {"workspace.newMindmap", Kind::kMindmap},     {"workspace.newDashboard", Kind::kDashboard},
        {"workspace.newPomodoro", Kind::kPomodoro},
    };
    for (const auto& [cmd, kind] : kIds) {
      if (id == cmd) {
        Open(kind, active.tab_id, /*background=*/false, nullptr);
        return true;
      }
    }
    return false;
  }

  // ------------------------------------------------------------------ Bridge

  bool AllowCommandFromPage(std::string_view page_host, std::string_view cmd) const override {
    if (!IsWorkspaceHost(page_host)) return false;
    return cmd == "workspace.open" || cmd == "workspace.create" || cmd == "workspace.get" ||
           cmd == "workspace.save" || cmd == "workspace.list" || cmd == "workspace.delete" ||
           cmd == "workspace.restore" || cmd == "workspace.duplicate" || cmd == "workspace.busy" ||
           cmd == "workspace.alarm";
  }

  void HandleCommand(const BridgeRequest& request, BridgeCallback callback) override {
    CEF_REQUIRE_UI_THREAD();
    const std::string& cmd = request.cmd;
    const CefRefPtr<CefDictionaryValue>& args = request.args;

    // The sidebar's menu settings (veyra://ui/ only: pages never get here, AllowCommandFromPage).
    if (cmd == "workspace.menu") return ReplyMenu(callback);
    if (cmd == "workspace.setMenu") {
      if (args->GetType("items") != VTYPE_STRING) return ReplyError(callback, 400, "bad items");
      host_->Prefs().Set(workspace::kMenuPref, prefs::Value(workspace::NormalizeMenuPref(StringArg(args, "items", 512))));
      return ReplyMenu(callback);
    }
    if (cmd == "workspace.busy") {
      if (!request.tab_id) return ReplyError(callback, 400, "pages only");
      if (BoolArg(args, "busy")) {
        busy_.insert(request.tab_id);
      } else {
        busy_.erase(request.tab_id);
      }
      return ReplyOk(callback);
    }
    if (cmd == "workspace.alarm") return SetAlarm(request, callback);

    if (!worker_) return ReplyError(callback, 500, "workspace storage unavailable");

    if (cmd == "workspace.open" || cmd == "workspace.create") {
      const std::optional<Kind> kind = workspace::ParseKind(StringArg(args, "kind", 16));
      if (!kind) return ReplyError(callback, 400, "bad kind");
      if (cmd == "workspace.open") {
        // From the sidebar: next to its window's active tab; from a page: next to the page.
        int tab_id = request.tab_id;
        if (!tab_id && host_) {
          for (const TabInfo& t : host_->AllTabs()) {
            if (t.window_id == request.window_id && t.active) tab_id = t.tab_id;
          }
        }
        return Open(*kind, tab_id, BoolArg(args, "background"), callback);
      }
      bool has_data = false;
      const std::optional<std::string> data = DataArg(args, &has_data);
      if (!data) return ReplyError(callback, 400, "data must be an object of at most 8 MiB");
      const std::string title = StringArg(args, "title", 2048);
      const std::string id = workspace::NewDocId();
      const int64_t now = NowMs();
      return Run(callback, [id, kind = *kind, title, data = *data, now](WorkspaceStore& store, Reply& reply) {
        const std::optional<DocMeta> m = store.Create(id, kind, title, data, now);
        if (!m) return reply.Error(500, "storage error");
        reply.Json(workspace::MetaJson(*m));
      });
    }

    const std::string id = StringArg(args, "id", 64);
    if ((cmd == "workspace.get" || cmd == "workspace.save" || cmd == "workspace.delete" ||
         cmd == "workspace.restore" || cmd == "workspace.duplicate") &&
        !workspace::IsDocId(id)) {
      return ReplyError(callback, 400, "bad id");
    }
    const std::string by = InstanceArg(args);
    const int64_t now = NowMs();

    if (cmd == "workspace.get") {
      return Run(callback, [id](WorkspaceStore& store, Reply& reply) {
        if (std::optional<Doc> d = store.Get(id)) return reply.Json(workspace::DocJson(*d));
        // "deleted": in "recently deleted", so the page offers Restore.
        const std::optional<DocMeta> gone = store.GetMeta(id, /*include_deleted=*/true);
        reply.Error(404, gone ? "deleted" : "unknown id");
      });
    }
    if (cmd == "workspace.save") {
      const std::optional<int64_t> rev = NumberArg(args, "rev");
      if (!rev) return ReplyError(callback, 400, "bad rev");
      bool has_data = false;
      const std::optional<std::string> data = DataArg(args, &has_data);
      if (!data) return ReplyError(callback, 400, "data must be an object of at most 8 MiB");
      const bool has_title = args->GetType("title") == VTYPE_STRING;
      const std::string title = StringArg(args, "title", 2048);
      if (has_title && workspace::CleanTitle(title).empty()) return ReplyError(callback, 400, "bad title");
      return Run(callback, [id, base = *rev, has_data, data = *data, has_title, title, now, by](
                               WorkspaceStore& store, Reply& reply) {
        const workspace::SaveResult r =
            store.Save(id, base, has_data ? &data : nullptr, has_title ? &title : nullptr, now);
        switch (r.status) {
          case workspace::SaveStatus::kOk: {
            reply.Json("{\"rev\":" + std::to_string(r.rev) + "}");
            if (std::optional<DocMeta> m = store.GetMeta(id)) reply.Changed(*m, by);
            return;
          }
          case workspace::SaveStatus::kNotFound: return reply.Error(404, "unknown id");
          case workspace::SaveStatus::kConflict: return reply.Error(409, std::to_string(r.rev));
          case workspace::SaveStatus::kError: return reply.Error(500, "storage error");
        }
      });
    }
    if (cmd == "workspace.list") {
      std::optional<Kind> kind;
      if (args->HasKey("kind")) {
        kind = workspace::ParseKind(StringArg(args, "kind", 16));
        if (!kind) return ReplyError(callback, 400, "bad kind");
      }
      // WRK-007: {deleted: true} lists "recently deleted" instead (newest deleted first, with deletedMs).
      const bool deleted = BoolArg(args, "deleted");
      return Run(callback, [kind, deleted, now](WorkspaceStore& store, Reply& reply) {
        std::string json = "{\"docs\":[";
        bool first = true;
        std::vector<DocMeta> docs = deleted ? store.ListDeleted(now) : store.List(kind);
        if (deleted && kind) std::erase_if(docs, [&](const DocMeta& m) { return m.kind != *kind; });
        for (const DocMeta& m : docs) {
          if (!first) json += ',';
          first = false;
          json += workspace::MetaJson(m);
        }
        reply.Json(json + "]}");
      });
    }
    if (cmd == "workspace.delete") {
      return Run(callback, [id, now, by](WorkspaceStore& store, Reply& reply) {
        if (!store.Delete(id, now)) return reply.Error(404, "unknown id");
        reply.Json("{\"ok\":true}");
        if (std::optional<DocMeta> m = store.GetMeta(id, true)) reply.Changed(*m, by);
      });
    }
    if (cmd == "workspace.restore") {
      return Run(callback, [id, now, by](WorkspaceStore& store, Reply& reply) {
        if (!store.Restore(id, now)) return reply.Error(404, "unknown id");
        reply.Json("{\"ok\":true}");
        if (std::optional<DocMeta> m = store.GetMeta(id)) reply.Changed(*m, by);
      });
    }
    if (cmd == "workspace.openDoc") {
      // WRK-007, the sidebar menu's Recent and Recently deleted lists: brings an existing document to the front,
      // its tab if one is open, else a new tab next to the window's active tab ({restore: true} first takes it out
      // of "recently deleted").
      if (!workspace::IsDocId(id)) return ReplyError(callback, 400, "bad id");
      if (!host_) return ReplyError(callback, 500, "not available");
      int tab_id = 0;
      for (const TabInfo& t : host_->AllTabs()) {
        if (t.window_id == request.window_id && t.active) tab_id = t.tab_id;
      }
      return OpenDoc(id, BoolArg(args, "restore"), tab_id, by, callback);
    }
    if (cmd == "workspace.duplicate") {
      const std::string new_id = workspace::NewDocId();
      return Run(callback, [id, new_id, now](WorkspaceStore& store, Reply& reply) {
        const std::optional<DocMeta> m = store.Duplicate(id, new_id, now);
        if (!m) return reply.Error(404, "unknown id");
        reply.Json(workspace::MetaJson(*m));
      });
    }
    ReplyError(callback, 404, "unknown command");
  }

 private:
  // What a storage task answers (collected on the DB thread, sent from the UI thread).
  struct Reply {
    int code = 0;  // 0: Json is the answer.
    std::string text;
    std::optional<DocMeta> changed;
    std::string by;
    void Json(std::string json) { text = std::move(json); }
    void Error(int c, std::string message) {
      code = c;
      text = std::move(message);
    }
    void Changed(const DocMeta& m, const std::string& instance) {
      changed = m;
      by = instance;
    }
  };
  using Task = std::function<void(WorkspaceStore&, Reply&)>;

  // Runs |task| on the DB thread, then replies (and sends workspace.changed) on the UI thread.
  void Run(BridgeCallback callback, Task task) {
    db::DbWorker* worker = worker_.get();
    std::weak_ptr<bool> alive = alive_;
    WorkspaceFeature* self = this;
    worker->Post([worker, callback, task = std::move(task), alive, self](db::Database& db) {
      auto reply = std::make_shared<Reply>();
      if (!worker->healthy()) {
        reply->Error(500, "workspace storage unavailable");
      } else {
        WorkspaceStore store(db);
        task(store, *reply);
      }
      PostToUi([callback, reply, alive, self] {
        if (reply->code) {
          ReplyError(callback, reply->code, reply->text);
        } else {
          callback->Success(reply->text);
        }
        const std::shared_ptr<bool> live = alive.lock();
        if (live && *live && reply->changed) self->NotifyChanged(*reply->changed, reply->by);
      });
    });
  }

  void NotifyChanged(const DocMeta& m, const std::string& by) {
    if (!host_) return;
    CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
    d->SetString("id", m.id);
    d->SetDouble("rev", static_cast<double>(m.rev));
    d->SetString("kind", std::string(workspace::KindName(m.kind)));
    d->SetString("by", by);
    d->SetBool("deleted", m.deleted_ms != 0);
    host_->Broadcast("workspace.changed", d);
  }

  // A new document of |kind| in a new tab next to |tab_id| (0: the profile's active window).
  void Open(Kind kind, int tab_id, bool background, BridgeCallback callback) {
    if (!worker_) {
      if (callback) ReplyError(callback, 500, "workspace storage unavailable");
      return;
    }
    const std::string id = workspace::NewDocId();
    const int64_t now = NowMs();
    db::DbWorker* worker = worker_.get();
    std::weak_ptr<bool> alive = alive_;
    WorkspaceFeature* self = this;
    worker->Post([worker, id, kind, now, alive, self, tab_id, background, callback](db::Database& db) {
      std::optional<DocMeta> m;
      if (worker->healthy()) {
        WorkspaceStore store(db);
        m = store.Create(id, kind, "", "{}", now);
      }
      const bool ok = m.has_value();
      PostToUi([ok, id, kind, alive, self, tab_id, background, callback] {
        const std::shared_ptr<bool> live = alive.lock();
        if (!ok) {
          if (callback) ReplyError(callback, 500, "storage error");
          return;
        }
        if (live && *live && self->host_) {
          self->host_->OpenUrl(workspace::DocUrl(kind, id),
                               background ? OpenDisposition::kBackgroundTab : OpenDisposition::kForegroundTab,
                               tab_id);
        }
        if (callback) callback->Success("{\"id\":\"" + id + "\"}");
      });
    });
  }

  // workspace.openDoc: |id| (restored first if |restore|) in its open tab or a new one next to |tab_id|.
  void OpenDoc(const std::string& id, bool restore, int tab_id, const std::string& by, BridgeCallback callback) {
    db::DbWorker* worker = worker_.get();
    std::weak_ptr<bool> alive = alive_;
    WorkspaceFeature* self = this;
    const int64_t now = NowMs();
    worker->Post([worker, id, restore, now, alive, self, tab_id, by, callback](db::Database& db) {
      std::optional<DocMeta> m;
      bool restored = false;
      if (worker->healthy()) {
        WorkspaceStore store(db);
        const std::optional<DocMeta> before = store.GetMeta(id, /*include_deleted=*/true);
        if (restore && before && before->deleted_ms != 0) restored = store.Restore(id, now);
        m = store.GetMeta(id);  // Live only.
      }
      PostToUi([m, restored, alive, self, tab_id, by, callback] {
        if (!m) return ReplyError(callback, 404, "unknown id");
        const std::shared_ptr<bool> live = alive.lock();
        if (!live || !*live || !self->host_) return ReplyError(callback, 500, "not available");
        if (restored) self->NotifyChanged(*m, by);
        const std::string url = workspace::DocUrl(m->kind, m->id);
        for (const TabInfo& t : self->host_->AllTabs()) {
          if (t.is_private || t.url != url) continue;
          self->host_->ActivateTab(t.tab_id);
          return callback->Success("{\"tab\":\"existing\"}");
        }
        self->host_->OpenUrl(url, OpenDisposition::kForegroundTab, tab_id);
        callback->Success("{\"tab\":\"new\"}");
      });
    });
  }

  void ReplyMenu(BridgeCallback callback) {
    CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
    d->SetString("items", workspace::NormalizeMenuPref(host_->Prefs().GetString(workspace::kMenuPref)));
    ReplyDictionary(callback, d);
  }

  // ---- Timers (WRK-006): one alarm per page, and its once-a-second tick.
  struct Alarm {
    int64_t at = 0;
    bool tick = false;
    int generation = 0;
  };

  void SetAlarm(const BridgeRequest& request, BridgeCallback callback) {
    if (!request.tab_id) return ReplyError(callback, 400, "pages only");
    const std::optional<int64_t> at = NumberArg(request.args, "at");
    if (!at) return ReplyError(callback, 400, "bad at");
    const int tab_id = request.tab_id;
    if (*at <= 0) {
      alarms_.erase(tab_id);
      return ReplyOk(callback);
    }
    const int64_t now = NowMs();
    if (*at > now + kMaxAlarmAheadMs) return ReplyError(callback, 400, "too far ahead");
    Alarm& a = alarms_[tab_id];
    a.at = *at;
    a.tick = BoolArg(request.args, "tick");
    const int generation = ++a.generation;
    ScheduleAlarm(tab_id, generation, *at - now);
    if (a.tick) StartTicks();
    ReplyOk(callback);
  }

  void ScheduleAlarm(int tab_id, int generation, int64_t delay_ms) {
    std::weak_ptr<bool> alive = alive_;
    Later([alive, this, tab_id, generation] {
          const std::shared_ptr<bool> live = alive.lock();
          if (live && *live) FireAlarm(tab_id, generation);
        },
          delay_ms);
  }

  void FireAlarm(int tab_id, int generation) {
    auto it = alarms_.find(tab_id);
    if (it == alarms_.end() || it->second.generation != generation || !host_) return;
    const int64_t now = NowMs();
    // A task can run a little early (timer slack) or the wall clock moved: wait for the rest.
    if (now + 20 < it->second.at) return ScheduleAlarm(tab_id, generation, it->second.at - now);
    const int64_t at = it->second.at;
    alarms_.erase(it);
    CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
    d->SetDouble("at", static_cast<double>(at));
    d->SetDouble("now", static_cast<double>(now));
    host_->SendToTab(tab_id, "workspace.alarm", d);
  }

  void StartTicks() {
    if (ticking_) return;
    ticking_ = true;
    std::weak_ptr<bool> alive = alive_;
    Later([alive, this] {
          const std::shared_ptr<bool> live = alive.lock();
          if (live && *live) Tick();
        },
          kTickMs - NowMs() % kTickMs);
  }

  void Tick() {
    ticking_ = false;
    if (!host_) return;
    bool any = false;
    const int64_t now = NowMs();
    for (const auto& [tab_id, alarm] : alarms_) {
      if (!alarm.tick) continue;
      any = true;
      CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
      d->SetDouble("now", static_cast<double>(now));
      d->SetDouble("at", static_cast<double>(alarm.at));
      host_->SendToTab(tab_id, "workspace.tick", d);
    }
    if (any) StartTicks();
  }

  void Forget(int tab_id) {
    busy_.erase(tab_id);
    alarms_.erase(tab_id);
  }

  // Removes documents deleted more than 30 days ago, now and then once a day.
  void Purge() {
    if (!worker_) return;
    const int64_t now = NowMs();
    worker_->Post([worker = worker_.get(), now](db::Database& db) {
      if (!worker->healthy()) return;
      WorkspaceStore store(db);
      const int n = store.PurgeDeleted(now);
      if (n > 0) LOG(INFO) << "workspace: removed " << n << " document(s) deleted 30 days ago";
    });
    std::weak_ptr<bool> alive = alive_;
    Later([alive, this] {
          const std::shared_ptr<bool> live = alive.lock();
          if (live && *live) Purge();
        },
          kDayMs);
  }

  FeatureHost* host_ = nullptr;
  std::unique_ptr<db::DbWorker> worker_;
  std::shared_ptr<bool> alive_ = std::make_shared<bool>(true);
  std::set<int> busy_;              // Tabs with a save in flight (workspace.busy).
  std::map<int, Alarm> alarms_;     // Tabs with a running timer (workspace.alarm).
  bool ticking_ = false;
};

VEYRA_REGISTER_FEATURE(WorkspaceFeature);

}  // namespace
}  // namespace veyra
