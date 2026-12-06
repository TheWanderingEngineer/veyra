#include "app/features/sync/collections/core/tabs_sync.h"

#include <algorithm>
#include <map>
#include <set>
#include <utility>

#include "app/features/session/core/session_sync_access.h"
#include "app/features/sync/collections/core/merge.h"
#include "app/features/sync/collections/core/sync_meta_store.h"
#include "app/features/sync/collections/core/sync_util.h"

namespace veyra::sync {
namespace {

constexpr char kNamespace[] = "tabs";

std::string TruncateUtf8(const std::string& s, size_t max) {
  if (s.size() <= max) return s;
  size_t end = max;
  while (end > 0 && (static_cast<uint8_t>(s[end]) & 0xC0) == 0x80) --end;
  return s.substr(0, end);
}

bool IsSyncableTabUrl(const std::string& url) {
  return url.size() <= kMaxSyncedTabUrlBytes && (url.rfind("https://", 0) == 0 || url.rfind("http://", 0) == 0);
}

pb::DeviceTabs BuildDeviceTabs(const session::SessionData& session, const std::string& name, int64_t now_ms) {
  pb::DeviceTabs out;
  out.device_name = TruncateUtf8(name, kMaxSyncedTabTitleBytes);
  size_t total = 0;
  for (const session::SavedWindow& w : session.windows) {
    if (out.windows.size() >= kMaxSyncedWindows || total >= kMaxSyncedTabs) break;
    pb::TabWindow win;
    std::map<int, bool> used_groups;
    // Mirrored groups are open on every device already (shared_groups_sync.h): not listed again.
    std::set<int> mirrored;
    for (const session::SavedGroup& g : w.groups) {
      if (!g.mirror_id.empty()) mirrored.insert(g.id);
    }
    for (size_t i = 0; i < w.tabs.size() && total < kMaxSyncedTabs; ++i) {
      const session::SavedTab& t = w.tabs[i];
      if (!IsSyncableTabUrl(t.url) || (t.group && mirrored.count(t.group))) continue;
      pb::Tab tab;
      tab.url = t.url;
      tab.title = TruncateUtf8(t.title, kMaxSyncedTabTitleBytes);
      tab.custom_title = TruncateUtf8(t.custom_title, kMaxSyncedTabTitleBytes);
      tab.pinned = t.pinned;
      if (t.group) {
        tab.group_id = std::to_string(t.group);
        used_groups[t.group] = true;
      }
      if (static_cast<int>(i) == w.active_index) tab.last_active_ms = now_ms;
      win.tabs.push_back(std::move(tab));
      ++total;
    }
    for (const session::SavedGroup& g : w.groups) {
      if (!used_groups.count(g.id)) continue;
      pb::TabGroup group;
      group.group_id = std::to_string(g.id);
      group.title = TruncateUtf8(g.title, kMaxSyncedTabTitleBytes);
      group.color = g.color;
      group.collapsed = g.collapsed;
      win.groups.push_back(std::move(group));
    }
    if (!win.tabs.empty()) out.windows.push_back(std::move(win));
  }
  out.updated_ms = now_ms;
  return out;
}

// Same tabs, whatever the time stamp.
bool SameTabs(const pb::DeviceTabs& a, const pb::DeviceTabs& b) {
  pb::DeviceTabs x = a, y = b;
  x.updated_ms = y.updated_ms = 0;
  for (auto* d : {&x, &y}) {
    for (pb::TabWindow& w : d->windows) {
      for (pb::Tab& t : w.tabs) t.last_active_ms = t.last_active_ms ? 1 : 0;
    }
  }
  return x == y;
}

class TabsAdapter;
std::map<std::string, TabsAdapter*>& Registry() {
  static std::map<std::string, TabsAdapter*> registry;
  return registry;
}
std::map<std::string, std::function<void()>>& Observers() {
  static std::map<std::string, std::function<void()>> observers;
  return observers;
}
void NotifyOthers(const std::string& profile_key) {
  auto it = Observers().find(profile_key);
  if (it != Observers().end() && it->second) it->second();
}

class TabsAdapter final : public CollectionAdapter {
 public:
  TabsAdapter(std::function<session::SessionSyncAccess*()> find_session, std::shared_ptr<SyncMetaStore> meta,
              std::function<std::string()> device_name, std::string profile_key, AdapterEnv env)
      : find_session_(std::move(find_session)),
        meta_(std::move(meta)),
        device_name_(std::move(device_name)),
        profile_key_(std::move(profile_key)),
        env_(std::move(env)) {
    if (!profile_key_.empty()) Registry()[profile_key_] = this;
  }
  ~TabsAdapter() override {
    *alive_ = false;
    Stop();
    auto it = Registry().find(profile_key_);
    if (it != Registry().end() && it->second == this) Registry().erase(it);
  }

