// What the collection adapters need from their surroundings, injected so the same adapters run
// in the app (CEF UI thread, store DB threads) and in the unit tests and simulation
// (synchronous, single thread).

#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "app/features/sync/collection_adapter.h"
#include "app/features/sync/collections/core/plain_record.h"

namespace veyra::sync {

struct AdapterEnv {
  // Runs a task on the UI thread (later; in tests it may run right away).
  std::function<void(std::function<void()>)> post_ui;
  // Wall clock, ms since the Unix epoch.
  std::function<int64_t()> now_ms;
  // Runs a task on the UI thread after |delay_ms| (debounces). Optional: without it, post_ui.
  std::function<void(int64_t delay_ms, std::function<void()>)> post_delayed;
};

inline void PostDelayed(const AdapterEnv& env, int64_t delay_ms, std::function<void()> task) {
  if (env.post_delayed) {
    env.post_delayed(delay_ms, std::move(task));
  } else if (env.post_ui) {
    env.post_ui(std::move(task));
  }
}

// One batch of local work: the HLC every change in it gets, the writer and the wall clock.
struct SyncStamp {
  uint64_t hlc = 0;
  std::string device_id;
  int64_t now_ms = 0;
};

inline constexpr int64_t kTombstoneRetentionMs = 120LL * 24 * 60 * 60 * 1000;  // SYNC_PROTOCOL 6

inline OutgoingRecord MakeOutgoing(std::string natural_id, const pb::PlainRecord& record,
                                   uint32_t ttl_seconds = 0) {
  OutgoingRecord out;
  out.natural_id = std::move(natural_id);
  out.plain_record = pb::Encode(record);
  out.deleted = record.deleted;
  out.ttl_seconds = ttl_seconds;
  return out;
}

// Decodes downloaded records, skipping bodies that do not parse, and lets |clock| observe their
// HLCs (SYNC_PROTOCOL 5) so the stamp taken afterwards is later than all of them.
inline std::vector<pb::PlainRecord> DecodeIncoming(const std::vector<IncomingRecord>& records, SyncClock* clock,
                                                   size_t* skipped = nullptr) {
  std::vector<pb::PlainRecord> out;
  out.reserve(records.size());
  size_t bad = 0;
  for (const IncomingRecord& in : records) {
    pb::PlainRecord r;
    if (!pb::Decode(in.plain_record, &r)) {
      ++bad;
      continue;
    }
    if (in.server_deleted) r.deleted = true;  // The server's flag is authoritative for deletes.
    if (clock && r.hlc) clock->Observe(r.hlc);
    out.push_back(std::move(r));
  }
  if (skipped) *skipped = bad;
  return out;
}

inline SyncStamp MakeStamp(SyncClock* clock, const AdapterEnv& env) {
  SyncStamp s;
  s.now_ms = env.now_ms ? env.now_ms() : 0;
  s.hlc = clock ? clock->Now() : (static_cast<uint64_t>(s.now_ms) << 16);
  s.device_id = clock ? clock->device_id() : std::string();
  return s;
}

}  // namespace veyra::sync
