// Mirrored tab groups (the "sharedgroups" collection, docs/SYNC_PROTOCOL.md 13 and 13.1, docs/bridge/sharedgroups.md):
// a tab group marked "Mirror on all devices" exists on every device of the account (same profile mapping) with
// the same tabs: opening, closing, moving, navigating and renaming on one device does the same on the others.
// Every other tab stays local.
//
// Records (PlainRecord.shared_group = 18, collection "sharedgroups_<sync id>"): one per group (natural ID "g" +
// group ID: name, color) and one per tab (natural ID "t" + tab ID: URL, page title, favicon, placement = group +
// fractional position). IDs are 16 random bytes as 32 lowercase hex characters. Merge: per-field LWW by HLC,
// placement as one unit, deletes final (MergeSharedGroupItem, merge.h).
//
// The model (SharedGroupsModel) keeps the merged records and reconciles them with the browser's tab strips
// through SharedGroupsLocal (implemented by app/features/sharedgroups; a fake in the unit tests). Reconcile is a
// three-way comparison: |base| is the local state the model saw last time (persisted), so a difference between
// the local state and |base| is a local change (written as records), and a difference between the merged records
// (the "view") and the local state is a remote change (applied to the tab strips). Closing is event-based
// (TabsClosedByUser): a tab that only disappears (its window closed, the app quits) is opened again elsewhere
// instead of being closed on the other devices.
//
// Remote changes never take the focus: new tabs and groups open as sleeping placeholders in the background; a
// new URL for a sleeping tab only retargets its placeholder; an awake background tab is put to sleep first
// (nothing reloads in the background, no history entries until the user opens it); the active tab of a window
// is never navigated or closed by a remote change: its new URL waits until the user leaves the tab, and a remote
// close takes it out of the group instead.
//
// CEF-free; unit tested (tests/unit/sync_shared_groups_test.cc, incl. random interleavings on 3 devices).

#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "app/features/sync/collection_adapter.h"
#include "app/features/sync/collections/core/adapter_env.h"
#include "app/features/sync/collections/core/plain_record.h"

namespace veyra::sync {

class SyncMetaStore;

// Limits (docs/KNOWN_GAPS.md): every tab is one record, and a new device downloads them all; sleeping tabs cost
// little memory, but a group of hundreds of tabs on every device would not be a "group" any more.
inline constexpr size_t kMaxMirroredGroups = 10;
inline constexpr size_t kMaxMirroredTabsPerGroup = 100;
inline constexpr size_t kMaxMirroredUrlBytes = 2048;
inline constexpr size_t kMaxMirroredTitleBytes = 256;
inline constexpr size_t kMaxMirroredFaviconBytes = 8 * 1024;
// Two devices that open the same URL in the same group within this time (each tab never navigated since) get one
// tab: the later one is hidden and closed (on its own device it takes over the earlier tab's ID).
inline constexpr int64_t kMirrorDuplicateWindowMs = 10'000;
// A closed tab becomes a tombstone this long after the close (a tab reopened elsewhere with the same ID, e.g.
// moved to a new window on macOS, was not closed).
inline constexpr int64_t kMirrorCloseDelayMs = 1500;

std::string MirrorGroupNaturalId(std::string_view group_id);  // "g" + id
std::string MirrorTabNaturalId(std::string_view tab_id);      // "t" + id
// The natural ID of a shared_group record, "" if it has no body or invalid IDs.
std::string MirrorNaturalId(const pb::PlainRecord& record);
// http(s), at most kMaxMirroredUrlBytes.
bool IsMirrorableUrl(std::string_view url);
// "" or a PNG data URL of at most kMaxMirroredFaviconBytes.
bool IsMirrorableFavicon(std::string_view favicon);

// ------------------------------------------------------------------ view (the merged records as groups)

struct MirroredTabView {
  std::string id;
  std::string url;
  std::string title;
  std::string favicon;
  std::string position;
  bool operator==(const MirroredTabView&) const = default;
};

struct MirroredGroupView {
  std::string id;
  std::string title;
  std::string color;
  int64_t created_ms = 0;
  std::vector<MirroredTabView> tabs;  // in order (position, id), at most kMaxMirroredTabsPerGroup
  bool operator==(const MirroredGroupView&) const = default;
};

struct SharedGroupsView {
  // Live groups by (created_ms, id), at most kMaxMirroredGroups. A group without tabs is listed (it is not
  // shown in a tab strip).
  std::vector<MirroredGroupView> groups;
  // Tabs hidden as a concurrent duplicate: hidden tab ID -> the tab kept.
  std::map<std::string, std::string> duplicate_of;

