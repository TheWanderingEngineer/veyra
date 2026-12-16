// The factory functions of app/features/sync/collection_adapter.h: wire the collection adapters
// (core/, CEF-free) to the running app: the profile's feature stores (through the sync access
// registries the bookmarks, history and session features fill), its prefs, the password
// manager's PasswordSyncSource, ProfileHub's profile list, the CEF UI thread.

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#if !defined(_WIN32)
#include <unistd.h>
#endif

#include "app/core/profile_hub.h"
#include "app/features/ambient/core/ambient_sync_access.h"
#include "app/features/bookmarks/core/bookmark_sync_access.h"
#include "app/features/feature.h"
#include "app/features/history/core/history_sync_access.h"
#include "app/features/passwords/password_sync_source.h"
#include "app/features/readinglist/core/reading_list_sync_access.h"
#include "app/features/session/core/session_sync_access.h"
#include "app/features/sync/collection_adapter.h"
#include "app/features/sync/collections/core/ambient_sync.h"
#include "app/features/sync/collections/core/spaces_sync.h"
#include "app/features/sync/collections/core/bookmarks_sync.h"
#include "app/features/sync/collections/core/clipboard_sync.h"
#include "app/features/sync/collections/core/history_sync.h"
#include "app/features/sync/collections/core/passwords_sync.h"
#include "app/features/sync/collections/core/pinned_tabs_sync.h"
#include "app/features/sync/collections/core/profiles_sync.h"
#include "app/features/sync/collections/core/readinglist_sync.h"
#include "app/features/sync/collections/core/send_tab_sync.h"
#include "app/features/sync/collections/core/settings_sync.h"
#include "app/features/sync/collections/core/shared_groups_sync.h"
#include "app/features/sync/collections/core/sync_meta_store.h"
#include "app/features/sync/collections/core/tabs_sync.h"
#include "app/features/sync/sync_service.h"
#include "app/services/db/db_worker.h"
#include "app/services/util/utf8_path.h"
#include "include/base/cef_logging.h"
#include "include/base/cef_callback.h"
#include "include/cef_task.h"
#include "include/wrapper/cef_closure_task.h"

