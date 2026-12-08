// "sharedgroups" feature (SYNC-018, docs/bridge/sharedgroups.md): mirrored tab groups. A tab group marked "Mirror
// on all devices" lives in the profile's sync account (the "sharedgroups" collection, app/features/sync/collections/
// core/shared_groups_sync.h, which holds the model and all its rules) and is open on every device of the account:
// opening, closing, moving, navigating and renaming there does the same here, and the other way round.
//
// This file is the glue between that model and the browser: it owns the profile's model (its own SQLite file,
// <profile>/Veyra/shared_groups.db), registers it for the collection adapter, gives it the tab strips
// (SharedGroupsLocal, through the FeatureHost's mirror methods, app/core/veyra_window_mirror.cc), tells it what the
// user did (debounced strip changes, user closes), and answers the sidebar's sharedgroups.* commands.
//
// Privacy: private windows never mirror (their tabs and groups are never shown to the model; their sidebar gets
// 403); nothing about tabs (URLs, titles) is logged.

#include <chrono>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "app/features/feature.h"
#include "app/features/sync/collections/core/pinned_tabs_sync.h"
#include "app/features/sync/collections/core/shared_groups_sync.h"
#include "app/features/sync/collections/core/sync_meta_store.h"
#include "app/services/db/db_worker.h"
#include "include/base/cef_callback.h"
#include "include/base/cef_logging.h"
#include "include/cef_task.h"
#include "include/wrapper/cef_closure_task.h"
#include "veyra_build_config.h"

namespace veyra {
namespace {

// A strip change (tab opened, moved, closed, group renamed) reaches the model after this quiet time; a navigation
// or a new page title after a longer one, so redirects and title updates make one record write, not many.
constexpr int64_t kStripQuietMs = 250;
constexpr int64_t kNavigationQuietMs = 2000;
// After the first window opened: session restore has put the windows back (until then a mirrored group missing
// here is not a reason to open it again).
constexpr int64_t kStartupSettleMs = 2500;
// An awake background tab with a new URL from another device is put to sleep first; a tab that refused (it plays
// sound, has unsaved input) is asked again after this long.
constexpr int64_t kSleepRetryMs = 30'000;

int64_t NowMs() {
  using namespace std::chrono;
  return duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
}

void PostDelayedToUi(std::function<void()> task, int64_t delay_ms) {
  CefPostDelayedTask(TID_UI, base::BindOnce([](std::function<void()> t) { t(); }, std::move(task)), delay_ms);
}

std::optional<int> IntArg(const CefRefPtr<CefDictionaryValue>& args, const char* key) {
  switch (args->GetType(key)) {
    case VTYPE_INT:
      return args->GetInt(key);
    case VTYPE_DOUBLE: {
      const double d = args->GetDouble(key);
      if (d >= 0 && d < 2e9 && static_cast<double>(static_cast<int>(d)) == d) return static_cast<int>(d);
      return std::nullopt;
    }
    default:
      return std::nullopt;
  }
}

RestoredTab ToRestored(const sync::NewMirrorTab& t) {
  RestoredTab r;
  r.url = t.url;
  r.title = t.title;
  r.favicon = t.favicon;
  r.mirror_id = t.mirror_id;
  return r;
}

class SharedGroupsFeature : public Feature, public sync::SharedGroupsLocal {
 public:
  std::string_view name() const override { return "sharedgroups"; }

  void Start(FeatureHost& host) override {
    host_ = &host;
    data_dir_ = host.DataDir();
    if (data_dir_.empty()) return;
    sync::AdapterEnv env;
    env.post_ui = [](std::function<void()> task) { veyra::PostToUi(std::move(task)); };
    env.now_ms = &NowMs;
    env.post_delayed = [](int64_t delay_ms, std::function<void()> task) { PostDelayedToUi(std::move(task), delay_ms); };
    worker_ = std::make_shared<db::DbWorker>(data_dir_ + "/shared_groups.db", sync::SyncMetaStore::Migrations(),
                                             [](const std::string& error) { LOG(ERROR) << "shared_groups.db: " << error; });
    auto store = std::make_shared<sync::SyncMetaStore>(
        [worker = worker_](std::function<void(db::Database*)> task) {
          db::DbWorker* w = worker.get();  // The tasks must not own the worker (it joins its thread).
          w->Post([w, task = std::move(task)](db::Database& db) { task(w->healthy() ? &db : nullptr); });
        },
        env.post_ui);
    model_ = std::make_unique<sync::SharedGroupsModel>(std::move(store), env);
    model_->SetLocal(this);
    auto alive = alive_;
    model_->SetStatusObserver([this, alive] {
      if (*alive) BroadcastChanged();
    });
    sync::RegisterSharedGroupsModel(data_dir_, model_.get());
  }

