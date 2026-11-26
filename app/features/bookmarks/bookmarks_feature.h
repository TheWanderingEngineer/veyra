// "bookmarks" feature: bookmark storage (<DataDir>/bookmarks.db on its own
// DbWorker thread), Ctrl+D / Ctrl+Shift+O and the bridge commands used by the
// sidebar (star, panel), the manager page (veyra://bookmarks/) and the new
// tab page (read-only, bookmarks bar). Commands: docs/bridge/bookmarks.md.
// Covers: BMK-001, BMK-002, BMK-003, BMK-005, BMK-007 (bridge side), TB-004 (bar contents,
// default folder)

#pragma once

#include <memory>
#include <string>
#include <string_view>

#include "app/features/bookmarks/core/bookmark_store.h"
#include "app/features/feature.h"
#include "app/services/db/db_worker.h"

namespace veyra {

class BookmarksFeature : public Feature {
 public:
  BookmarksFeature();
  ~BookmarksFeature() override;

  std::string_view name() const override { return "bookmarks"; }
  void Start(FeatureHost& host) override;
  void Shutdown() override;
  std::vector<commands::CommandSpec> Commands() const override;
  bool RunCommand(std::string_view id, const TabInfo& active) override;
  bool AllowCommandFromPage(std::string_view page_host,
                            std::string_view cmd) const override;
  void HandleCommand(const BridgeRequest& request,
                     BridgeCallback callback) override;

 private:
  using StoreTask = std::function<void(bookmarks::BookmarkStore&)>;
  // Runs |task| on the DB thread. False if storage is unavailable. If the
  // database could not be opened (REL-004) the task is skipped and
  // |on_unavailable|, if given, gets a 503 reply (never no reply at all).
  bool PostStore(StoreTask task, BridgeCallback on_unavailable = nullptr);
  // Runs |task| on the UI thread if the feature is still alive.
  void PostUi(std::function<void(BookmarksFeature&)> task);
  // After a local change: refreshes pages, bar and keywords, then tells sync.
  void NotifyChanged();
  // The refresh part of NotifyChanged (also after sync wrote bookmarks).
  void RefreshAfterChange();
  // Reads the bookmark keywords and hands them to the address bar
  // (FeatureHost::SetSearchKeywords("bookmarks"), OMN-006).
  void RefreshKeywords();
  // Hands the "Bookmarks bar" folder's contents to the windows
  // (FeatureHost::SetBookmarksBar, TB-004).
  void RefreshBar();
  // Where new bookmarks go without an explicit folder: the bar while it is
  // shown, else "Other bookmarks".
  int64_t DefaultParentId() const;
  void ToggleBookmark(const TabInfo& tab);

  FeatureHost* host_ = nullptr;
  std::unique_ptr<db::DbWorker> worker_;
  // Sync's access (bookmarks::BookmarkSyncAccess, registered under the data dir) and its
  // local-change observer.
  class SyncAccess;
  std::unique_ptr<SyncAccess> sync_access_;
  std::string sync_key_;
  std::function<void()> sync_observer_;
  // Shared with UI tasks posted from the DB thread; false after Shutdown().
  std::shared_ptr<bool> alive_;
};

}  // namespace veyra
