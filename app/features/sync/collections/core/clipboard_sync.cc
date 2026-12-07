#include "app/features/sync/collections/core/clipboard_sync.h"

#include <utility>

namespace veyra::sync {

ClipboardAdapter::ClipboardAdapter(std::string profile_dir, std::function<clipshare::ClipSyncAccess*()> find_access,
                                   AdapterEnv env)
    : profile_dir_(std::move(profile_dir)), find_access_(std::move(find_access)), env_(std::move(env)) {}

ClipboardAdapter::~ClipboardAdapter() {
  *alive_ = false;
  if (started_) Stop();
}

void ClipboardAdapter::Start(SyncClock* clock, std::function<void(OutgoingRecord)> sink) {
  clock_ = clock;
  sink_ = std::move(sink);
  started_ = true;
  if (clipshare::ClipSyncAccess* access = find_access_ ? find_access_() : nullptr) {
    std::weak_ptr<bool> alive = alive_;
    access->CollectionStarted(profile_dir_, [this, alive](clipshare::ClipItem item) {
      auto a = alive.lock();
      if (a && *a) Publish(std::move(item));
    });
  }
}

void ClipboardAdapter::Stop() {
  if (!started_) return;
  started_ = false;
  sink_ = nullptr;
  if (clipshare::ClipSyncAccess* access = find_access_ ? find_access_() : nullptr) {
    access->CollectionStopped(profile_dir_);
  }
}

void ClipboardAdapter::Publish(clipshare::ClipItem item) {
  if (!started_ || !sink_ || !clock_ || clock_->device_id().empty()) return;
  item.hlc = clock_->Now();
  item.device_id = clock_->device_id();
  own_.clear();
  own_created_ms_ = item.created_ms;
  for (auto& [natural_id, record] : clipshare::ClipRecordsOf(item)) {
    own_.push_back(MakeOutgoing(natural_id, record, clipshare::kClipTtlSeconds));
  }
  // A local copy is ours now: drop what the assembler may hold for this device.
  assembler_.Forget(item.device_id);
  for (const OutgoingRecord& out : own_) sink_(out);
}

void ClipboardAdapter::ApplyRemote(std::vector<IncomingRecord> records,
                                   std::function<void(std::vector<OutgoingRecord>)> done) {
  const std::string own = clock_ ? clock_->device_id() : std::string();
  std::vector<clipshare::ClipItem> complete;
  for (const pb::PlainRecord& r : DecodeIncoming(records, clock_)) {
    if (r.deleted || !r.clipboard || (!own.empty() && r.device_id == own)) continue;
    if (auto item = assembler_.Add(r)) complete.push_back(std::move(*item));
  }
  if (!complete.empty()) {
    if (clipshare::ClipSyncAccess* access = find_access_ ? find_access_() : nullptr) {
      for (const clipshare::ClipItem& item : complete) access->RemoteItem(profile_dir_, item);
    }
  }
  done({});
}

OutgoingRecord ClipboardAdapter::MergeConflict(const OutgoingRecord& local, const IncomingRecord& server) {
  pb::PlainRecord l, s;
  if (!pb::Decode(local.plain_record, &l)) return local;
  if (!pb::Decode(server.plain_record, &s) || server.server_deleted || !clipshare::ValidClipRecord(s)) return local;
  const pb::PlainRecord merged = clipshare::MergeClipRecords(l, s);
  OutgoingRecord out = local;
  if (!(merged == l)) out = MakeOutgoing(local.natural_id, merged, clipshare::kClipTtlSeconds);
  return out;
}

void ClipboardAdapter::CollectAll(std::function<void(std::vector<OutgoingRecord>)> done) {
  const int64_t now = env_.now_ms ? env_.now_ms() : 0;
  if (own_.empty() || now - own_created_ms_ > clipshare::kClipLifetimeMs) {
    done({});
    return;
  }
  done(own_);
}

std::unique_ptr<CollectionAdapter> CreateClipboardAdapter(std::string profile_dir,
                                                          std::function<clipshare::ClipSyncAccess*()> find_access,
                                                          AdapterEnv env) {
  return std::make_unique<ClipboardAdapter>(std::move(profile_dir), std::move(find_access), std::move(env));
}

}  // namespace veyra::sync