  std::string type() const override { return "tabs"; }

  void Start(SyncClock* clock, std::function<void(OutgoingRecord)> sink) override {
    clock_ = clock;
    sink_ = std::move(sink);
    started_ = true;
    Load();
    Upload();
  }

  void Stop() override {
    // A debounced change goes out now (into the engine's outbox) instead of being lost.
    ++timer_generation_;
    if (started_ && sink_ && (debounce_.pending() || upload_scheduled_)) Upload();
    debounce_.Reset();
    upload_scheduled_ = false;
    started_ = false;
    sink_ = nullptr;
    if (observed_ && Session() == observed_) observed_->SetChangeObserver(nullptr);
    observed_ = nullptr;
  }

  void ApplyRemote(std::vector<IncomingRecord> records,
                   std::function<void(std::vector<OutgoingRecord>)> done) override {
    std::vector<pb::PlainRecord> decoded = DecodeIncoming(records, clock_);
    Load();
    const std::string own = clock_ ? clock_->device_id() : std::string();
    std::vector<OutgoingRecord> out;
    bool others_changed = false;
    for (pb::PlainRecord& r : decoded) {
      if (r.device_id.empty()) continue;
      if (r.device_id == own) {
        // Our own record: the server's copy is replaced if it is not what we show now.
        std::optional<pb::PlainRecord> mine = Current();
        if (mine && (!r.tabs || r.deleted || !SameTabs(*r.tabs, *mine->tabs))) {
          mine->hlc = std::max(mine->hlc, r.hlc + 1);
          last_sent_ = *mine->tabs;
          out.push_back(MakeOutgoing(own, *mine));
        }
        continue;
      }
      auto it = others_.find(r.device_id);
      if (it != others_.end() && CompareStamp(it->second.hlc, it->second.device_id, r.hlc, r.device_id) > 0) continue;
      others_changed = true;
      if (r.deleted || !r.tabs) {
        others_.erase(r.device_id);
        meta_->Erase(kNamespace, r.device_id);
      } else {
        meta_->Put(kNamespace, r.device_id, HexEncode(pb::EncodeToString(r)));
        others_[r.device_id] = std::move(r);
      }
    }
    if (others_changed) NotifyOthers(profile_key_);
    done(std::move(out));
  }

  OutgoingRecord MergeConflict(const OutgoingRecord& local, const IncomingRecord& server) override {
    // Owner-only: our record wins, with an HLC after the server's.
    pb::PlainRecord l, s;
    if (!pb::Decode(local.plain_record, &l)) return local;
    if (pb::Decode(server.plain_record, &s) && s.hlc >= l.hlc) l.hlc = s.hlc + 1;
    return MakeOutgoing(local.natural_id, l);
  }

  void CollectAll(std::function<void(std::vector<OutgoingRecord>)> done) override {
    std::vector<OutgoingRecord> out;
    if (std::optional<pb::PlainRecord> mine = Current()) {
      last_sent_ = *mine->tabs;
      out.push_back(MakeOutgoing(mine->device_id, *mine));
    }
    done(std::move(out));
  }

  std::vector<RemoteDeviceTabs> Others() const {
    std::vector<RemoteDeviceTabs> out;
    for (const auto& [id, r] : others_) out.push_back({id, *r.tabs});
    std::sort(out.begin(), out.end(), [](const RemoteDeviceTabs& a, const RemoteDeviceTabs& b) {
      if (a.tabs.updated_ms != b.tabs.updated_ms) return a.tabs.updated_ms > b.tabs.updated_ms;
      return a.device_id < b.device_id;
    });
    return out;
  }
  bool started() const { return started_; }

 private:
  session::SessionSyncAccess* Session() {
    session::SessionSyncAccess* s = find_session_ ? find_session_() : nullptr;
    if (started_ && s && s != observed_) {
      observed_ = s;
      auto alive = alive_;
      s->SetChangeObserver([this, alive] {
        if (*alive) ScheduleUpload();
      });
    }
    return s;
  }

  void Load() {
    if (loaded_ || loading_ || !meta_) return;
    loading_ = true;
    auto alive = alive_;
    meta_->Load(kNamespace, [this, alive](std::map<std::string, std::string> values) {
      if (!*alive) return;
      loading_ = false;
      loaded_ = true;
      for (const auto& [id, hex] : values) {
        std::string bytes;
        pb::PlainRecord r;
        if (others_.count(id) || !HexDecode(hex, &bytes) || !pb::Decode(bytes, &r) || !r.tabs) continue;
        others_[id] = std::move(r);
      }
      if (!others_.empty()) NotifyOthers(profile_key_);
    });
  }

