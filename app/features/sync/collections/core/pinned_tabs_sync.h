// Pinned tabs on every device (SYNC-050, the "pinnedtabs" collection, docs/SYNC_PROTOCOL.md 13 and 13.1,
// docs/bridge/pinnedtabs.md): pinning, unpinning, closing, reordering and navigating a pinned tab on one device does
// the same on the other devices of the account (same profile mapping).
//
// It reuses the mirrored tab groups model (shared_groups_sync.h) with MirrorModelOptions::pinned: the pinned tabs of
// all normal windows of the profile are one fixed group, kPinnedTabsGroupId, with the same records
// (PlainRecord.shared_group = 18) in the collection "pinnedtabs_<sync id>". The browser side is
// app/features/pinsync (a SharedGroupsLocal over the pinned tabs; their TabInfo::mirror_id is "p" + the tab's ID, so
// session restore keeps it and a restored pinned tab is the same tab, never a second one).
//
// What syncs: http(s) pages only (IsMirrorableUrl). A pinned veyra:// page (new tab page, settings, the workspace
// pages veyra://kanban|canvas|mindmap|dashboard|pomodoro/?id=..., which hold local data) or file:// page stays on
// its device; a synced pinned tab that navigates to one keeps its last web page on the other devices.
//
// CEF-free; unit tested (tests/unit/sync_pinned_tabs_test.cc).

#pragma once

#include <functional>
#include <memory>
#include <string>
#include <string_view>

#include "app/features/sync/collections/core/shared_groups_sync.h"

namespace veyra::sync {

// The one group of the pinned tabs collection (32 hex characters, like every group ID).
inline constexpr char kPinnedTabsGroupId[] = "70696e6e656400000000000000000001";
// TabInfo::mirror_id of a pinned tab in sync: kPinnedMirrorPrefix + its tab ID (mirrored group tabs have a bare ID).
inline constexpr char kPinnedMirrorPrefix[] = "p";

// The options of the pinned tabs model (store namespaces "pt.*").
MirrorModelOptions PinnedTabsModelOptions();
// "p" + |id|; "" for "".
std::string PinnedMirrorId(std::string_view id);
// A TabInfo::mirror_id that belongs to the pinned tabs collection.
bool IsPinnedMirrorId(std::string_view mirror_id);
// The tab ID of a pinned mirror ID ("" if it is not one).
std::string PinnedTabId(std::string_view mirror_id);

// The collection adapter ("pinnedtabs").
std::unique_ptr<CollectionAdapter> CreatePinnedTabsAdapter(std::function<SharedGroupsModel*()> find_model,
                                                           std::function<std::string()> sync_id);

// The app's pinned tabs models by profile data directory (UI thread), for the adapter factory.
void RegisterPinnedTabsModel(const std::string& data_dir, SharedGroupsModel* model);
void UnregisterPinnedTabsModel(const std::string& data_dir, SharedGroupsModel* model);
SharedGroupsModel* FindPinnedTabsModel(const std::string& data_dir);

}  // namespace veyra::sync
