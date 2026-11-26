// TEMPORARY STUB - DELETE THIS FILE WHEN app/features/sync/collections/ IS MERGED.
//
// The four factory functions of collection_adapter.h are implemented by the collections work
// (app/features/sync/collections). Until that branch lands, this stub lets the sync engine build and
// run: no adapters and no sync IDs, so a signed-in device syncs nothing yet (the account flows, the
// devices list and pairing work). The real implementation defines the same symbols, so the merge
// must remove this file (a duplicate-symbol link error is the reminder).

#include "app/features/sync/collection_adapter.h"

namespace veyra::sync {

std::vector<std::unique_ptr<CollectionAdapter>> CreateProfileAdapters(FeatureHost&, const std::string&) {
  return {};
}

std::unique_ptr<CollectionAdapter> CreateProfilesAdapter() { return nullptr; }

std::string SyncIdForProfileDir(const std::string&) { return ""; }

std::string ProfileDirForSyncId(const std::string&) { return ""; }

}  // namespace veyra::sync