  void Shutdown() override {
    *alive_ = false;
    if (model_) {
      sync::UnregisterSharedGroupsModel(data_dir_, model_.get());
      model_->SetLocalReady(false);
      model_->SetLocal(nullptr);
      model_.reset();
    }
    worker_.reset();
    host_ = nullptr;
  }

  // ---- tab events

  void OnTabStripChanged(int window_id, const std::vector<TabInfo>& tabs,
                         const std::vector<TabGroupInfo>& groups) override {
    if (!tabs.empty() && tabs.front().is_private) return;
    StartupSeen();
    Schedule(kStripQuietMs);
  }
  void OnSidebarReady(int window_id) override { StartupSeen(); }
  void OnTabCreated(const TabInfo& info) override {
    if (!info.is_private && info.group_id) Schedule(kStripQuietMs);
  }
  void OnTabActivated(const TabInfo& info) override {
    // A tab the user leaves may have a new URL waiting (another device navigated it meanwhile).
    if (!info.is_private) Schedule(kStripQuietMs);
  }
  void OnTabNavigated(const TabInfo& info, NavigationKind kind) override {
    if (!info.is_private && info.group_id) Schedule(kNavigationQuietMs);
  }
  void OnTabTitleChanged(const TabInfo& info) override {
    if (!info.is_private && !info.mirror_id.empty()) Schedule(kNavigationQuietMs);
  }
  // A close the user made (in a window that stays open): the tab closes on the other devices too.
  void OnTabClosing(const TabInfo& info) override { UserClosed(info); }
  void OnTabClosed(const TabInfo& info, bool window_closing) override {
    if (own_closes_.erase(info.tab_id)) return;
    // A window closing, or the app quitting, is not a close: the group opens again in another window (or stays
    // in the session for the next start).
    if (!window_closing) UserClosed(info);
  }
  void OnWindowClosed(int window_id, bool last_window) override {
    if (last_window && model_) model_->SetLocalReady(false);
    else Schedule(kStripQuietMs);
  }
  void OnQuitRequested() override {
    quitting_ = true;
    if (model_) model_->SetLocalReady(false);
  }

  // ---- SharedGroupsLocal (the model's view of the tab strips)

  sync::LocalMirrorState Snapshot() override {
    sync::LocalMirrorState state;
    if (!host_) return state;
    state.has_window = !quitting_ && host_->ActiveWindowId() != 0;
    std::map<int, size_t> mirrored;  // group id -> index in state.groups
    for (const TabGroupInfo& g : host_->AllGroups()) {
      if (g.mirror_id.empty()) continue;
      mirrored[g.id] = state.groups.size();
      state.groups.push_back(sync::LocalMirrorGroup{g.id, g.window_id, g.mirror_id, g.title, g.color, {}});
    }
    for (const TabInfo& t : host_->AllTabs()) {
      if (t.is_private || t.ghost) continue;  // TAB-017: ghost tabs are never mirrored.
      if (sync::IsPinnedMirrorId(t.mirror_id)) continue;  // a pinned tab in sync (SYNC-020, app/features/pinsync)
      sync::LocalMirrorTab tab{t.tab_id, t.mirror_id, t.url, t.title, t.favicon, t.active, t.sleeping};
      auto g = t.group_id ? mirrored.find(t.group_id) : mirrored.end();
      if (g != mirrored.end()) {
        state.groups[g->second].tabs.push_back(std::move(tab));
      } else if (!t.mirror_id.empty()) {
        state.strays.push_back(std::move(tab));
      }
    }
    return state;
  }

  int CreateGroup(const std::string& mirror_id, const std::string& title, const std::string& color,
                  const std::vector<sync::NewMirrorTab>& tabs) override {
    if (!host_ || quitting_) return 0;
    TabGroupInfo group;
    group.title = title;
    group.color = color;
    group.mirror_id = mirror_id;
    std::vector<RestoredTab> restored;
    for (const sync::NewMirrorTab& t : tabs) restored.push_back(ToRestored(t));
    return host_->OpenGroup(group, restored);
  }

  int AddTab(int group_id, int index, const sync::NewMirrorTab& tab) override {
    return host_ ? host_->OpenTabInGroup(group_id, index, ToRestored(tab)) : 0;
  }

  void CloseTab(int tab_id) override {
    if (!host_) return;
    own_closes_.insert(tab_id);
    host_->CloseTabKeepWindow(tab_id);
  }

  bool MoveTab(int tab_id, int group_id, int index) override {
    return host_ && host_->MoveTabToGroup(tab_id, group_id, index);
  }