  const MirroredGroupView* Find(std::string_view group_id) const;
};

// |records|: natural ID -> merged record. |pinned_rules|: the pinned tabs collection (MirrorModelOptions::pinned):
// a fresh tab of one device that shows the same page as an earlier tab of another device is a duplicate whatever
// the time between (the first sync of a device that has the same pinned tabs), not only within
// kMirrorDuplicateWindowMs of another fresh tab.
SharedGroupsView DeriveSharedGroupsView(const std::map<std::string, pb::PlainRecord>& records,
                                        bool pinned_rules = false);

// ------------------------------------------------------------------ the browser side

struct LocalMirrorTab {
  int id = 0;              // process-lifetime tab id
  std::string mirror_id;   // "" = not mirrored (yet)
  std::string url;
  std::string title;       // the page's own title
  std::string favicon;     // PNG data URL or ""
  bool active = false;     // the active tab of its window
  bool sleeping = false;   // a placeholder without a browser
};

struct LocalMirrorGroup {
  int id = 0;  // process-lifetime group id
  int window_id = 0;
  std::string mirror_id;
  std::string title;
  std::string color;
  std::vector<LocalMirrorTab> tabs;  // in strip order
};

struct LocalMirrorState {
  // Groups with a mirror ID, in normal (not private) windows, in window then strip order.
  std::vector<LocalMirrorGroup> groups;
  // Tabs with a mirror ID outside every mirrored group (moved out, pinned, ungrouped).
  std::vector<LocalMirrorTab> strays;
  // A normal window exists where a new group can open.
  bool has_window = false;
};

struct NewMirrorTab {
  std::string mirror_id;
  std::string url;
  std::string title;
  std::string favicon;
};

// Implemented by app/features/sharedgroups (FeatureHost) and by a fake in the tests. Every call is synchronous
// as far as the snapshot goes: the next Snapshot() shows its effect (except Navigate returning false).
class SharedGroupsLocal {
 public:
  virtual ~SharedGroupsLocal() = default;
  virtual LocalMirrorState Snapshot() = 0;
  // A new mirrored group with these tabs (sleeping placeholders, in the background) at the end of the most
  // recently active normal window. Returns its id, 0 if there is no window.
  virtual int CreateGroup(const std::string& mirror_id, const std::string& title, const std::string& color,
                          const std::vector<NewMirrorTab>& tabs) = 0;
  // A sleeping placeholder at |index| among the group's tabs. Returns its id (0: failed).
  virtual int AddTab(int group_id, int index, const NewMirrorTab& tab) = 0;
  // Closes a tab (never its window: a new tab page opens first if it is the window's last tab). Never the active
  // tab (the model ejects that one instead).
  virtual void CloseTab(int tab_id) = 0;
  // Moves a tab into |group_id| at |index| among the group's tabs (another window: reopened there).
  virtual bool MoveTab(int tab_id, int group_id, int index) = 0;
  // Shows |tab|'s URL, title and favicon in the tab. True: done (a sleeping tab's placeholder now shows it).
  // False: not now (the user is on the tab, it plays sound or has unsaved input, or it is being put to sleep
  // first and LocalChanged follows); the model asks again at the next reconcile.
  virtual bool Navigate(int tab_id, const NewMirrorTab& tab) = 0;
  virtual void UpdateGroup(int group_id, const std::string& title, const std::string& color) = 0;
  // "" makes it a normal group again and clears its tabs' mirror IDs too.
  virtual void SetGroupMirrorId(int group_id, const std::string& mirror_id) = 0;
  virtual void SetTabMirrorId(int tab_id, const std::string& mirror_id) = 0;
  // Takes the tabs out of their group (right after it) and clears their mirror IDs. |group_full|: because the
  // group has kMaxMirroredTabsPerGroup tabs (tell the user).
  virtual void EjectTabs(const std::vector<int>& tab_ids, bool group_full) = 0;
};

// ------------------------------------------------------------------ the model

// What a SharedGroupsModel syncs: mirrored tab groups (the default) or the pinned tabs (SYNC-050, pinned_tabs_sync.h,
// docs/bridge/pinnedtabs.md), which reuse the model with one fixed group (kPinnedTabsGroupId) holding every pinned
// tab of the profile's normal windows.
struct MirrorModelOptions {
  // SyncMetaStore namespace prefix: "sg" gives "sg.rec", "sg.base", "sg.dirty", "sg.meta".
  std::string ns = "sg";
  // Pinned tabs:
  // - the group is never deleted (no tab pinned anywhere is an empty group, not a deleted one);
  // - a tab that leaves the group here (unpinned) leaves it on the other devices too and stays open there as a
  //   normal tab (a tombstone with keep_open); a closed tab closes there;
  // - nothing is reconciled while sync is off (records start at the first sync of the account, so the pinned tabs a
  //   device brings to its first sync are fresh and merge by page with the same tabs of the other devices);
  // - DeriveSharedGroupsView's pinned_rules.
  bool pinned = false;
};

class SharedGroupsModel {
 public:
  // |store| keeps the records and the model's own state (namespaces options.ns + ".*").
  SharedGroupsModel(std::shared_ptr<SyncMetaStore> store, AdapterEnv env, MirrorModelOptions options = {});
  ~SharedGroupsModel();
  SharedGroupsModel(const SharedGroupsModel&) = delete;
  SharedGroupsModel& operator=(const SharedGroupsModel&) = delete;

