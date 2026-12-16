// The "spaces" collection (WS-002; docs/SYNC_PROTOCOL.md 13, 13.1 "Spaces"; docs/bridge/spaces.md "Sync"): the
// profile's list of spaces (name, icon, color, order), end-to-end encrypted on every device of the account that
// syncs the profile. Which tab is in which space stays on each device.
//
// Record: PlainRecord.space = 22 (SpaceItem), one per space, natural ID = space_id ("default" for the first space
// every profile has, so two devices share it; else 32 lowercase hex).
//
// Merge: one last-writer-wins unit per space, ordered by (PlainRecord.hlc, device_id), then by encoding
// (MergeWholeRecord): an edit (rename, icon, color, a new place in the list) replaces the whole item; a delete is a
// tombstone (space_id only) that wins over every older write. Commutative, associative, idempotent.
//
// Local side: the list lives in the profile pref spaces.list (app/features/spaces/core/space_list.h). The adapter
// keeps, per space, the merged record and the space's local fields when both last agreed (SyncMetaStore namespace
// "spaces"). A space whose fields differ from that is a local change (written with this batch's HLC); one that is
// gone from the list is a local delete (tombstone); a new one is uploaded. Downloaded items go into the list
// (sanitized; a tombstone removes the space; its tabs on this device move to the first space, the window code).
// A profile that never edited its spaces (empty pref: the implicit default space) uploads nothing, so a new device
// never overwrites the account's names; until the first CollectAll only downloaded items are applied.
//
// Threading: UI thread (the pref and the meta store's callbacks).

#pragma once

#include <memory>

#include "app/features/sync/collection_adapter.h"
#include "app/features/sync/collections/core/adapter_env.h"
#include "app/features/sync/collections/core/plain_record.h"

namespace veyra::prefs {
class Prefs;
}

namespace veyra::sync {

class SyncMetaStore;

// A record this client accepts: a SpaceItem with a valid space_id.
bool ValidSpaceRecord(const pb::PlainRecord& r);
// The merge rule above (|a| and |b| are records of the same space).
pb::PlainRecord MergeSpace(const pb::PlainRecord& a, const pb::PlainRecord& b);

std::unique_ptr<CollectionAdapter> CreateSpacesAdapter(prefs::Prefs* prefs, std::shared_ptr<SyncMetaStore> meta,
                                                       AdapterEnv env);

}  // namespace veyra::sync
