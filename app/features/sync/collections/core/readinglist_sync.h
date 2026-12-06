// The "readinglist" collection (docs/SYNC_PROTOCOL.md 13, 13.1; RL-002) on top of the reading list feature's
// store (app/features/readinglist/core/reading_list_store.h, reached through ReadingListSyncAccess).
//
// Record: PlainRecord.reading_list = 19 (ReadingListItem), natural ID = item_id (the first 16 bytes of
// SHA-256("readinglist:" + normalized URL) as hex, so a page saved on two devices is one item). Offline copies are
// never synced: a device that opens an item it has no copy of loads the page and keeps its own copy.
//
// Merge (MergeReadingList; commutative, associative, idempotent):
//  - four last-writer-wins units, each ordered by (hlc, device_id), then by its encoding: url (the add stamp; its
//    value is the URL), info (title, site, excerpt, lead image, minutes, language, direction), state (read) and
//    progress (permille);
//  - the delete stamp (deleted_hlc, deleted_device) is the latest of both;
//  - then every unit older than the delete stamp is dropped. The item exists while its url unit is left: a delete
//    beats every edit made before it (also concurrent ones) and an add made after the delete brings the item back
//    (with only what was written after the delete). PlainRecord.deleted = the item does not exist; such a tombstone
//    carries item_id and the delete stamp only (plus units written after the delete, if any);
//  - the record stamp is the later one, with that record's unknown fields (record and body).
// Records with an item_id that is not 32 lowercase hex, or whose url is not an http(s) URL with that item ID, are
// skipped like records that do not parse.
//
// Local changes: the store marks the units a local edit touched (Entry::dirty); the adapter stamps them with one HLC
// per batch (a delete and a later re-add of the same item before a sync get two stamps, in that order), writes the
// stamps back and uploads. The store unavailable (no access registered, the database failed) = ApplyResult applied
// false.
//
// Threading: UI thread; store work on the reading list's DB thread (ReadingListSyncAccess::PostDb).

#pragma once

#include <functional>
#include <memory>

#include "app/features/readinglist/core/reading_list_store.h"
#include "app/features/sync/collection_adapter.h"
#include "app/features/sync/collections/core/adapter_env.h"
#include "app/features/sync/collections/core/plain_record.h"

namespace veyra::readinglist {
class ReadingListSyncAccess;
}

namespace veyra::sync {

// The merge rule above. |a| and |b| are records of the same item.
pb::PlainRecord MergeReadingList(const pb::PlainRecord& a, const pb::PlainRecord& b);
// The canonical form of one record (units older than the delete stamp dropped, deleted flag set).
pb::PlainRecord NormalizeReadingList(const pb::PlainRecord& r);
// True if |r| is a reading list record this client accepts (see above).
bool ValidReadingListRecord(const pb::PlainRecord& r);

// The record of a store entry whose units are all stamped (dirty == 0).
pb::PlainRecord ReadingListRecordOf(const readinglist::Entry& e);
// |e| with its dirty units stamped: |first| for every unit, except that when both a delete and an add are pending
// the later of the two events (the add if the item is alive now, else the delete) gets |second|. dirty = 0.
readinglist::Entry StampReadingListEntry(const readinglist::Entry& e, uint64_t first, uint64_t second,
                                         const std::string& device_id);
// The store entry of a canonical record; |base| (may be null) is the local entry before (its added_ms and
// read/progress times are kept where the units did not change).
readinglist::Entry ReadingListEntryOf(const pb::PlainRecord& r, const readinglist::Entry* base);

std::unique_ptr<CollectionAdapter> CreateReadingListAdapter(
    std::function<readinglist::ReadingListSyncAccess*()> find_access, AdapterEnv env);

}  // namespace veyra::sync
