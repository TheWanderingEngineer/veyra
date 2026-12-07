// The "clipboard" collection (universal clipboard, SYNC-019; docs/SYNC_PROTOCOL.md 13, 13.1): per profile,
// "clipboard_<sync id>", PlainRecord.clipboard = 20. Rules (record layout, validation, merge, reassembly):
// app/features/clipshare/core/clip_rules.h. The adapter keeps no store: a device's latest copy lives in memory (and
// on the server for kClipTtlSeconds), and the universal clipboard service (ClipSyncAccess) decides what reaches the
// system clipboard.
//
//  - Start: registers the profile with ClipSyncAccess; a published copy becomes its head + chunk records, stamped
//    with one HLC, uploaded with ttl_seconds = kClipTtlSeconds (overwriting this device's previous copy).
//  - ApplyRemote: other devices' records go through a ClipAssembler; each complete item is handed to
//    ClipSyncAccess::RemoteItem. This device's own records and tombstones (expired records) are ignored. Nothing is
//    uploaded back.
//  - MergeConflict: last writer wins by (hlc, device_id).
//  - CollectAll (first sync, reset): this device's latest copy while it is younger than kClipLifetimeMs.
//
// Threading: UI thread.

#pragma once

#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "app/features/clipshare/core/clip_rules.h"
#include "app/features/clipshare/core/clip_sync_access.h"
#include "app/features/sync/collection_adapter.h"
#include "app/features/sync/collections/core/adapter_env.h"

namespace veyra::sync {

class ClipboardAdapter : public CollectionAdapter {
 public:
  ClipboardAdapter(std::string profile_dir, std::function<clipshare::ClipSyncAccess*()> find_access, AdapterEnv env);
  ~ClipboardAdapter() override;

  std::string type() const override { return "clipboard"; }
  void Start(SyncClock* clock, std::function<void(OutgoingRecord)> sink) override;
  void Stop() override;
  void ApplyRemote(std::vector<IncomingRecord> records,
                   std::function<void(std::vector<OutgoingRecord>)> done) override;
  OutgoingRecord MergeConflict(const OutgoingRecord& local, const IncomingRecord& server) override;
  void CollectAll(std::function<void(std::vector<OutgoingRecord>)> done) override;

  // Stamps and uploads |item| (also called by the service through the registered publish callback).
  void Publish(clipshare::ClipItem item);

 private:
  std::string profile_dir_;
  std::function<clipshare::ClipSyncAccess*()> find_access_;
  AdapterEnv env_;
  SyncClock* clock_ = nullptr;
  std::function<void(OutgoingRecord)> sink_;
  bool started_ = false;
  clipshare::ClipAssembler assembler_;
  std::vector<OutgoingRecord> own_;  // this device's latest copy (chunks, then head)
  int64_t own_created_ms_ = 0;
  std::shared_ptr<bool> alive_ = std::make_shared<bool>(true);
};

std::unique_ptr<CollectionAdapter> CreateClipboardAdapter(std::string profile_dir,
                                                          std::function<clipshare::ClipSyncAccess*()> find_access,
                                                          AdapterEnv env);

}  // namespace veyra::sync
