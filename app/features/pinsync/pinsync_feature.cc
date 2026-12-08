// "pinsync" feature (SYNC-020, docs/bridge/pinnedtabs.md): the pinned tabs of the profile's normal windows are the
// same on every device of its sync account (the "pinnedtabs" collection). Pinning, unpinning, closing, reordering
// and navigating a pinned tab here does the same on the other devices, and the other way round.
//
// The rules live in the model (app/features/sync/collections/core/shared_groups_sync.h with
// MirrorModelOptions::pinned, pinned_tabs_sync.h). This file is the glue between that model and the browser: it owns
// the profile's model (its own SQLite file, <profile>/Veyra/pinned_tabs.db), registers it for the collection adapter,
// shows it the pinned tabs as one group (SharedGroupsLocal), and tells it what the user did (debounced strip changes,
// user closes).
//
// - A synced pinned tab's TabInfo::mirror_id is "p" + its ID in the account (session restore keeps it: a restored
//   pinned tab is the same tab, never a second one). A pinned tab that still has a mirrored group's ID (it was in a
//   mirrored group) waits until the sharedgroups feature cleared it.
// - Remote changes never take the focus: a new pinned tab is a sleeping placeholder (MEM-006) in the most recently
//   used normal window; a new URL for an awake background tab puts it to sleep first; the tab the user is on is
//   never navigated or closed (a remote close unpins it instead).
// - The pinned tabs of several windows are one list (window then strip order); a move from another device moves a
//   tab among the pinned tabs of its own window only.
//
// Privacy: private windows and ghost tabs never take part; nothing about tabs (URLs, titles) is logged.

#include <algorithm>
#include <chrono>
#include <map>
#include <memory>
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

// The same quiet times as the mirrored groups (app/features/sharedgroups).
constexpr int64_t kStripQuietMs = 250;
constexpr int64_t kNavigationQuietMs = 2000;
constexpr int64_t kStartupSettleMs = 2500;
constexpr int64_t kSleepRetryMs = 30'000;
// The pinned tabs' one local "group" (not a tab group of a window).
constexpr int kPinnedGroup = 1;

int64_t NowMs() {
  using namespace std::chrono;
  return duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
}

void PostDelayedToUi(std::function<void()> task, int64_t delay_ms) {
  CefPostDelayedTask(TID_UI, base::BindOnce([](std::function<void()> t) { t(); }, std::move(task)), delay_ms);
}

RestoredTab ToRestored(const sync::NewMirrorTab& t) {
  RestoredTab r;
  r.url = t.url;
  r.title = t.title;
  r.favicon = t.favicon;
  r.pinned = true;
  r.mirror_id = sync::PinnedMirrorId(t.mirror_id);
  return r;
}

class PinSyncFeature : public Feature, public sync::SharedGroupsLocal {
 public:
  std::string_view name() const override { return "pinsync"; }

  void Start(FeatureHost& host) override {
    host_ = &host;
    data_dir_ = host.DataDir();
    if (data_dir_.empty()) return;
    sync::AdapterEnv env;
    env.post_ui = [](std::function<void()> task) { veyra::PostToUi(std::move(task)); };
    env.now_ms = &NowMs;
    env.post_delayed = [](int64_t delay_ms, std::function<void()> task) { PostDelayedToUi(std::move(task), delay_ms); };
    worker_ = std::make_shared<db::DbWorker>(data_dir_ + "/pinned_tabs.db", sync::SyncMetaStore::Migrations(),
                                             [](const std::string& error) { LOG(ERROR) << "pinned_tabs.db: " << error; });
    auto store = std::make_shared<sync::SyncMetaStore>(
        [worker = worker_](std::function<void(db::Database*)> task) {
          db::DbWorker* w = worker.get();  // The tasks must not own the worker (it joins its thread).
          w->Post([w, task = std::move(task)](db::Database& db) { task(w->healthy() ? &db : nullptr); });
        },
        env.post_ui);
    model_ = std::make_unique<sync::SharedGroupsModel>(std::move(store), env, sync::PinnedTabsModelOptions());
    model_->SetLocal(this);
    sync::RegisterPinnedTabsModel(data_dir_, model_.get());
  }

