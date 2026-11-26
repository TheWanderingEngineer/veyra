// "history" feature: records visits from tab navigations into
// <DataDir>/history.db (HistoryStore on its own DbWorker thread), serves the
// history bridge commands (docs/bridge/history.md) to the sidebar omnibox,
// veyra://history/, veyra://newtab/ and veyra://settings/, and opens the
// history page on Ctrl+H.
//
// Covers: HIS-001, HIS-002, HIS-004, HIS-007, OMN-002, OMN-004, OMN-009, KEY (Ctrl+H)

#pragma once

#include <functional>
#include <memory>
#include <string>
#include <string_view>

#include "app/features/feature.h"
#include "app/services/db/db_worker.h"

namespace veyra {

namespace history {
class HistoryStore;
}

class HistoryFeature : public Feature {
 public:
  HistoryFeature();
  ~HistoryFeature() override;

  std::string_view name() const override { return "history"; }
  void Start(FeatureHost& host) override;
  void Shutdown() override;

  void OnTabNavigated(const TabInfo& info, NavigationKind kind) override;
  void OnTabTitleChanged(const TabInfo& info) override;
  std::vector<commands::CommandSpec> Commands() const override;
  bool RunCommand(std::string_view id, const TabInfo& active) override;

  bool AllowCommandFromPage(std::string_view page_host, std::string_view cmd) const override;
  void HandleCommand(const BridgeRequest& request, BridgeCallback callback) override;

  // UI-thread state shared with posted tasks, which may outlive the feature.
  struct Shared;

 private:
  // Runs |task| on the database thread with the store (created on first use).
  void Post(std::function<void(history::HistoryStore&)> task);
  void PruneNow();

  std::shared_ptr<Shared> shared_;
  // Sync's access (history::HistorySyncAccess, registered under the data dir).
  class SyncAccess;
  std::unique_ptr<SyncAccess> sync_access_;
  std::string sync_key_;
  std::string db_path_;  // history.db (":memory:" without a data folder).
  // Database thread only.
  std::unique_ptr<history::HistoryStore> store_;
  // Declared last so it is destroyed (joined) first.
  std::unique_ptr<db::DbWorker> worker_;
};

}  // namespace veyra