  bool Navigate(int tab_id, const sync::NewMirrorTab& tab) override {
    if (!host_) return false;
    const TabInfo* info = nullptr;
    const std::vector<TabInfo> all = host_->AllTabs();
    for (const TabInfo& t : all) {
      if (t.tab_id == tab_id) info = &t;
    }
    if (!info || info->active) return false;  // the user is on it: when they leave it
    if (info->sleeping) return host_->RetargetSleepingTab(tab_id, ToRestored(tab));
    // Awake in the background: put to sleep first (never reloaded behind the user's back), then retargeted at the
    // next reconcile.
    const int64_t now = NowMs();
    auto last = sleep_asked_.find(tab_id);
    if (last != sleep_asked_.end() && now - last->second < kSleepRetryMs) return false;
    sleep_asked_[tab_id] = now;
    auto alive = alive_;
    host_->SleepTab(tab_id, [this, alive, tab_id](tabs::SleepOutcome outcome) {
      if (!*alive) return;
      if (outcome == tabs::SleepOutcome::kSlept) {
        sleep_asked_.erase(tab_id);
        Schedule(0);
      }
    });
    return false;
  }

  void UpdateGroup(int group_id, const std::string& title, const std::string& color) override {
    if (host_) host_->SetGroupLook(group_id, title, color);
  }

  void SetGroupMirrorId(int group_id, const std::string& mirror_id) override {
    if (host_) host_->SetGroupMirrorId(group_id, mirror_id);
  }

  void SetTabMirrorId(int tab_id, const std::string& mirror_id) override {
    if (host_) host_->SetTabMirrorId(tab_id, mirror_id);
  }

  void EjectTabs(const std::vector<int>& tab_ids, bool group_full) override {
    if (!host_ || tab_ids.empty()) return;
    for (int id : tab_ids) host_->SetTabMirrorId(id, "");
    host_->UngroupTabs(tab_ids);
    if (group_full) {
      Notice notice;
      notice.id = "sharedgroups.full";
      notice.text = "A mirrored group holds up to " + std::to_string(sync::kMaxMirroredTabsPerGroup) +
                    " tabs. The new tab stays on this device, outside the group.";
      host_->ShowNotice(notice);
    }
  }

  // ---- bridge (docs/bridge/sharedgroups.md)

  void HandleCommand(const BridgeRequest& request, BridgeCallback callback) override {
    const std::string& cmd = request.cmd;
    if (request.is_private) return ReplyError(callback, 403, "not available in private windows");
    if (!model_ || !host_) return ReplyError(callback, 503, "not available");
    if (cmd == "sharedgroups.status") {
      CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
      d->SetBool("available", true);
      d->SetBool("syncing", model_->syncing());
      d->SetInt("count", static_cast<int>(model_->GroupCount()));
      d->SetInt("max", static_cast<int>(sync::kMaxMirroredGroups));
      return ReplyDictionary(callback, d);
    }
#if VEYRA_TEST_HOOKS
    // Test builds only (tests/sync/sharedgroups_cdp.mjs): this profile's mirrored groups as the model sees them,
    // and the merged view of the account.
    if (cmd == "sharedgroups.testState") return ReplyDictionary(callback, TestState());
#endif
    const std::optional<int> id = IntArg(request.args, "id");
    if (cmd != "sharedgroups.mirror" && cmd != "sharedgroups.stop") {
      return ReplyError(callback, 404, "unknown command");
    }
    if (!id) return ReplyError(callback, 400, "expected {id: number}");
    bool known = false;
    for (const TabGroupInfo& g : host_->AllGroups()) known = known || g.id == *id;
    if (!known) return ReplyError(callback, 404, "unknown group");
    if (cmd == "sharedgroups.mirror") {
      if (!model_->syncing()) return ReplyError(callback, 412, "sync is off for mirrored tab groups");
      switch (model_->MirrorGroup(*id)) {
        case sync::SharedGroupsModel::MirrorResult::kOk:
        case sync::SharedGroupsModel::MirrorResult::kAlready:
          BroadcastChanged();
          return ReplyOk(callback);
        case sync::SharedGroupsModel::MirrorResult::kTooMany:
          return ReplyError(callback, 409, "too many mirrored groups");
        case sync::SharedGroupsModel::MirrorResult::kUnavailable:
          return ReplyError(callback, 412, "sync is off for mirrored tab groups");
      }
      return ReplyError(callback, 500, "unexpected");
    }
    // sharedgroups.stop {id, closeElsewhere}
    const bool close_elsewhere =
        request.args->GetType("closeElsewhere") == VTYPE_BOOL && request.args->GetBool("closeElsewhere");
    if (!model_->StopMirroring(*id, close_elsewhere)) return ReplyError(callback, 404, "not a mirrored group");
    BroadcastChanged();
    ReplyOk(callback);
  }