  void Shutdown() override {
    *alive_ = false;
    if (model_) {
      sync::UnregisterPinnedTabsModel(data_dir_, model_.get());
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
    if (!info.is_private && info.pinned) Schedule(kStripQuietMs);
  }
  void OnTabActivated(const TabInfo& info) override {
    // A pinned tab the user leaves may have a new URL waiting (another device navigated it meanwhile).
    if (!info.is_private) Schedule(kStripQuietMs);
  }
  void OnTabNavigated(const TabInfo& info, NavigationKind kind) override {
    if (!info.is_private && info.pinned) Schedule(kNavigationQuietMs);
  }
  void OnTabTitleChanged(const TabInfo& info) override {
    if (!info.is_private && sync::IsPinnedMirrorId(info.mirror_id)) Schedule(kNavigationQuietMs);
  }
  // A close the user made (in a window that stays open): the tab closes on the other devices too.
  void OnTabClosing(const TabInfo& info) override { UserClosed(info); }
  void OnTabClosed(const TabInfo& info, bool window_closing) override {
    if (own_closes_.erase(info.tab_id)) return;
    // A window closing, or the app quitting, is not a close: its pinned tabs open again in another window (or stay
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

  // ---- SharedGroupsLocal: the pinned tabs as one group

  sync::LocalMirrorState Snapshot() override {
    sync::LocalMirrorState state;
    if (!host_) return state;
    const int main_window = quitting_ ? 0 : host_->ActiveWindowId();
    state.has_window = main_window != 0;
    sync::LocalMirrorGroup group{kPinnedGroup, main_window, sync::kPinnedTabsGroupId, "", "", {}};
    for (const TabInfo& t : host_->AllTabs()) {
      if (t.is_private || t.ghost) continue;  // TAB-017: ghost tabs never sync.
      const bool ours = sync::IsPinnedMirrorId(t.mirror_id);
      if (t.pinned) {
        if (!t.mirror_id.empty() && !ours) continue;  // a mirrored group's ID: the sharedgroups feature clears it
        group.tabs.push_back(
            sync::LocalMirrorTab{t.tab_id, sync::PinnedTabId(t.mirror_id), t.url, t.title, t.favicon, t.active, t.sleeping});
      } else if (ours) {
        state.strays.push_back(
            sync::LocalMirrorTab{t.tab_id, sync::PinnedTabId(t.mirror_id), t.url, t.title, t.favicon, t.active, t.sleeping});
      }
    }
    // The group is there whenever a normal window is (also without pinned tabs): it is never "closed here".
    if (state.has_window) state.groups.push_back(std::move(group));
    return state;
  }

  int CreateGroup(const std::string& mirror_id, const std::string& title, const std::string& color,
                  const std::vector<sync::NewMirrorTab>& tabs) override {
    if (!host_ || quitting_) return 0;
    int opened = 0;
    for (const sync::NewMirrorTab& t : tabs) opened += host_->OpenPinnedTab(1 << 20, ToRestored(t)) ? 1 : 0;
    return opened ? kPinnedGroup : 0;
  }

  int AddTab(int group_id, int index, const sync::NewMirrorTab& tab) override {
    if (!host_ || quitting_) return 0;
    // |index| among all pinned tabs (window then strip order): the new tab opens in the main window, after the
    // main window's pinned tabs that come before that place.
    const int main_window = host_->ActiveWindowId();
    int at = 0, k = 0;
    for (const TabInfo& t : PinnedTabs()) {
      if (k++ >= index) break;
      at += t.window_id == main_window ? 1 : 0;
    }
    return host_->OpenPinnedTab(at, ToRestored(tab));
  }

  void CloseTab(int tab_id) override {
    if (!host_) return;
    own_closes_.insert(tab_id);
    host_->CloseTabKeepWindow(tab_id);
  }

  bool MoveTab(int tab_id, int group_id, int index) override {
    if (!host_) return false;
    // |index|: the place among all pinned tabs once the tab is there; it moves among its own window's pinned tabs.
    const std::vector<TabInfo> pinned = PinnedTabs();
    int window = 0;
    for (const TabInfo& t : pinned) {
      if (t.tab_id == tab_id) window = t.window_id;
    }
    if (!window) return false;
    int at = 0, k = 0;
    for (const TabInfo& t : pinned) {
      if (t.tab_id == tab_id) continue;
      if (k++ >= index) break;
      at += t.window_id == window ? 1 : 0;
    }
    return host_->MovePinnedTab(tab_id, at);
  }

  bool Navigate(int tab_id, const sync::NewMirrorTab& tab) override {
    if (!host_) return false;
    const std::vector<TabInfo> all = host_->AllTabs();
    const TabInfo* info = nullptr;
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

  void UpdateGroup(int group_id, const std::string& title, const std::string& color) override {}

  void SetGroupMirrorId(int group_id, const std::string& mirror_id) override {
    if (!host_ || !mirror_id.empty()) return;
    // Out of sync (another account): every pinned tab here keeps its place and forgets its ID.
    for (const TabInfo& t : host_->AllTabs()) {
      if (!t.is_private && sync::IsPinnedMirrorId(t.mirror_id)) host_->SetTabMirrorId(t.tab_id, "");
    }
  }

  void SetTabMirrorId(int tab_id, const std::string& mirror_id) override {
    if (host_) host_->SetTabMirrorId(tab_id, sync::PinnedMirrorId(mirror_id));
  }

  // Out of the group: unpinned (it stays open here).
  void EjectTabs(const std::vector<int>& tab_ids, bool group_full) override {
    if (!host_ || tab_ids.empty()) return;
    for (int id : tab_ids) {
      host_->SetTabMirrorId(id, "");
      host_->SetTabPinned(id, false);
    }
    if (group_full) {
      Notice notice;
      notice.id = "pinsync.full";
      notice.text = "Up to " + std::to_string(sync::kMaxMirroredTabsPerGroup) +
                    " pinned tabs sync between your devices. This tab stays on this device and is not pinned.";
      host_->ShowNotice(notice);
    }
  }

  // ---- bridge (docs/bridge/pinnedtabs.md): test builds only.

  void HandleCommand(const BridgeRequest& request, BridgeCallback callback) override {
    if (request.is_private) return ReplyError(callback, 403, "not available in private windows");
    if (!model_ || !host_) return ReplyError(callback, 503, "not available");
#if VEYRA_TEST_HOOKS
    // tests/sync/syncpin_cdp.mjs: the pinned tabs as the model sees them, and the merged view of the account.
    if (request.cmd == "pinsync.testState") return ReplyDictionary(callback, TestState());
#endif
    ReplyError(callback, 404, "unknown command");
  }

 private:
#if VEYRA_TEST_HOOKS
  CefRefPtr<CefDictionaryValue> TestState() {
    CefRefPtr<CefDictionaryValue> out = CefDictionaryValue::Create();
    const sync::LocalMirrorState local = Snapshot();
    CefRefPtr<CefListValue> tabs = CefListValue::Create();
    for (const sync::LocalMirrorGroup& g : local.groups) {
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
    }
    out->SetList("local", tabs);
    CefRefPtr<CefListValue> view = CefListValue::Create();
    for (const sync::MirroredGroupView& g : model_->View().groups) {
      if (g.id != sync::kPinnedTabsGroupId) continue;
      for (const sync::MirroredTabView& t : g.tabs) {
        CefRefPtr<CefDictionaryValue> td = CefDictionaryValue::Create();
        td->SetString("id", t.id);
        td->SetString("url", t.url);
        view->SetDictionary(view->GetSize(), td);
      }
    }
    out->SetList("view", view);
    // The other (unpinned) tabs of the normal windows: a tab unpinned on another device stays open here.
    CefRefPtr<CefListValue> others = CefListValue::Create();
    for (const TabInfo& t : host_->AllTabs()) {
      if (!t.is_private && !t.pinned) others->SetString(others->GetSize(), t.url);
    }
    out->SetList("others", others);
    out->SetBool("syncing", model_->syncing());
    out->SetInt("strays", static_cast<int>(local.strays.size()));
    return out;
  }
#endif

  // The tabs of the pinned group, in Snapshot order.
  std::vector<TabInfo> PinnedTabs() const {
    std::vector<TabInfo> out;
    if (!host_) return out;
    for (const TabInfo& t : host_->AllTabs()) {
      if (t.is_private || t.ghost || !t.pinned) continue;
      if (!t.mirror_id.empty() && !sync::IsPinnedMirrorId(t.mirror_id)) continue;
      out.push_back(t);
    }
    return out;
  }

  void UserClosed(const TabInfo& info) {
    if (info.is_private || !sync::IsPinnedMirrorId(info.mirror_id) || own_closes_.count(info.tab_id) || !model_ ||
        quitting_) {
      return;
    }
    model_->TabsClosedByUser({sync::PinnedTabId(info.mirror_id)});
    Schedule(kStripQuietMs);
  }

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

  FeatureHost* host_ = nullptr;
  std::string data_dir_;
  std::shared_ptr<db::DbWorker> worker_;
  std::unique_ptr<sync::SharedGroupsModel> model_;
  std::set<int> own_closes_;            // tabs the model closed (not the user)
  std::map<int, int64_t> sleep_asked_;  // tab id -> when it was asked to sleep
  bool startup_seen_ = false;
  bool quitting_ = false;
  bool dirty_ = false;
  int64_t timer_due_ = 0;
  int timer_generation_ = 0;
  std::shared_ptr<bool> alive_ = std::make_shared<bool>(true);
};

}  // namespace

VEYRA_REGISTER_FEATURE(PinSyncFeature);

}  // namespace veyra