namespace veyra::sync {
namespace {

AdapterEnv AppEnv() {
  AdapterEnv env;
  env.post_ui = [](std::function<void()> task) { veyra::PostToUi(std::move(task)); };
  env.now_ms = [] {
    using namespace std::chrono;
    return duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
  };
  env.post_delayed = [](int64_t delay_ms, std::function<void()> task) {
    CefPostDelayedTask(TID_UI, base::BindOnce([](std::function<void()> t) { t(); }, std::move(task)), delay_ms);
  };
  return env;
}

// A SyncMetaStore on its own SQLite file (|path|), on a DbWorker the store's tasks keep alive.
std::shared_ptr<SyncMetaStore> OpenMetaStore(const std::string& path, const AdapterEnv& env) {
  auto worker = std::make_shared<db::DbWorker>(path, SyncMetaStore::Migrations(), [path](const std::string& error) {
    LOG(ERROR) << "sync meta store: " << error;
  });
  return std::make_shared<SyncMetaStore>(
      [worker](std::function<void(db::Database*)> task) {
        db::DbWorker* w = worker.get();  // The tasks must not own the worker (it joins its thread).
        w->Post([w, task = std::move(task)](db::Database& db) { task(w->healthy() ? &db : nullptr); });
      },
      env.post_ui);
}

// The name this device enrolled with ("Veyra on DESKTOP-1"), else the computer name.
std::string DeviceName() {
  if (Engine* engine = SyncService::Get().engine(); engine && engine->signed_in()) {
    std::string name = engine->Status().device_name;
    if (!name.empty()) return name;
  }
#if defined(_WIN32)
  if (const char* name = std::getenv("COMPUTERNAME"); name && *name) return name;
#else
  char buf[256] = {};
  if (gethostname(buf, sizeof(buf) - 1) == 0 && buf[0]) return buf;
#endif
  return "Veyra";
}

class HubProfileListHost : public ProfileListHost {
 public:
  profiles::ProfileStore& store() override { return ProfileHub::Get().store(); }
  bool DirExists(const std::string& dir) override {
    std::error_code ec;
    return std::filesystem::exists(veyra::PathFromUtf8(ProfileHub::Get().root() + "/" + dir), ec);
  }
  void ProfilesChanged() override { ProfileHub::Get().NotifyChanged(); }
  void ProfileUnlinked(const profiles::Profile& profile) override {
    Notice notice;
    notice.id = "sync.profileUnlinked." + std::to_string(profile.id);
    notice.text = "\"" + profile.name +
                  "\" was deleted from your sync account on another device. It stays on this device and is no "
                  "longer synced.";
    BrowserProfile* target = ProfileHub::Get().Find(profile.id);
    if (!target || !target->loaded()) target = ProfileHub::Get().Default();
    if (!target || !target->loaded() || !target->host().ShowNotice(notice)) {
      LOG(WARNING) << "sync: profile " << profile.dir << " was unlinked (deleted on another device)";
    }
  }
};

}  // namespace

std::vector<std::unique_ptr<CollectionAdapter>> CreateProfileAdapters(FeatureHost& host,
                                                                      const std::string& profile_dir) {
  std::vector<std::unique_ptr<CollectionAdapter>> out;
  const std::string data_dir = host.DataDir();
  if (data_dir.empty()) return out;
  const AdapterEnv env = AppEnv();

  // sync_collections.db: settings and other devices' tabs (SyncMetaStore).
  auto worker = std::make_shared<db::DbWorker>(
      data_dir + "/sync_collections.db", SyncMetaStore::Migrations(),
      [](const std::string& error) { LOG(ERROR) << "sync_collections.db: " << error; });
  auto meta = std::make_shared<SyncMetaStore>(
      [worker](std::function<void(db::Database*)> task) {
        db::DbWorker* w = worker.get();  // The tasks must not own the worker (it joins its thread).
        w->Post([w, task = std::move(task)](db::Database& db) { task(w->healthy() ? &db : nullptr); });
      },
      env.post_ui);

  out.push_back(CreateBookmarksAdapter([data_dir] { return bookmarks::FindBookmarkSyncAccess(data_dir); }, env));
  for (auto& a : CreateHistoryAdapters([data_dir] { return history::FindHistorySyncAccess(data_dir); }, env)) {
    out.push_back(std::move(a));
  }
  out.push_back(CreateSettingsAdapter(&host.Prefs(), meta, env));
  out.push_back(CreatePasswordsAdapter([profile_dir] { return passwords::FindPasswordSyncSource(profile_dir); }, env));
  out.push_back(CreateTabsAdapter([data_dir] { return session::FindSessionSyncAccess(data_dir); }, meta, &DeviceName,
                                  profile_dir, env));
  // Mirrored tab groups: the model lives in app/features/sharedgroups (registered by data dir).
  out.push_back(CreateSharedGroupsAdapter([data_dir] { return FindSharedGroupsModel(data_dir); },
                                          [profile_dir] { return SyncIdForProfileDir(profile_dir); }));
  out.push_back(
      CreateReadingListAdapter([data_dir] { return readinglist::FindReadingListSyncAccess(data_dir); }, env));
  // Universal clipboard (SYNC-019): the process-wide clipshare service decides what reaches the system clipboard.
  out.push_back(CreateClipboardAdapter(profile_dir, [] { return clipshare::ClipSyncAccessInstance(); }, env));
  // Ambient mixes, YouTube sources and the default mix (AMB-011): the ambient feature's ambient.db.
  out.push_back(CreateAmbientAdapter([data_dir] { return ambient::FindAmbientSyncAccess(data_dir); },
                                     [profile_dir] { return SyncIdForProfileDir(profile_dir); }, env));
  // Pinned tabs (SYNC-050): the model lives in app/features/pinsync (registered by data dir).
  out.push_back(CreatePinnedTabsAdapter([data_dir] { return FindPinnedTabsModel(data_dir); },
                                        [profile_dir] { return SyncIdForProfileDir(profile_dir); }));
  // Spaces (WS-002): the list (pref spaces.list); which tab is in which space stays on the device.
  out.push_back(CreateSpacesAdapter(&host.Prefs(), meta, env));
  return out;
}

std::unique_ptr<CollectionAdapter> CreateProfilesAdapter() {
  return CreateProfilesAdapterWith(std::make_shared<HubProfileListHost>(), AppEnv());
}

std::unique_ptr<CollectionAdapter> CreateSendTabAdapter() {
  const AdapterEnv env = AppEnv();
  const std::string root = ProfileHub::Get().root();
  std::shared_ptr<SyncMetaStore> meta;
  if (!root.empty()) {
    std::error_code ec;
    const std::filesystem::path dir = veyra::PathFromUtf8(root) / "Veyra";
    std::filesystem::create_directories(dir, ec);
    meta = OpenMetaStore(veyra::PathToUtf8(dir / "send_tab.db"), env);
  } else {
    // No user data root: received tabs are kept for this run only.
    meta = OpenMetaStore(":memory:", env);
  }
  return std::make_unique<SendTabAdapter>(std::move(meta), env);
}

std::string SyncIdForProfileDir(const std::string& profile_dir) {
  return SyncIdForProfileDirIn(ProfileHub::Get().store(), profile_dir);
}

std::string ProfileDirForSyncId(const std::string& sync_id) {
  return ProfileDirForSyncIdIn(ProfileHub::Get().store(), sync_id);
}

}  // namespace veyra::sync