 private:
#if VEYRA_TEST_HOOKS
  CefRefPtr<CefDictionaryValue> TestState() {
    CefRefPtr<CefDictionaryValue> out = CefDictionaryValue::Create();
    const sync::LocalMirrorState local = Snapshot();
    CefRefPtr<CefListValue> groups = CefListValue::Create();
    for (const sync::LocalMirrorGroup& g : local.groups) {
      CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
      d->SetInt("id", g.id);
      d->SetInt("windowId", g.window_id);
      d->SetString("mirrorId", g.mirror_id);
      d->SetString("title", g.title);
      d->SetString("color", g.color);
      CefRefPtr<CefListValue> tabs = CefListValue::Create();
      for (const sync::LocalMirrorTab& t : g.tabs) {
        CefRefPtr<CefDictionaryValue> td = CefDictionaryValue::Create();
        td->SetInt("id", t.id);
        td->SetString("mirrorId", t.mirror_id);
        td->SetString("url", t.url);
        td->SetString("title", t.title);
        td->SetBool("sleeping", t.sleeping);
        td->SetBool("active", t.active);
        tabs->SetDictionary(tabs->GetSize(), td);
      }
      d->SetList("tabs", tabs);
      groups->SetDictionary(groups->GetSize(), d);
    }
    out->SetList("local", groups);
    CefRefPtr<CefListValue> view = CefListValue::Create();
    for (const sync::MirroredGroupView& g : model_->View().groups) {
      CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
      d->SetString("id", g.id);
      d->SetString("title", g.title);
      d->SetString("color", g.color);
      CefRefPtr<CefListValue> tabs = CefListValue::Create();
      for (const sync::MirroredTabView& t : g.tabs) {
        CefRefPtr<CefDictionaryValue> td = CefDictionaryValue::Create();
        td->SetString("id", t.id);
        td->SetString("url", t.url);
        tabs->SetDictionary(tabs->GetSize(), td);
      }
      d->SetList("tabs", tabs);
      view->SetDictionary(view->GetSize(), d);
    }
    out->SetList("view", view);
    out->SetBool("syncing", model_->syncing());
    out->SetInt("strays", static_cast<int>(local.strays.size()));
    return out;
  }
#endif

  void UserClosed(const TabInfo& info) {
    if (info.is_private || info.mirror_id.empty() || sync::IsPinnedMirrorId(info.mirror_id) ||
        own_closes_.count(info.tab_id) || !model_ || quitting_) {
      return;
    }
    model_->TabsClosedByUser({info.mirror_id});
    Schedule(kStripQuietMs);
  }

  // The first strip change or sidebar of a normal window (a restored session is in the strips by then): the model
  // starts reconciling a moment later.
  void StartupSeen() {
    if (startup_seen_ || !model_) return;
    startup_seen_ = true;
    auto alive = alive_;
    PostDelayedToUi(
        [this, alive] {
          if (*alive && model_ && !quitting_) model_->SetLocalReady(true);
        },
        kStartupSettleMs);
  }

  // Reconciles after |delay_ms| of quiet (a later change within that time does not postpone an earlier timer:
  // every change is in the model within kNavigationQuietMs).
  void Schedule(int64_t delay_ms) {
    if (!model_ || quitting_) return;
    dirty_ = true;
    const int64_t due = NowMs() + delay_ms;
    if (timer_due_ && timer_due_ <= due) return;
    timer_due_ = due;
    auto alive = alive_;
    const int generation = ++timer_generation_;
    PostDelayedToUi(
        [this, alive, generation] {
          if (!*alive || generation != timer_generation_) return;
          timer_due_ = 0;
          if (!dirty_ || !model_) return;
          dirty_ = false;
          model_->LocalChanged();
        },
        delay_ms);
  }

  void BroadcastChanged() {
    if (host_) host_->Broadcast("sharedgroups.changed", CefDictionaryValue::Create());
  }

  FeatureHost* host_ = nullptr;
  std::string data_dir_;
  std::shared_ptr<db::DbWorker> worker_;
  std::unique_ptr<sync::SharedGroupsModel> model_;
  std::set<int> own_closes_;               // tabs the model closed (not the user)
  std::map<int, int64_t> sleep_asked_;     // tab id -> when it was asked to sleep
  bool startup_seen_ = false;
  bool quitting_ = false;
  bool dirty_ = false;
  int64_t timer_due_ = 0;
  int timer_generation_ = 0;
  std::shared_ptr<bool> alive_ = std::make_shared<bool>(true);
};

}  // namespace

VEYRA_REGISTER_FEATURE(SharedGroupsFeature);

}  // namespace veyra
