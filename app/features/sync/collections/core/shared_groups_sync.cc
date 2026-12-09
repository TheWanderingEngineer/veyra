#include "app/features/sync/collections/core/shared_groups_sync.h"

#include <algorithm>
#include <cstdlib>
#include <numeric>
#include <tuple>
#include <utility>

#include "app/features/sync/collections/core/merge.h"
#include "app/features/sync/collections/core/sync_meta_store.h"
#include "app/features/sync/collections/core/sync_util.h"

namespace veyra::sync {
namespace {

// SyncMetaStore namespaces of the model (MirrorModelOptions::ns + these suffixes).
constexpr char kNsRecords[] = ".rec";   // natural ID -> hex of the merged record
constexpr char kNsBase[] = ".base";     // "g"/"t" + mirror ID -> base fields
constexpr char kNsDirty[] = ".dirty";   // natural ID -> "1" (written while sync was off)
constexpr char kNsMeta[] = ".meta";     // device_id, sync_id, hlc

std::string TruncateUtf8(std::string_view s, size_t max) {
  if (s.size() <= max) return std::string(s);
  size_t end = max;
  while (end > 0 && (static_cast<uint8_t>(s[end]) & 0xC0) == 0x80) --end;
  return std::string(s.substr(0, end));
}

std::string Title(std::string_view title) { return TruncateUtf8(title, kMaxMirroredTitleBytes); }

// The URL without its #fragment (concurrent duplicates).
std::string_view PageKey(std::string_view url) {
  const size_t hash = url.find('#');
  return hash == std::string_view::npos ? url : url.substr(0, hash);
}

// FNV-1a 64: the base keeps a favicon's hash, not the image.
std::string FaviconHash(std::string_view s) {
  if (s.empty()) return {};
  uint64_t h = 1469598103934665603ULL;
  for (char c : s) {
    h ^= static_cast<uint8_t>(c);
    h *= 1099511628211ULL;
  }
  std::string bytes(8, '\0');
  for (int i = 0; i < 8; ++i) bytes[static_cast<size_t>(i)] = static_cast<char>((h >> (8 * i)) & 0xFF);
  return HexEncode(bytes);
}

std::string JoinFields(const std::vector<std::string>& fields) {
  std::string out;
  for (size_t i = 0; i < fields.size(); ++i) {
    if (i) out += ',';
    out += HexEncode(fields[i]);
  }
  return out;
}

std::vector<std::string> SplitFields(const std::string& s) {
  std::vector<std::string> out;
  size_t start = 0;
  while (start <= s.size()) {
    size_t comma = s.find(',', start);
    if (comma == std::string::npos) comma = s.size();
    std::string field;
    if (!HexDecode(std::string_view(s).substr(start, comma - start), &field)) return {};
    out.push_back(std::move(field));
    start = comma + 1;
  }
  return out;
}

std::string LwwValue(const std::optional<pb::LwwString>& v) { return v ? v->value : std::string(); }

const pb::SharedGroupItem* ItemOf(const pb::PlainRecord& r) { return r.shared_group ? &*r.shared_group : nullptr; }

bool IsLiveTabOf(const pb::PlainRecord& r, const std::string& group_id) {
  const pb::SharedGroupItem* item = ItemOf(r);
  return !r.deleted && item && !item->tab_id.empty() && item->placement && item->placement->parent_guid == group_id;
}

void SetHeader(pb::PlainRecord* r, const SyncStamp& st) {
  r->schema = std::max(r->schema, kRecordSchema);
  r->hlc = st.hlc;
  r->device_id = st.device_id;
}

NewMirrorTab ToNew(const MirroredTabView& t) { return NewMirrorTab{t.id, t.url, t.title, t.favicon}; }

// Indices of a longest strictly increasing subsequence of |seq| (as a mask).
std::vector<bool> LisMask(const std::vector<int>& seq) {
  const size_t n = seq.size();
  std::vector<bool> mask(n, false);
  if (n == 0) return mask;
  std::vector<size_t> len(n, 1), prev(n, n);
  size_t best = 0;
  for (size_t i = 0; i < n; ++i) {
    for (size_t j = 0; j < i; ++j) {
      if (seq[j] < seq[i] && len[j] + 1 > len[i]) {
        len[i] = len[j] + 1;
        prev[i] = j;
      }
    }
    if (len[i] > len[best]) best = i;
  }
  for (size_t i = best; i < n; i = prev[i]) mask[i] = true;
  return mask;
}

std::map<std::string, SharedGroupsModel*>& Registry() {
  static std::map<std::string, SharedGroupsModel*> registry;
  return registry;
}

}  // namespace

std::string MirrorGroupNaturalId(std::string_view group_id) { return "g" + std::string(group_id); }
std::string MirrorTabNaturalId(std::string_view tab_id) { return "t" + std::string(tab_id); }

std::string MirrorNaturalId(const pb::PlainRecord& record) {
  const pb::SharedGroupItem* item = ItemOf(record);
  if (!item) return {};
  if (!item->tab_id.empty()) return IsHexId(item->tab_id) ? MirrorTabNaturalId(item->tab_id) : std::string();
  if (!item->group_id.empty()) return IsHexId(item->group_id) ? MirrorGroupNaturalId(item->group_id) : std::string();
  return {};
}

bool IsMirrorableUrl(std::string_view url) {
  return !url.empty() && url.size() <= kMaxMirroredUrlBytes &&
         (url.rfind("https://", 0) == 0 || url.rfind("http://", 0) == 0);
}

bool IsMirrorableFavicon(std::string_view favicon) {
  return favicon.empty() ||
         (favicon.size() <= kMaxMirroredFaviconBytes && favicon.rfind("data:image/png;base64,", 0) == 0);
}

// ------------------------------------------------------------------ view

const MirroredGroupView* SharedGroupsView::Find(std::string_view group_id) const {
  for (const MirroredGroupView& g : groups) {
    if (g.id == group_id) return &g;
  }
  return nullptr;
}

SharedGroupsView DeriveSharedGroupsView(const std::map<std::string, pb::PlainRecord>& records, bool pinned_rules) {
  SharedGroupsView view;
  std::vector<MirroredGroupView> groups;
  for (const auto& [nid, r] : records) {
    const pb::SharedGroupItem* item = ItemOf(r);
    if (r.deleted || !item || !item->tab_id.empty() || !IsHexId(item->group_id)) continue;
    MirroredGroupView g;
    g.id = item->group_id;
    g.title = Title(LwwValue(item->title));
    g.color = LwwValue(item->color);
    g.created_ms = item->created_ms;
    groups.push_back(std::move(g));
  }
  std::sort(groups.begin(), groups.end(), [](const MirroredGroupView& a, const MirroredGroupView& b) {
    return std::tie(a.created_ms, a.id) < std::tie(b.created_ms, b.id);
  });
  if (groups.size() > kMaxMirroredGroups) groups.resize(kMaxMirroredGroups);
  std::map<std::string, size_t> index;
  for (size_t i = 0; i < groups.size(); ++i) index[groups[i].id] = i;

  struct Candidate {
    MirroredTabView tab;
    uint64_t url_hlc = 0;
    std::string url_device;
    int64_t created_ms = 0;
    // Never navigated since it was opened (its URL was written with the creating write).
    bool fresh() const { return created_ms != 0 && HlcPhysicalMs(url_hlc) == created_ms; }
  };
  std::vector<std::vector<Candidate>> per(groups.size());
  for (const auto& [nid, r] : records) {
    const pb::SharedGroupItem* item = ItemOf(r);
    if (r.deleted || !item || !IsHexId(item->tab_id) || !item->placement || !item->url) continue;
    auto g = index.find(item->placement->parent_guid);
    if (g == index.end() || !IsMirrorableUrl(item->url->value)) continue;
    Candidate c;
    c.tab.id = item->tab_id;
    c.tab.url = item->url->value;
    c.tab.title = Title(LwwValue(item->title));
    const std::string favicon = LwwValue(item->favicon);
    if (IsMirrorableFavicon(favicon)) c.tab.favicon = favicon;
    c.tab.position = item->placement->position;
    c.url_hlc = item->url->hlc;
    c.url_device = item->url->device_id;
    c.created_ms = item->created_ms;
    per[g->second].push_back(std::move(c));
  }
  for (size_t gi = 0; gi < groups.size(); ++gi) {
    std::vector<Candidate>& cands = per[gi];
    // Concurrent duplicates: the same page opened on two devices within kMirrorDuplicateWindowMs (both tabs never
    // navigated since): the later opening is hidden (decided by stamps only, so every device decides the same).
    std::vector<size_t> order(cands.size());
    std::iota(order.begin(), order.end(), size_t{0});
    std::sort(order.begin(), order.end(), [&](size_t a, size_t b) {
      return std::tie(cands[a].url_hlc, cands[a].url_device, cands[a].tab.id) <
             std::tie(cands[b].url_hlc, cands[b].url_device, cands[b].tab.id);
    });
    std::vector<size_t> kept;
    for (size_t k : order) {
      const Candidate& c = cands[k];
      bool duplicate = false;
      if (c.fresh()) {
        for (size_t w : kept) {
          const Candidate& o = cands[w];
          if (o.url_device == c.url_device || PageKey(o.tab.url) != PageKey(c.tab.url)) continue;
          // Pinned tabs: any earlier tab of another device with the same page (|kept| holds the earlier ones);
          // mirrored groups: another fresh tab opened within kMirrorDuplicateWindowMs.
          if (pinned_rules || (o.fresh() && c.created_ms - o.created_ms <= kMirrorDuplicateWindowMs &&
                               o.created_ms - c.created_ms <= kMirrorDuplicateWindowMs)) {
            view.duplicate_of[c.tab.id] = o.tab.id;
            duplicate = true;
            break;
          }
        }
      }
      if (!duplicate) kept.push_back(k);
    }
    std::vector<MirroredTabView>& tabs = groups[gi].tabs;
    for (size_t k : kept) tabs.push_back(std::move(cands[k].tab));
    std::sort(tabs.begin(), tabs.end(), [](const MirroredTabView& a, const MirroredTabView& b) {
      return std::tie(a.position, a.id) < std::tie(b.position, b.id);
    });
    if (tabs.size() > kMaxMirroredTabsPerGroup) tabs.resize(kMaxMirroredTabsPerGroup);
  }
  view.groups = std::move(groups);
  return view;
}

// ------------------------------------------------------------------ model

SharedGroupsModel::SharedGroupsModel(std::shared_ptr<SyncMetaStore> store, AdapterEnv env, MirrorModelOptions options)
    : store_(std::move(store)),
      env_(std::move(env)),
      options_(std::move(options)),
      ns_records_(options_.ns + kNsRecords),
      ns_base_(options_.ns + kNsBase),
      ns_dirty_(options_.ns + kNsDirty),
      ns_meta_(options_.ns + kNsMeta) {
  if (!store_) {
    loaded_ = true;
    return;
  }
  loads_pending_ = 4;
  auto alive = alive_;
  auto finish = [this, alive] {
    if (*alive && --loads_pending_ == 0) OnLoaded();
  };
  store_->Load(ns_records_, [this, alive, finish](std::map<std::string, std::string> values) {
    if (!*alive) return;
    for (const auto& [nid, hex] : values) {
      std::string bytes;
      pb::PlainRecord r;
      if (!HexDecode(hex, &bytes) || !pb::Decode(bytes, &r) || MirrorNaturalId(r) != nid) continue;
      records_[nid] = std::move(r);
    }
    finish();
  });
  store_->Load(ns_base_, [this, alive, finish](std::map<std::string, std::string> values) {
    if (!*alive) return;
    for (const auto& [key, value] : values) {
      const std::vector<std::string> f = SplitFields(value);
      if (key.size() < 2) continue;
      const std::string id = key.substr(1);
      if (key[0] == 'g' && f.size() == 2) {
        group_base_[id] = GroupBase{f[0], f[1]};
      } else if (key[0] == 't' && f.size() == 6) {
        TabBase b{f[0], f[1], f[2], f[3], f[4], 0};
        b.index = std::atoi(f[5].c_str());
        tab_base_[id] = std::move(b);
      }
    }
    saved_tab_base_ = tab_base_;
    saved_group_base_ = group_base_;
    finish();
  });
  store_->Load(ns_dirty_, [this, alive, finish](std::map<std::string, std::string> values) {
    if (!*alive) return;
    for (const auto& [nid, flag] : values) dirty_.insert(nid);
    finish();
  });
  store_->Load(ns_meta_, [this, alive, finish](std::map<std::string, std::string> values) {
    if (!*alive) return;
    device_id_ = values["device_id"];
    sync_id_ = values["sync_id"];
    last_hlc_ = std::strtoull(values["hlc"].c_str(), nullptr, 10);
    finish();
  });
}

SharedGroupsModel::~SharedGroupsModel() { *alive_ = false; }

void SharedGroupsModel::OnLoaded() {
  loaded_ = true;
  // Dirty entries without a record (a store edited by hand) are dropped.
  for (auto it = dirty_.begin(); it != dirty_.end();) {
    it = records_.count(*it) ? std::next(it) : dirty_.erase(it);
  }
  PruneTombstones();
  if (attach_sync_id_) {
    const std::string sid = *attach_sync_id_;
    attach_sync_id_.reset();
    attached_ = false;
    AttachSync(clock_, sink_, sid);
  }
  std::vector<std::function<void()>> after = std::move(after_load_);
  after_load_.clear();
  for (auto& f : after) f();
  ScheduleReconcile();
}

void SharedGroupsModel::SetLocal(SharedGroupsLocal* local) {
  local_ = local;
  if (local_) ScheduleReconcile();
}

void SharedGroupsModel::SetLocalReady(bool ready) {
  local_ready_ = ready;
  if (ready) ScheduleReconcile();
}

void SharedGroupsModel::AttachSync(SyncClock* clock, std::function<void(OutgoingRecord)> sink,
                                   const std::string& sync_id) {
  clock_ = clock;
  sink_ = std::move(sink);
  attached_ = true;
  if (!loaded_) {
    attach_sync_id_ = sync_id;
    if (status_observer_) status_observer_();
    return;
  }
  if (!sync_id.empty() && !sync_id_.empty() && sync_id != sync_id_) ResetForNewAccount();
  if (!sync_id.empty() && sync_id != sync_id_) {
    sync_id_ = sync_id;
    if (store_) store_->Put(ns_meta_, "sync_id", sync_id_);
  }
  if (clock_) {
    if (last_hlc_) clock_->Observe(last_hlc_);
    const std::string device = clock_->device_id();
    if (!device.empty() && device != device_id_) {
      device_id_ = device;
      if (store_) store_->Put(ns_meta_, "device_id", device_id_);
    }
  }
  // Changes made while sync was off go out now.
  const std::set<std::string> dirty = std::move(dirty_);
  dirty_.clear();
  for (const std::string& nid : dirty) {
    if (store_) store_->Erase(ns_dirty_, nid);
    auto it = records_.find(nid);
    if (it != records_.end() && sink_) sink_(MakeOutgoing(nid, it->second));
  }
  if (status_observer_) status_observer_();
  ScheduleReconcile();
}

void SharedGroupsModel::DetachSync() {
  clock_ = nullptr;
  sink_ = nullptr;
  attached_ = false;
  attach_sync_id_.reset();
  if (status_observer_) status_observer_();
}

void SharedGroupsModel::ApplyRemote(std::vector<IncomingRecord> records, std::function<void(ApplyResult)> done) {
  if (!loaded_) {
    done(ApplyResult{{}, false});
    return;
  }
  ApplyResult result;
  bool changed = false;
  for (pb::PlainRecord& r : DecodeIncoming(records, clock_)) {
    const std::string nid = MirrorNaturalId(r);
    if (nid.empty()) continue;  // not a shared group item (logged by nobody: unreadable bodies are skipped)
    auto it = records_.find(nid);
    pb::PlainRecord merged = it == records_.end() ? r : MergeSharedGroupItem(it->second, r);
    if (it == records_.end() || !(merged == it->second)) {
      changed = true;
      if (store_) store_->Put(ns_records_, nid, HexEncode(pb::EncodeToString(merged)));
    }
    if (pb::EncodeToString(merged) != pb::EncodeToString(r)) result.upload.push_back(MakeOutgoing(nid, merged));
    records_[nid] = std::move(merged);
  }
  PruneTombstones();
  done(std::move(result));
  if (changed) ScheduleReconcile();
}

void SharedGroupsModel::CollectAll(std::function<void(std::vector<OutgoingRecord>)> done) {
  if (!loaded_) {
    after_load_.push_back([this, done = std::move(done)]() mutable { CollectAll(std::move(done)); });
    return;
  }
  std::vector<OutgoingRecord> out;
  for (const auto& [nid, r] : records_) out.push_back(MakeOutgoing(nid, r));
  for (const std::string& nid : dirty_) {
    if (store_) store_->Erase(ns_dirty_, nid);
  }
  dirty_.clear();
  done(std::move(out));
}

void SharedGroupsModel::LocalChanged() { Reconcile(); }

void SharedGroupsModel::TabsClosedByUser(const std::vector<std::string>& mirror_ids) {
  const int64_t now = env_.now_ms ? env_.now_ms() : 0;
  bool any = false;
  for (const std::string& id : mirror_ids) {
    if (id.empty()) continue;
    pending_closes_[id] = now;
    any = true;
  }
  if (any) ScheduleReconcile(close_delay_ms_ > 0 ? close_delay_ms_ + 50 : 0);
}

size_t SharedGroupsModel::GroupCount() const { return View().groups.size(); }

SharedGroupsModel::MirrorResult SharedGroupsModel::MirrorGroup(int group_id) {
  if (!loaded_ || !local_ || !attached_) return MirrorResult::kUnavailable;
  for (const LocalMirrorGroup& g : local_->Snapshot().groups) {
    if (g.id == group_id) return MirrorResult::kAlready;
  }
  if (GroupCount() >= kMaxMirroredGroups) return MirrorResult::kTooMany;
  local_->SetGroupMirrorId(group_id, NewHexId());
  Reconcile();
  return MirrorResult::kOk;
}

bool SharedGroupsModel::StopMirroring(int group_id, bool close_elsewhere) {
  if (!loaded_ || !local_) return false;
  const LocalMirrorState state = local_->Snapshot();
  const LocalMirrorGroup* group = nullptr;
  for (const LocalMirrorGroup& g : state.groups) {
    if (g.id == group_id) group = &g;
  }
  if (!group) return false;
  const std::string gid = group->mirror_id;
  const SyncStamp st = Stamp();
  const bool keep = !close_elsewhere;
  std::vector<std::string> tabs;
  for (const auto& [nid, r] : records_) {
    if (IsLiveTabOf(r, gid)) tabs.push_back(nid);
  }
  for (const std::string& nid : tabs) WriteTombstone(nid, keep, st);
  WriteTombstone(MirrorGroupNaturalId(gid), keep, st);
  for (const LocalMirrorTab& t : group->tabs) {
    tab_base_.erase(t.mirror_id);
    pending_closes_.erase(t.mirror_id);
  }
  group_base_.erase(gid);
  local_->SetGroupMirrorId(group_id, "");
  PersistBase();
  return true;
}

// ------------------------------------------------------------------ reconcile

void SharedGroupsModel::ScheduleReconcile(int64_t delay_ms) {
  auto alive = alive_;
  if (delay_ms > 0) {
    PostDelayed(env_, delay_ms, [this, alive] {
      if (*alive) Reconcile();
    });
    return;
  }
  if (reconcile_scheduled_ || !env_.post_ui) return;
  reconcile_scheduled_ = true;
  env_.post_ui([this, alive] {
    if (!*alive) return;
    reconcile_scheduled_ = false;
    Reconcile();
  });
}

void SharedGroupsModel::Reconcile() {
  if (!loaded_ || !local_ || !local_ready_ || reconciling_) return;
  // Pinned tabs: nothing is written or applied while sync is off (MirrorModelOptions::pinned); local changes made
  // meanwhile are found against the base at the next reconcile.
  if (options_.pinned && !attached_) return;
  reconciling_ = true;
  LocalMirrorState local = local_->Snapshot();
  LocalToRecords(&local);
  std::set<std::string> deferred;
  ViewToLocal(&deferred);
  UpdateBase(local_->Snapshot(), deferred);
  reconciling_ = false;
  if (!pending_closes_.empty() && close_delay_ms_ > 0) ScheduleReconcile(close_delay_ms_);
}

bool SharedGroupsModel::LocalToRecords(LocalMirrorState* local) {
  bool changed_local = false;
  std::optional<SyncStamp> stamp;
  auto st = [&]() -> const SyncStamp& {
    if (!stamp) stamp = Stamp();
    return *stamp;
  };
  const int64_t now = env_.now_ms ? env_.now_ms() : 0;
  std::set<std::string> touched;           // records to emit at the end
  std::set<std::string> emptied_groups;   // groups whose tabs this round closed

  // 0. The same mirror ID on two local groups (part of a group moved to another window, a startup race): the one
  // with the most tabs keeps it, the others become normal groups (nothing is closed anywhere).
  {
    std::map<std::string, size_t> best;
    for (size_t i = 0; i < local->groups.size(); ++i) {
      auto [it, inserted] = best.emplace(local->groups[i].mirror_id, i);
      if (!inserted && local->groups[i].tabs.size() > local->groups[it->second].tabs.size()) it->second = i;
    }
    std::vector<LocalMirrorGroup> unique;
    for (size_t i = 0; i < local->groups.size(); ++i) {
      if (best[local->groups[i].mirror_id] == i) {
        unique.push_back(std::move(local->groups[i]));
      } else {
        local_->SetGroupMirrorId(local->groups[i].id, "");
        changed_local = true;
      }
    }
    local->groups = std::move(unique);
  }

  std::set<std::string> bound;
  for (const LocalMirrorGroup& g : local->groups) {
    for (const LocalMirrorTab& t : g.tabs) {
      if (!t.mirror_id.empty()) bound.insert(t.mirror_id);
    }
  }
  for (const LocalMirrorTab& t : local->strays) bound.insert(t.mirror_id);

  auto close_tab_record = [&](const std::string& mirror_id, bool keep_open) {
    const std::string nid = MirrorTabNaturalId(mirror_id);
    auto r = records_.find(nid);
    if (r == records_.end() || r->second.deleted) return;
    if (const pb::SharedGroupItem* item = ItemOf(r->second); item && item->placement) {
      emptied_groups.insert(item->placement->parent_guid);
    }
    WriteTombstone(nid, keep_open, st());
  };

  // 1. Tabs the user closed (a while ago: a tab reopened with the same ID was moved, not closed).
  for (auto it = pending_closes_.begin(); it != pending_closes_.end();) {
    if (now - it->second < close_delay_ms_) {
      ++it;
      continue;
    }
    if (!bound.count(it->first)) close_tab_record(it->first, false);
    it = pending_closes_.erase(it);
  }

  // 2. Tabs that left a mirrored group here (dragged out, pinned, ungrouped): closed on the other devices, kept
  // here as normal tabs. Pinned tabs (unpinned here): unpinned on the other devices, kept open there too.
  for (const LocalMirrorTab& t : local->strays) {
    if (tab_base_.count(t.mirror_id)) close_tab_record(t.mirror_id, options_.pinned);
    local_->SetTabMirrorId(t.id, "");
    changed_local = true;
  }
  local->strays.clear();

  // 3. Groups and their tabs.
  for (LocalMirrorGroup& g : local->groups) {
    const std::string& gid = g.mirror_id;
    const std::string gnid = MirrorGroupNaturalId(gid);
    auto grec = records_.find(gnid);
    if (grec == records_.end()) {
      // Marked "Mirror on all devices" here (or a store that lost it): a new group record.
      pb::PlainRecord r;
      SetHeader(&r, st());
      pb::SharedGroupItem& item = r.shared_group.emplace();
      item.group_id = gid;
      item.title = Lww(Title(g.title), st().hlc, st().device_id);
      item.color = Lww(g.color, st().hlc, st().device_id);
      item.created_ms = HlcPhysicalMs(st().hlc);
      records_[gnid] = std::move(r);
      touched.insert(gnid);
    } else if (grec->second.deleted) {
      continue;  // ViewToLocal closes it or keeps it as a normal group.
    } else if (auto b = group_base_.find(gid); b != group_base_.end()) {
      pb::PlainRecord r = grec->second;
      pb::SharedGroupItem& item = *r.shared_group;
      bool dirty = false;
      if (g.title != b->second.title && Title(g.title) != LwwValue(item.title)) {
        item.title = Lww(Title(g.title), st().hlc, st().device_id);
        dirty = true;
      }
      if (g.color != b->second.color && g.color != LwwValue(item.color)) {
        item.color = Lww(g.color, st().hlc, st().device_id);
        dirty = true;
      }
      if (dirty) {
        SetHeader(&r, st());
        grec->second = std::move(r);
        touched.insert(gnid);
      }
    }

    size_t count = 0;
    for (const auto& [nid, r] : records_) count += IsLiveTabOf(r, gid) ? 1 : 0;
    std::vector<int> eject;
    struct Slot {
      std::string id;
      bool needs_position = false;
    };
    std::vector<Slot> slots;
    auto new_tab_record = [&](const LocalMirrorTab& t) {
      pb::PlainRecord r;
      SetHeader(&r, st());
      pb::SharedGroupItem& item = r.shared_group.emplace();
      item.tab_id = t.mirror_id;
      item.url = Lww(t.url, st().hlc, st().device_id);
      item.title = Lww(Title(t.title), st().hlc, st().device_id);
      if (!t.favicon.empty() && IsMirrorableFavicon(t.favicon)) item.favicon = Lww(t.favicon, st().hlc, st().device_id);
      item.created_ms = HlcPhysicalMs(st().hlc);
      const std::string nid = MirrorTabNaturalId(t.mirror_id);
      records_[nid] = std::move(r);
      touched.insert(nid);
      slots.push_back({t.mirror_id, true});
      ++count;
    };
    for (LocalMirrorTab& t : g.tabs) {
      if (t.mirror_id.empty()) {
        // A tab opened in or moved into the group here: mirrored once it shows a web page.
        if (!IsMirrorableUrl(t.url)) continue;
        if (count >= kMaxMirroredTabsPerGroup) {
          eject.push_back(t.id);
          continue;
        }
        t.mirror_id = NewHexId();
        local_->SetTabMirrorId(t.id, t.mirror_id);
        changed_local = true;
        new_tab_record(t);
        continue;
      }
      const std::string nid = MirrorTabNaturalId(t.mirror_id);
      auto rec = records_.find(nid);
      if (rec == records_.end()) {
        // Bound, but the store does not know it (a reset store): written again with its ID.
        if (!IsMirrorableUrl(t.url)) {
          local_->SetTabMirrorId(t.id, "");
          changed_local = true;
          t.mirror_id.clear();
          continue;
        }
        new_tab_record(t);
        continue;
      }
      if (rec->second.deleted) continue;  // ViewToLocal closes it.
      pb::PlainRecord r = rec->second;
      pb::SharedGroupItem& item = *r.shared_group;
      const std::string rec_url = LwwValue(item.url);
      bool dirty = false;
      bool needs_position = false;
      auto b = tab_base_.find(t.mirror_id);
      if (b != tab_base_.end()) {
        if (t.url != b->second.url && IsMirrorableUrl(t.url) && t.url != rec_url) {
          // Navigated here: the URL, and the page's title and icon with it.
          item.url = Lww(t.url, st().hlc, st().device_id);
          item.title = Lww(Title(t.title), st().hlc, st().device_id);
          if (IsMirrorableFavicon(t.favicon)) item.favicon = Lww(t.favicon, st().hlc, st().device_id);
          dirty = true;
        } else if (t.url == rec_url) {
          if (t.title != b->second.title && Title(t.title) != LwwValue(item.title)) {
            item.title = Lww(Title(t.title), st().hlc, st().device_id);
            dirty = true;
          }
          if (FaviconHash(t.favicon) != b->second.favicon_hash && IsMirrorableFavicon(t.favicon) &&
              t.favicon != LwwValue(item.favicon)) {
            item.favicon = Lww(t.favicon, st().hlc, st().device_id);
            dirty = true;
          }
        }
        if (b->second.group != gid) needs_position = true;  // moved here from another mirrored group
      }
      if (dirty) {
        SetHeader(&r, st());
        rec->second = std::move(r);
        touched.insert(nid);
      }
      const pb::Placement* p = rec->second.shared_group->placement ? &*rec->second.shared_group->placement : nullptr;
      if (needs_position || (p && p->parent_guid == gid)) {
        // A position that is not valid (another client) is written anew.
        slots.push_back({t.mirror_id, needs_position || !IsValidPosition(p->position)});
      }
      // Bound here but placed in another group by the records, without a local move: the view wins (ViewToLocal).
    }
    if (!eject.empty()) {
      local_->EjectTabs(eject, true);
      changed_local = true;
    }

    // Local reorder: the tabs whose order differs from the base order (outside a longest increasing run) move.
    std::vector<size_t> with_base;
    std::vector<int> seq;
    for (size_t k = 0; k < slots.size(); ++k) {
      if (slots[k].needs_position) continue;
      auto b = tab_base_.find(slots[k].id);
      if (b == tab_base_.end() || b->second.group != gid) continue;
      with_base.push_back(k);
      seq.push_back(b->second.index);
    }
    const std::vector<bool> lis = LisMask(seq);
    for (size_t j = 0; j < with_base.size(); ++j) {
      if (!lis[j]) slots[with_base[j]].needs_position = true;
    }

    // New positions between the neighbours (left to right, so each one is after the previous).
    auto position_of = [&](const std::string& id) -> std::string {
      const pb::PlainRecord& r = records_[MirrorTabNaturalId(id)];
      return r.shared_group && r.shared_group->placement ? r.shared_group->placement->position : std::string();
    };
    std::string left;
    for (size_t k = 0; k < slots.size(); ++k) {
      if (!slots[k].needs_position) {
        const std::string p = position_of(slots[k].id);
        if (left.empty() || p > left) left = p;
        continue;
      }
      std::string right;
      for (size_t m = k + 1; m < slots.size(); ++m) {
        if (slots[m].needs_position) continue;
        const std::string p = position_of(slots[m].id);
        if (p > left) {
          right = p;
          break;
        }
      }
      const std::string pos = PositionBetween(left, right);
      const std::string nid = MirrorTabNaturalId(slots[k].id);
      pb::PlainRecord& r = records_[nid];
      pb::Placement placement;
      placement.parent_guid = gid;
      placement.position = pos;
      placement.hlc = st().hlc;
      placement.device_id = st().device_id;
      r.shared_group->placement = std::move(placement);
      SetHeader(&r, st());
      touched.insert(nid);
      left = pos;
    }
  }

  // 4. A group whose last tabs were closed here and that is not open here any more is deleted everywhere (never the
  // pinned tabs' group).
  if (options_.pinned) emptied_groups.clear();
  std::set<std::string> local_groups;
  for (const LocalMirrorGroup& g : local->groups) local_groups.insert(g.mirror_id);
  for (const std::string& gid : emptied_groups) {
    if (local_groups.count(gid)) continue;
    auto grec = records_.find(MirrorGroupNaturalId(gid));
    if (grec == records_.end() || grec->second.deleted) continue;
    bool live = false;
    for (const auto& [nid, r] : records_) live = live || IsLiveTabOf(r, gid);
    if (!live) WriteTombstone(MirrorGroupNaturalId(gid), false, st());
  }

  for (const std::string& nid : touched) Emit(nid);
  return changed_local;
}

void SharedGroupsModel::ViewToLocal(std::set<std::string>* deferred) {
  const SharedGroupsView view = View();
  LocalMirrorState local = local_->Snapshot();

  auto close_or_eject = [&](const LocalMirrorTab& t) {
    // The tab the user is on is never closed under them: it leaves the group and stays.
    if (t.active) {
      local_->EjectTabs({t.id}, false);
    } else {
      local_->CloseTab(t.id);
    }
  };

  // a. Concurrent duplicates: a local tab bound to a hidden duplicate takes over the kept tab's ID (it shows the
  // same page), or closes if that tab is here already; the hidden one is deleted.
  if (!view.duplicate_of.empty()) {
    std::map<std::string, int> bound;
    for (const LocalMirrorGroup& g : local.groups) {
      for (const LocalMirrorTab& t : g.tabs) {
        if (!t.mirror_id.empty()) bound[t.mirror_id] = t.id;
      }
    }
    bool any = false;
    for (const LocalMirrorGroup& g : local.groups) {
      for (const LocalMirrorTab& t : g.tabs) {
        auto dup = view.duplicate_of.find(t.mirror_id);
        if (dup == view.duplicate_of.end()) continue;
        any = true;
        WriteTombstone(MirrorTabNaturalId(t.mirror_id), false, Stamp());
        if (!bound.count(dup->second)) {
          local_->SetTabMirrorId(t.id, dup->second);
          bound[dup->second] = t.id;
        } else {
          close_or_eject(t);
        }
      }
    }
    if (any) local = local_->Snapshot();
  }

  std::set<std::string> shown_anywhere;
  for (const MirroredGroupView& vg : view.groups) {
    for (const MirroredTabView& vt : vg.tabs) shown_anywhere.insert(vt.id);
  }

  // b. Every group of the view with tabs is open here, with the same tabs in the same order.
  for (const MirroredGroupView& vg : view.groups) {
    local = local_->Snapshot();
    const LocalMirrorGroup* lg = nullptr;
    for (const LocalMirrorGroup& g : local.groups) {
      if (g.mirror_id == vg.id) lg = &g;
    }
    if (!lg) {
      if (vg.tabs.empty() || !local.has_window) continue;
      // Tabs of this group that are open here in another mirrored group (moved into it on another device): the
      // new group gets its own copy and the old one goes (the tab the user is on leaves its group and stays), so
      // one ID is never bound twice.
      std::set<std::string> ids;
      for (const MirroredTabView& vt : vg.tabs) ids.insert(vt.id);
      for (const LocalMirrorGroup& g : local.groups) {
        for (const LocalMirrorTab& t : g.tabs) {
          if (ids.count(t.mirror_id)) close_or_eject(t);
        }
      }
      std::vector<NewMirrorTab> tabs;
      for (const MirroredTabView& vt : vg.tabs) {
        if (!pending_closes_.count(vt.id)) tabs.push_back(ToNew(vt));  // closed here, the close not written yet
      }
      if (!tabs.empty()) local_->CreateGroup(vg.id, vg.title, vg.color, tabs);
      continue;
    }
    const LocalMirrorGroup group = *lg;  // (the snapshot is replaced below)
    if (group.title != vg.title || group.color != vg.color) local_->UpdateGroup(group.id, vg.title, vg.color);

    std::map<std::string, std::pair<int, int>> where;  // mirror ID -> (local group, local tab)
    for (const LocalMirrorGroup& g : local.groups) {
      for (const LocalMirrorTab& t : g.tabs) {
        if (!t.mirror_id.empty()) where[t.mirror_id] = {g.id, t.id};
      }
    }
    std::set<std::string> shown;
    for (size_t i = 0; i < vg.tabs.size(); ++i) {
      const MirroredTabView& vt = vg.tabs[i];
      shown.insert(vt.id);
      auto w = where.find(vt.id);
      if (w == where.end()) {
        // Closed here a moment ago (its close is written after kMirrorCloseDelayMs): not opened again.
        if (pending_closes_.count(vt.id)) continue;
        local_->AddTab(group.id, static_cast<int>(i), ToNew(vt));
      } else if (w->second.first != group.id) {
        local_->MoveTab(w->second.second, group.id, static_cast<int>(i));
      }
    }
    for (const LocalMirrorTab& t : group.tabs) {
      if (t.mirror_id.empty() || shown.count(t.mirror_id) || shown_anywhere.count(t.mirror_id)) continue;
      auto rec = records_.find(MirrorTabNaturalId(t.mirror_id));
      if (rec == records_.end()) continue;
      const pb::SharedGroupItem* item = ItemOf(rec->second);
      if (rec->second.deleted && item && item->keep_open && options_.pinned) {
        // Unpinned on another device: unpinned here too, and it stays open.
        local_->EjectTabs({t.id}, false);
        continue;
      }
      if (rec->second.deleted && item && item->keep_open) {
        // Its old group stopped mirroring ("keep it") while the tab was moved into this live group: it stays here
        // and joins this group as a new tab (a new ID at the next reconcile).
        local_->SetTabMirrorId(t.id, "");
        ScheduleReconcile();
        continue;
      }
      close_or_eject(t);  // closed elsewhere, or its group is gone
    }

    // Order: the mirrored tabs take the view's order in the slots they occupy (other tabs stay put).
    local = local_->Snapshot();
    lg = nullptr;
    for (const LocalMirrorGroup& g : local.groups) {
      if (g.mirror_id == vg.id) lg = &g;
    }
    if (!lg) continue;
    std::vector<int> seq;
    std::vector<size_t> slots;
    std::map<std::string, int> local_of;
    for (size_t j = 0; j < lg->tabs.size(); ++j) {
      seq.push_back(lg->tabs[j].id);
      if (shown.count(lg->tabs[j].mirror_id)) {
        slots.push_back(j);
        local_of[lg->tabs[j].mirror_id] = lg->tabs[j].id;
      }
    }
    std::vector<int> desired;
    for (const MirroredTabView& vt : vg.tabs) {
      auto it = local_of.find(vt.id);
      if (it != local_of.end()) desired.push_back(it->second);
    }
    std::vector<int> target = seq;
    for (size_t k = 0; k < slots.size() && k < desired.size(); ++k) target[slots[k]] = desired[k];
    for (size_t j = 0; j < target.size(); ++j) {
      if (seq[j] == target[j]) continue;
      local_->MoveTab(target[j], lg->id, static_cast<int>(j));
      seq.erase(std::find(seq.begin(), seq.end(), target[j]));
      seq.insert(seq.begin() + static_cast<std::ptrdiff_t>(j), target[j]);
    }

    // URL, title, favicon.
    std::map<std::string, const MirroredTabView*> by_id;
    for (const MirroredTabView& vt : vg.tabs) by_id[vt.id] = &vt;
    for (const LocalMirrorTab& t : lg->tabs) {
      auto v = by_id.find(t.mirror_id);
      if (v == by_id.end()) continue;
      const MirroredTabView& vt = *v->second;
      auto b = tab_base_.find(vt.id);
      const bool remote_changed = b == tab_base_.end() || vt.url != b->second.seen_url;
      if (vt.url != t.url) {
        // A new URL from another device (not when the record only still has the URL this tab left for a page
        // that is not mirrored, like veyra://settings).
        if (remote_changed && !local_->Navigate(t.id, ToNew(vt))) deferred->insert(vt.id);
      } else if (t.sleeping && (vt.title != t.title || (!vt.favicon.empty() && vt.favicon != t.favicon))) {
        local_->Navigate(t.id, ToNew(vt));  // the placeholder's title and icon
      }
    }
  }

  // c. Local mirrored groups the view no longer has: deleted on another device (closed here too, or kept as a
  // normal group), or a live group beyond the group cap (two devices mirrored a group at the same time while the
  // account had kMaxMirroredGroups - 1): the newest stops mirroring and stays here as a normal group, like "Stop
  // mirroring, keep it" (every device decides the same from the records).
  local = local_->Snapshot();
  for (const LocalMirrorGroup& g : local.groups) {
    if (view.Find(g.mirror_id)) continue;
    auto rec = records_.find(MirrorGroupNaturalId(g.mirror_id));
    if (rec == records_.end()) continue;
    if (!rec->second.deleted) {
      if (view.groups.size() >= kMaxMirroredGroups) StopMirroring(g.id, /*close_elsewhere=*/false);
      continue;
    }
    const pb::SharedGroupItem* item = ItemOf(rec->second);
    if (!(item && item->keep_open)) {
      for (const LocalMirrorTab& t : g.tabs) {
        if (!t.mirror_id.empty()) close_or_eject(t);
      }
    }
    local_->SetGroupMirrorId(g.id, "");
  }
}

void SharedGroupsModel::UpdateBase(const LocalMirrorState& local, const std::set<std::string>& deferred) {
  std::map<std::string, std::string> view_url;
  for (const MirroredGroupView& g : View().groups) {
    for (const MirroredTabView& t : g.tabs) view_url[t.id] = t.url;
  }
  std::map<std::string, TabBase> tabs;
  std::map<std::string, GroupBase> groups;
  for (const LocalMirrorGroup& g : local.groups) {
    groups[g.mirror_id] = GroupBase{g.title, g.color};
    int index = 0;
    for (const LocalMirrorTab& t : g.tabs) {
      if (t.mirror_id.empty()) continue;
      TabBase b{g.mirror_id, t.url, t.title, FaviconHash(t.favicon), std::string(), index++};
      auto old = tab_base_.find(t.mirror_id);
      auto v = view_url.find(t.mirror_id);
      if (!deferred.count(t.mirror_id) && v != view_url.end()) {
        b.seen_url = v->second;
      } else if (old != tab_base_.end()) {
        b.seen_url = old->second.seen_url;
      }
      tabs[t.mirror_id] = std::move(b);
    }
  }
  tab_base_ = std::move(tabs);
  group_base_ = std::move(groups);
  PersistBase();
}

void SharedGroupsModel::PersistBase() {
  if (!store_) return;
  for (const auto& [id, b] : tab_base_) {
    auto s = saved_tab_base_.find(id);
    if (s != saved_tab_base_.end() && s->second == b) continue;
    store_->Put(ns_base_, "t" + id,
                JoinFields({b.group, b.url, b.title, b.favicon_hash, b.seen_url, std::to_string(b.index)}));
  }
  for (const auto& [id, b] : saved_tab_base_) {
    if (!tab_base_.count(id)) store_->Erase(ns_base_, "t" + id);
  }
  for (const auto& [id, b] : group_base_) {
    auto s = saved_group_base_.find(id);
    if (s != saved_group_base_.end() && s->second == b) continue;
    store_->Put(ns_base_, "g" + id, JoinFields({b.title, b.color}));
  }
  for (const auto& [id, b] : saved_group_base_) {
    if (!group_base_.count(id)) store_->Erase(ns_base_, "g" + id);
  }
  saved_tab_base_ = tab_base_;
  saved_group_base_ = group_base_;
}

// ------------------------------------------------------------------ records

SyncStamp SharedGroupsModel::Stamp() {
  SyncStamp s;
  s.now_ms = env_.now_ms ? env_.now_ms() : 0;
  if (clock_) {
    s.hlc = clock_->Now();
    s.device_id = clock_->device_id();
  } else {
    // Sync is off: a local HLC after everything this model wrote or saw; uploaded at the next AttachSync.
    const uint64_t physical = HlcFromMs(s.now_ms);
    s.hlc = physical > last_hlc_ ? physical : last_hlc_ + 1;
    s.device_id = device_id_;
  }
  if (s.hlc > last_hlc_) {
    last_hlc_ = s.hlc;
    if (store_) store_->Put(ns_meta_, "hlc", std::to_string(last_hlc_));
  }
  return s;
}

void SharedGroupsModel::Emit(const std::string& nid) {
  auto it = records_.find(nid);
  if (it == records_.end()) return;
  if (store_) store_->Put(ns_records_, nid, HexEncode(pb::EncodeToString(it->second)));
  if (attached_ && sink_) {
    sink_(MakeOutgoing(nid, it->second));
  } else if (dirty_.insert(nid).second && store_) {
    store_->Put(ns_dirty_, nid, "1");
  }
}

void SharedGroupsModel::WriteTombstone(const std::string& nid, bool keep_open, const SyncStamp& st) {
  auto it = records_.find(nid);
  if (it == records_.end() || it->second.deleted) return;
  const pb::SharedGroupItem* old = ItemOf(it->second);
  pb::PlainRecord t;
  SetHeader(&t, st);
  t.deleted = true;
  pb::SharedGroupItem& item = t.shared_group.emplace();
  if (old) {
    item.group_id = old->group_id;
    item.tab_id = old->tab_id;
  }
  item.keep_open = keep_open;
  it->second = std::move(t);
  Emit(nid);
}

void SharedGroupsModel::PruneTombstones() {
  const int64_t now = env_.now_ms ? env_.now_ms() : 0;
  for (auto it = records_.begin(); it != records_.end();) {
    if (it->second.deleted && HlcPhysicalMs(it->second.hlc) + kTombstoneRetentionMs < now) {
      if (store_) store_->Erase(ns_records_, it->first);
      if (dirty_.erase(it->first) && store_) store_->Erase(ns_dirty_, it->first);
      it = records_.erase(it);
    } else {
      ++it;
    }
  }
}

void SharedGroupsModel::ResetForNewAccount() {
  // Another account: the groups stay here as normal groups; nothing of the old account goes to the new one.
  if (local_) {
    const LocalMirrorState state = local_->Snapshot();
    for (const LocalMirrorGroup& g : state.groups) local_->SetGroupMirrorId(g.id, "");
    for (const LocalMirrorTab& t : state.strays) local_->SetTabMirrorId(t.id, "");
  }
  for (const auto& [nid, r] : records_) {
    if (store_) store_->Erase(ns_records_, nid);
  }
  for (const std::string& nid : dirty_) {
    if (store_) store_->Erase(ns_dirty_, nid);
  }
  records_.clear();
  dirty_.clear();
  pending_closes_.clear();
  tab_base_.clear();
  group_base_.clear();
  PersistBase();
}

// ------------------------------------------------------------------ adapter

namespace {

class SharedGroupsAdapter final : public CollectionAdapter {
 public:
  SharedGroupsAdapter(std::string type, std::function<SharedGroupsModel*()> find_model,
                      std::function<std::string()> sync_id)
      : type_(std::move(type)), find_model_(std::move(find_model)), sync_id_(std::move(sync_id)) {}
  ~SharedGroupsAdapter() override { Stop(); }

