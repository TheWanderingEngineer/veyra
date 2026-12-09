// The "ambient" collection (AMB-011; docs/SYNC_PROTOCOL.md 13, 13.1; docs/bridge/ambient.md "Sync"): the ambient
// player's saved mixes, its custom YouTube sources and the profile's default mix, end-to-end encrypted on every device
// of the account that syncs the profile.
//
// Record: PlainRecord.ambient = 21 (AmbientItem). One item per saved mix (kind 1) and per YouTube source (kind 2),
// natural ID = item_id (16 random bytes as 32 lowercase hex, given when the item first reaches sync), and one for the
// default mix (kind 3, item_id "default"). A mix names its YouTube layers by the source's item_id
// ("yt:<item id>=0.50"), never by a device's local row id.
//
// Merge: one last-writer-wins unit per item, ordered by (PlainRecord.hlc, device_id), then by encoding
// (MergeWholeRecord): an edit (rename, other sounds, volumes, a source's loop options) replaces the whole item; a delete
// is a tombstone (item_id and kind only) that wins over every older write; a later write brings the item back.
// Commutative, associative, idempotent.
//
// Local side (ReconcileAmbient, on the ambient DB thread, one SQLite transaction): ambient.db's table sync_items keeps
// every item's merged record, the local row it is bound to and the row's content when both last agreed ("base"). A
// row that differs from its base is a local change (written with this batch's HLC); a bound row that is gone is a
// local delete (tombstone); an unbound row is new (it first takes an unbound item with the same content: a mix that
// already exists on both devices is not duplicated). Then the items go to the rows: tombstones delete, changed items
// update, new items insert (sources before mixes; a mix waits until every source it names is here). Two items with the
// same content (the same mix saved on two devices before they synced) become one: the smaller item_id is kept, the
// device holding the other one moves its row to it and deletes the other item. Two different mixes with the same name
// are both kept: the one that arrives is renamed "<name> (2)" on every device. Limits as in the UI (50 mixes, 50
// sources): items beyond them wait here.
//
// The default mix: written when the user picks another one (a device whose pref is still the built-in default
// "focus" and that never synced it does not overwrite the account's choice); "mix:<item id>" on the wire.
//
// Not synced: what plays, volumes of the current (unsaved) mix, the last mix (ambient.lastMix/lastSource), playback
// positions; the other ambient prefs travel with the "settings" collection.
//
// CEF-free; unit tested (tests/unit/sync_ambient_test.cc, incl. two devices converging).

#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "app/features/ambient/core/ambient_model.h"
#include "app/features/sync/collection_adapter.h"
#include "app/features/sync/collections/core/adapter_env.h"
#include "app/features/sync/collections/core/plain_record.h"

namespace veyra::ambient {
class AmbientSyncAccess;
}
namespace veyra::db {
class Database;
}

namespace veyra::sync {

inline constexpr uint32_t kAmbientKindMix = 1;
inline constexpr uint32_t kAmbientKindSource = 2;
inline constexpr uint32_t kAmbientKindDefault = 3;
inline constexpr char kAmbientDefaultItemId[] = "default";

// A record this client accepts: the item_id fits the kind, and a live item's values are what the ambient feature
// itself would store (clean names, a mix spec that parses, a valid video id, options, a small poster).
bool ValidAmbientRecord(const pb::PlainRecord& r);
// Whole-record LWW (the rule above).
pb::PlainRecord MergeAmbient(const pb::PlainRecord& a, const pb::PlainRecord& b);

// A local mix in wire form: its YouTube layers named by item_of(local source id) ("" = not synced: left out).
std::string AmbientWireSpec(const ambient::Mix& mix, const std::function<std::string(int64_t)>& item_of);
// The canonical form of a wire spec (as AmbientWireSpec writes it), nullopt if it does not parse.
std::optional<std::string> CanonicalAmbientSpec(std::string_view wire);

struct AmbientReconcileIn {
  std::vector<pb::PlainRecord> incoming;  // downloaded (decoded) records, in order
  std::string local_default;              // the pref ambient.defaultMix now
  SyncStamp first;                        // local changes found first
  SyncStamp second;                       // local changes that follow from applying remote ones
  std::string sync_id;                    // the profile's sync ID ("" unknown); another one than last time: start over
  bool collect_all = false;               // return every item (first sync, reset)
};

struct AmbientReconcileOut {
  bool ok = true;                          // false: the database failed, nothing was applied
  std::vector<OutgoingRecord> upload;      // items to upload (local changes, merges that differ from the download)
  bool library_changed = false;            // mixes or sources were written: reload them
  std::optional<std::string> default_mix;  // set ambient.defaultMix to this (local form)
};

// One step on the ambient DB thread (ambient::Migrations() applied).
AmbientReconcileOut ReconcileAmbient(db::Database& db, const AmbientReconcileIn& in);

// The collection adapter. |find_access| gives the profile's ambient feature (null while it does not run: the batch is
// not applied and comes again later); |sync_id| the profile's sync ID.
std::unique_ptr<CollectionAdapter> CreateAmbientAdapter(std::function<ambient::AmbientSyncAccess*()> find_access,
                                                        std::function<std::string()> sync_id, AdapterEnv env);

}  // namespace veyra::sync
