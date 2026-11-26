// The "passwords" collection (docs/SYNC_PROTOCOL.md 13; PWD-004) on top of the password
// manager's PasswordSyncSource (app/features/passwords/password_sync_source.h).
//
// Rules: per-field LWW for password and notes; a losing password goes to history; history is the
// union (newest 10); origin and username fixed per entry; deletes final (MergePassword). Entries
// keep the adapter's state in SyncedPassword::sync_meta: the merged record without any secret
// (password, notes and history values removed; record and field HLCs, writer device IDs and
// unknown fields kept) plus a 32-bit hash of the last synced password and notes, so local edits
// are found by comparison (also those made while sync was not running) without storing secrets
// twice.
//
// First-sync dedupe (the same origin + username saved on several devices before they synced):
// when a downloaded live record (entry_id A) has exactly the origin and username of a local entry
// with another entry_id B that is live and was never synced (empty sync_meta: saved before sync
// was set up, not yet handed to CollectAll), B is folded into A:
//  - A wins as the ID. B's password and notes are merged into A per field by LWW, each stamped with
//    B's last-change time (modified_ms, else created_ms; at most now) and this device's ID, so the
//    newer password wins and the other lands in A's history (MergePassword); B's history joins A's;
//    (the first upload of any never-synced entry stamps its fields the same way, so A's own values
//    carry the time they were saved, not the time A was first synced);
//    empty notes of B never replace A's; created_ms is the earlier one. Values equal to A's are
//    not re-stamped.
//  - Locally A is written with the merged values and B becomes a tombstone without sync_meta.
//    Such tombstones (deleted and never synced) are never uploaded: CollectAll and the local-change
//    path skip them, so B's ID never reaches the server.
//  - If the merge changed A, the merged record is uploaded with a new record stamp.
// Entries that were already synced are never deduplicated (two devices that uploaded their own
// entry for the same login before seeing each other's keep two entries; the password manager shows
// both). Several never-synced entries matching one record are all folded in.
//
// Store unavailable (ApplyRemoteResult): no source, the adapter gone, or any ApplyFromSync write
// reporting false (vault locked or unavailable, database error) = applied false; the result is
// reported after every write has completed. Records the password manager would reject anyway
// (entry_id not 32 lowercase hex; live with an empty origin or one over 2048 characters) are
// skipped like records that do not parse, so they never block the collection.
//
// Threading: UI thread (the source calls back on the UI thread).

#pragma once

#include <functional>
#include <memory>

#include "app/features/sync/collection_adapter.h"
#include "app/features/sync/collections/core/adapter_env.h"

namespace veyra::passwords {
class PasswordSyncSource;
}

namespace veyra::sync {

std::unique_ptr<CollectionAdapter> CreatePasswordsAdapter(std::function<passwords::PasswordSyncSource*()> find_source,
                                                          AdapterEnv env);

}  // namespace veyra::sync