  // The browser side (null: none). Reconciling starts once it is set and SetLocalReady(true) was called (after
  // startup restored the windows; false again while the app quits).
  void SetLocal(SharedGroupsLocal* local);
  void SetLocalReady(bool ready);

  // ---- sync side (the adapter)
  // The collection runs (signed in, profile linked, type on). |sync_id| is the profile's sync ID: a different one
  // than last time (another account) starts over (local mirrored groups become normal groups).
  void AttachSync(SyncClock* clock, std::function<void(OutgoingRecord)> sink, const std::string& sync_id);
  void DetachSync();
  bool syncing() const { return attached_; }
  void ApplyRemote(std::vector<IncomingRecord> records, std::function<void(ApplyResult)> done);
  void CollectAll(std::function<void(std::vector<OutgoingRecord>)> done);

  // ---- browser side (the glue)
  // Something changed in the tab strips (debounced by the caller): reconcile now.
  void LocalChanged();
  // The user closed these mirrored tabs (mirror IDs).
  void TabsClosedByUser(const std::vector<std::string>& mirror_ids);
  enum class MirrorResult { kOk, kUnavailable, kTooMany, kAlready };
  // Marks the local group |group_id| (a group of a normal window) as mirrored.
  MirrorResult MirrorGroup(int group_id);
  // Mirroring off for the local group |group_id|: it stays here as a normal group and leaves the account; the
  // other devices close it (|close_elsewhere|) or keep it as a normal group.
  bool StopMirroring(int group_id, bool close_elsewhere);
  // How many live mirrored groups the account has (the cap is kMaxMirroredGroups).
  size_t GroupCount() const;
  bool loaded() const { return loaded_; }
  // Runs after the model attached or detached sync (status for the UI).
  void SetStatusObserver(std::function<void()> observer) { status_observer_ = std::move(observer); }

  // Tests.
  SharedGroupsView View() const { return DeriveSharedGroupsView(records_, options_.pinned); }
  const std::map<std::string, pb::PlainRecord>& records() const { return records_; }
  void set_close_delay_ms(int64_t ms) { close_delay_ms_ = ms; }

