// The "passwords" collection (docs/SYNC_PROTOCOL.md 13; PWD-004) on top of the password
// manager's PasswordSyncSource (app/features/passwords/password_sync_source.h).
//
// Rules: per-field LWW for password and notes; a losing password goes to history; history is the
// union (newest 10); origin and username fixed per entry; deletes final (MergePassword). Entries
// keep the adapter's state in SyncedPassword::sync_meta: the merged record without any secret
// (password, notes and history values removed; record and field HLCs, writer device IDs and
// unknown fields kept) plus a 32-bit hash of the last synced password and notes, so local edits
// are found by comparison (also those made while sync was not running) without storing secrets
// twice. Entries are not deduplicated (same origin and username saved on two devices stay two
// entries; the password manager shows both).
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