  // This device's record now (nullopt without a session or device ID).
  std::optional<pb::PlainRecord> Current() {
    session::SessionSyncAccess* s = Session();
    if (!s || !clock_ || clock_->device_id().empty()) return std::nullopt;
    const SyncStamp st = MakeStamp(clock_, env_);
    pb::PlainRecord r;
    r.schema = kRecordSchema;
    r.hlc = st.hlc;
    r.device_id = st.device_id;
    r.tabs = BuildDeviceTabs(s->OpenWindows(), device_name_ ? device_name_() : std::string(), st.now_ms);
    return r;
  }

  void ScheduleUpload() {
    if (!started_) return;
    if (!env_.post_delayed) {
      // No timers (the simulation): once per UI task.
      if (upload_scheduled_) return;
      upload_scheduled_ = true;
      auto alive = alive_;
      env_.post_ui([this, alive] {
        if (!*alive) return;
        upload_scheduled_ = false;
        Upload();
      });
      return;
    }
    const int64_t delay = debounce_.OnChange(NowMs());
    if (delay >= 0) ArmTimer(delay);
  }

  int64_t NowMs() const { return env_.now_ms ? env_.now_ms() : 0; }

  void ArmTimer(int64_t delay) {
    auto alive = alive_;
    const int generation = ++timer_generation_;
    PostDelayed(env_, delay, [this, alive, generation] {
      if (!*alive || generation != timer_generation_) return;
      const int64_t next = debounce_.OnTimer(NowMs());
      if (next > 0) {
        ArmTimer(next);
      } else {
        Upload();
      }
    });
  }

  void Upload() {
    if (!started_ || !sink_) return;
    std::optional<pb::PlainRecord> mine = Current();
    if (!mine || (last_sent_ && SameTabs(*last_sent_, *mine->tabs))) return;
    last_sent_ = *mine->tabs;
    sink_(MakeOutgoing(mine->device_id, *mine));
  }

  std::function<session::SessionSyncAccess*()> find_session_;
  std::shared_ptr<SyncMetaStore> meta_;
  std::function<std::string()> device_name_;
  std::string profile_key_;
  AdapterEnv env_;
  SyncClock* clock_ = nullptr;
  std::function<void(OutgoingRecord)> sink_;
  bool started_ = false;
  bool loaded_ = false;
  bool loading_ = false;
  bool upload_scheduled_ = false;
  TabsDebounce debounce_;
  int timer_generation_ = 0;
  session::SessionSyncAccess* observed_ = nullptr;
  std::optional<pb::DeviceTabs> last_sent_;
  std::map<std::string, pb::PlainRecord> others_;
  std::shared_ptr<bool> alive_ = std::make_shared<bool>(true);
};

}  // namespace

std::unique_ptr<CollectionAdapter> CreateTabsAdapter(std::function<session::SessionSyncAccess*()> find_session,
                                                     std::shared_ptr<SyncMetaStore> meta,
                                                     std::function<std::string()> device_name, std::string profile_key,
                                                     AdapterEnv env) {
  return std::make_unique<TabsAdapter>(std::move(find_session), std::move(meta), std::move(device_name),
                                       std::move(profile_key), std::move(env));
}

int64_t TabsDebounce::OnChange(int64_t now_ms) {
  const bool running = pending();
  if (!running || now_ms < first_ms_) first_ms_ = now_ms;  // (a clock that went back starts over)
  last_ms_ = now_ms;
  return running ? -1 : kTabsQuietMs;
}

int64_t TabsDebounce::OnTimer(int64_t now_ms) {
  if (!pending()) return 0;
  const int64_t due = std::min(last_ms_ + kTabsQuietMs, first_ms_ + kTabsMaxDelayMs);
  if (now_ms >= due || now_ms < first_ms_) {
    Reset();
    return 0;
  }
  return std::min(due - now_ms, kTabsQuietMs);
}

std::vector<RemoteDeviceTabs> TabsFromOtherDevices(const std::string& profile_key) {
  auto it = Registry().find(profile_key);
  return it == Registry().end() || !it->second->started() ? std::vector<RemoteDeviceTabs>() : it->second->Others();
}

void SetOtherTabsObserver(const std::string& profile_key, std::function<void()> observer) {
  if (observer) {
    Observers()[profile_key] = std::move(observer);
  } else {
    Observers().erase(profile_key);
  }
}

}  // namespace veyra::sync