  std::string type() const override { return type_; }

  void Start(SyncClock* clock, std::function<void(OutgoingRecord)> sink) override {
    clock_ = clock;
    sink_ = std::move(sink);
    started_ = true;
    Attach();
  }

  void Stop() override {
    if (attached_to_ && Model() == attached_to_) attached_to_->DetachSync();
    attached_to_ = nullptr;
    started_ = false;
    clock_ = nullptr;
    sink_ = nullptr;
  }

  void ApplyRemoteResult(std::vector<IncomingRecord> records, std::function<void(ApplyResult)> done) override {
    Attach();
    SharedGroupsModel* model = Model();
    if (!model) {
      done(ApplyResult{{}, false});  // The profile's model is not there (yet): again later.
      return;
    }
    model->ApplyRemote(std::move(records), std::move(done));
  }

  OutgoingRecord MergeConflict(const OutgoingRecord& local, const IncomingRecord& server) override {
    pb::PlainRecord l, s;
    if (!pb::Decode(local.plain_record, &l) || !pb::Decode(server.plain_record, &s)) return local;
    if (server.server_deleted) s.deleted = true;
    if (MirrorNaturalId(s) != local.natural_id) return local;
    return MakeOutgoing(local.natural_id, MergeSharedGroupItem(l, s));
  }

