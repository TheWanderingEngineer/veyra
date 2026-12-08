// Reliability and diagnostics of one profile (REL-002, REL-003, REL-004,
// REL-005, REL-009, SES-010):
//  - daily maintenance of the profile's databases (<DataDir>/*.db, plus the
//    profile list <root>/Veyra/profiles.db for the Default profile) on one
//    background thread: PRAGMA quick_check, then a verified local backup
//    in <DataDir>/Backups (keep 7; core/maintenance.h, db/recovery.h);
//  - listens to db::HealthRegistry and tells the user, calmly and once, in
//    the window's notice bar when a database was restored from a backup,
//    could not be opened, is damaged, or the disk is full;
//  - the "System" section of veyra://settings/: status, backups, restore
//    (applied at the next start), crash reports and log folder, and the
//    app-wide hardware acceleration switch (SES-005, app/core/gpu_crashes.h);
//  - REL-011: after Veyra itself crashed, the next start says so once
//    ("Veyra closed unexpectedly", Save report...); the System section lists
//    recent crashes (page / GPU crashes only there), each with Save report:
//    a zip the user saves and may send by hand (core/crash_report.h).
// Private windows never add anything here: they write no databases.
// Bridge: docs/bridge/reliability.md.

#pragma once

#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include "app/features/feature.h"
#include "app/features/reliability/core/maintenance.h"
#include "app/services/db/db_worker.h"
#include "app/services/db/health.h"
#include "app/services/db/recovery.h"

namespace veyra {

class ReliabilityFeature : public Feature {
 public:
  ReliabilityFeature();
  ~ReliabilityFeature() override;

  std::string_view name() const override { return "reliability"; }
  void Start(FeatureHost& host) override;
  void Shutdown() override;
  void OnTabCreated(const TabInfo& info) override;
  void OnTabActivated(const TabInfo& info) override;
  bool AllowCommandFromPage(std::string_view page_host,
                            std::string_view cmd) const override;
  void HandleCommand(const BridgeRequest& request, BridgeCallback callback) override;

  // One protected database as seen by the maintenance thread.
  struct DbReport {
    std::string path;
    std::string file;  // "history.db"
    std::string stem;  // "history"
    uint64_t size = 0;
    std::vector<db::BackupFile> backups;  // Newest first.
    bool pending_restore = false;
    std::string check_problem;  // Last quick_check failure, if any.
  };
  // REL-011: one Crashpad minidump.
  struct CrashItem {
    std::string name;  // "<uuid>.dmp": the id the bridge uses.
    std::string path;
    int64_t time_ms = 0;  // File time.
    uint64_t size = 0;
    std::string process_type;  // From the dump ("browser", "renderer", ...).
    bool is_new = false;       // Newer than what the user was told about.
  };
  struct Status {
    std::vector<DbReport> databases;
    reliability::State state;
    int crash_reports = 0;
    int64_t newest_crash_ms = 0;
    uint64_t crash_bytes = 0;
    uint64_t log_bytes = 0;
    std::string last_backup_problem;
  };

 private:
  struct Shared;  // State the maintenance thread and the UI thread share.

  void ScheduleRun(int64_t delay_ms);
  void RunMaintenance(bool force, std::function<void()> done);
  void OnHealth(db::HealthChange change, const db::DbHealth& health);
  bool OwnsPath(const std::string& path) const;
  void Notify(Notice notice);
  void FlushNotices();
  void RestoreNewest(const std::string& path);
  void BroadcastChanged();
  CefRefPtr<CefDictionaryValue> StatusToDictionary(const Status& status) const;
  // REL-011: the "Veyra closed unexpectedly" notice, once per app run.
  void CheckCrashesAtStartup();
  // Asks where to save (native dialog, Downloads suggested) and writes the
  // report zip of dump |name|. |callback| may be null (the notice's button).
  void SaveCrashReport(const std::string& name, int window_id, BridgeCallback callback);

  FeatureHost* host_ = nullptr;
  std::string data_dir_;     // '/' separators.
  std::string root_;         // User data root.
  std::string profiles_db_;  // Only for the Default profile.
  std::string crash_dir_;
  std::string log_path_;
  std::unique_ptr<db::DbWorker> worker_;  // A plain task thread (":memory:").
  std::shared_ptr<Shared> shared_;
  std::shared_ptr<bool> alive_;
  int listener_ = 0;
  int gpu_observer_ = 0;
  int schedule_seq_ = 0;
  bool test_mode_ = false;
  std::string crash_save_test_path_;  // --veyra-crashreport-test=<zip> (test builds).
  int64_t first_delay_override_ms_ = -1;
  bool disk_full_told_ = false;
  std::set<std::string> told_;
  std::vector<Notice> pending_notices_;
};

}  // namespace veyra