 private:
  struct TabBase {
    std::string group;  // mirror ID of its group
    std::string url;
    std::string title;
    std::string favicon_hash;
    std::string seen_url;  // the record's URL when it was last shown here (or deferred)
    int index = 0;         // among the mirrored tabs of its group
    bool operator==(const TabBase&) const = default;
  };
  struct GroupBase {
    std::string title;
    std::string color;
    bool operator==(const GroupBase&) const = default;
  };

  void OnLoaded();
  void Reconcile();
  // Step 1: local changes -> records. Returns true if it changed the local side (IDs assigned, tabs ejected).
  bool LocalToRecords(LocalMirrorState* local);
  // Step 2: the view -> local tab strips. |deferred| gets the tabs whose new URL waits.
  void ViewToLocal(std::set<std::string>* deferred);
  void UpdateBase(const LocalMirrorState& local, const std::set<std::string>& deferred);
  void ScheduleReconcile(int64_t delay_ms = 0);

  SyncStamp Stamp();
  // Stores |records_[nid]| and hands it to the engine (or keeps it dirty while sync is off).
  void Emit(const std::string& nid);
  void WriteTombstone(const std::string& nid, bool keep_open, const SyncStamp& st);
  void PruneTombstones();
  void PersistBase();
  void ResetForNewAccount();

  std::shared_ptr<SyncMetaStore> store_;
  AdapterEnv env_;
  MirrorModelOptions options_;
  std::string ns_records_, ns_base_, ns_dirty_, ns_meta_;
  SharedGroupsLocal* local_ = nullptr;
  bool local_ready_ = false;
  bool loaded_ = false;
  int loads_pending_ = 0;
  bool reconciling_ = false;
  bool reconcile_scheduled_ = false;
  int64_t close_delay_ms_ = kMirrorCloseDelayMs;

  SyncClock* clock_ = nullptr;
  std::function<void(OutgoingRecord)> sink_;
  bool attached_ = false;
  std::optional<std::string> attach_sync_id_;  // AttachSync before the store loaded
  std::vector<std::function<void()>> after_load_;

  std::map<std::string, pb::PlainRecord> records_;  // natural ID -> merged record
  std::map<std::string, TabBase> tab_base_;          // tab mirror ID -> base
  std::map<std::string, GroupBase> group_base_;      // group mirror ID -> base
  std::map<std::string, TabBase> saved_tab_base_;    // what the store has (PersistBase writes the difference)
  std::map<std::string, GroupBase> saved_group_base_;
  std::set<std::string> dirty_;                      // written while sync was off
  std::map<std::string, int64_t> pending_closes_;    // tab mirror ID -> close time (ms)
  std::string device_id_;  // last device ID (stamps while sync is off)
  std::string sync_id_;    // the profile's sync ID the records belong to
  uint64_t last_hlc_ = 0;
  std::function<void()> status_observer_;
  std::shared_ptr<bool> alive_ = std::make_shared<bool>(true);
};

// The collection adapter: |find_model| gives the profile's model (null while it is not there: the batch is not
// applied and comes again later); |sync_id| the profile's sync ID.
std::unique_ptr<CollectionAdapter> CreateSharedGroupsAdapter(std::function<SharedGroupsModel*()> find_model,
                                                             std::function<std::string()> sync_id);
// The same adapter for another collection |type| whose records the model keeps (pinned tabs: "pinnedtabs").
std::unique_ptr<CollectionAdapter> CreateMirrorModelAdapter(std::string type,
                                                            std::function<SharedGroupsModel*()> find_model,
                                                            std::function<std::string()> sync_id);

// The app's models by profile data directory (UI thread), for the adapter factory.
void RegisterSharedGroupsModel(const std::string& data_dir, SharedGroupsModel* model);
void UnregisterSharedGroupsModel(const std::string& data_dir, SharedGroupsModel* model);
SharedGroupsModel* FindSharedGroupsModel(const std::string& data_dir);

}  // namespace veyra::sync