  void CollectAll(std::function<void(std::vector<OutgoingRecord>)> done) override {
    Attach();
    SharedGroupsModel* model = Model();
    if (!model) {
      done({});
      return;
    }
    model->CollectAll(std::move(done));
  }

 private:
  SharedGroupsModel* Model() const { return find_model_ ? find_model_() : nullptr; }

  void Attach() {
    if (!started_) return;
    SharedGroupsModel* model = Model();
    if (!model || model == attached_to_) return;
    attached_to_ = model;
    auto sink = sink_;
    model->AttachSync(clock_, std::move(sink), sync_id_ ? sync_id_() : std::string());
  }

  std::string type_;
  std::function<SharedGroupsModel*()> find_model_;
  std::function<std::string()> sync_id_;
  SyncClock* clock_ = nullptr;
  std::function<void(OutgoingRecord)> sink_;
  bool started_ = false;
  SharedGroupsModel* attached_to_ = nullptr;
};

}  // namespace

std::unique_ptr<CollectionAdapter> CreateSharedGroupsAdapter(std::function<SharedGroupsModel*()> find_model,
                                                             std::function<std::string()> sync_id) {
  return std::make_unique<SharedGroupsAdapter>("sharedgroups", std::move(find_model), std::move(sync_id));
}

std::unique_ptr<CollectionAdapter> CreateMirrorModelAdapter(std::string type,
                                                            std::function<SharedGroupsModel*()> find_model,
                                                            std::function<std::string()> sync_id) {
  return std::make_unique<SharedGroupsAdapter>(std::move(type), std::move(find_model), std::move(sync_id));
}

void RegisterSharedGroupsModel(const std::string& data_dir, SharedGroupsModel* model) {
  Registry()[data_dir] = model;
}

void UnregisterSharedGroupsModel(const std::string& data_dir, SharedGroupsModel* model) {
  auto it = Registry().find(data_dir);
  if (it != Registry().end() && it->second == model) Registry().erase(it);
}

SharedGroupsModel* FindSharedGroupsModel(const std::string& data_dir) {
  auto it = Registry().find(data_dir);
  return it == Registry().end() ? nullptr : it->second;
}

}  // namespace veyra::sync
