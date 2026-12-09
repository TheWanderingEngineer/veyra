// Bridge (docs/bridge/reliability.md; sidebar and veyra://settings/):
//   reliability.status {}                 -> Status (see StatusToDictionary)
//   reliability.runNow {}                 -> Status after a check + backup
//   reliability.restore {db, backup}      -> {ok, restartRequired}
//   reliability.cancelRestore {db}        -> {ok}
//   reliability.openFolder {folder}       -> {ok}   backups | crashes | logs
//   reliability.setHardwareAcceleration {enabled} -> {ok, restartRequired}
//   reliability.crashes {}               -> {enabled, items: [{id, timeMs, process, processLabel,
//                                           browser, sizeBytes, isNew}]} (REL-011, newest first)
//   reliability.saveCrashReport {id}     -> {ok, path, sizeBytes} | {cancelled: true}
//   reliability.crashTest {}             -> {ok}, then the browser process crashes (test builds)
// Event: reliability.changed {} (re-read the status).
//
// Covers: REL-002, REL-003, REL-004, REL-005, REL-007, REL-009, SES-005,
// SES-010, PERF-040, REL-011

#include "app/features/reliability/reliability_feature.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <system_error>

#include "app/core/gpu_crashes.h"
#include "app/features/downloads/download_platform.h"
#include "app/features/reliability/core/crash_report.h"
#include "app/features/reliability/core/minidump_info.h"
#include "app/platform/paths.h"
#include "app/services/db/database.h"
#include "app/services/diagnostics/log_files.h"
#include "app/services/util/utf8_path.h"
#include "include/base/cef_callback.h"
#include "include/base/cef_logging.h"
#include "include/cef_command_line.h"
#include "include/cef_crash_util.h"
#include "include/cef_task.h"
#include "include/cef_version.h"
#include "include/wrapper/cef_closure_task.h"
#include "include/wrapper/cef_helpers.h"
#include "veyra_build_config.h"

namespace veyra {

namespace fs = std::filesystem;
using reliability::DatabaseLabel;
using reliability::DescribeAge;

namespace {

constexpr char kChangedEvent[] = "reliability.changed";
constexpr char kStateFile[] = "maintenance.txt";
constexpr char kDiskNoticeId[] = "reliability.disk";
constexpr char kSettingsUrl[] = "veyra://settings/#system";

int64_t WallNowMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(
             std::chrono::system_clock::now().time_since_epoch())
      .count();
}

void PostDelayedToUi(std::function<void()> task, int64_t delay_ms) {
  CefPostDelayedTask(TID_UI, base::BindOnce([](std::function<void()> t) { t(); }, std::move(task)),
                     delay_ms);
}

std::string Utf8(const fs::path& path) {
  const auto s = path.u8string();
  return std::string(s.begin(), s.end());
}

std::string Normalize(std::string path) { return db::HealthRegistry::Normalize(path); }

std::string FileName(const std::string& path) { return Utf8(veyra::PathFromUtf8(path).filename()); }

// REL-011: the crash check runs once per app run (the first profile that
// starts), however many profiles are open. UI thread.
bool g_crash_check_claimed = false;
// The seen marker as this run found it (-1: not read yet); any thread.
std::atomic<int64_t> g_crash_seen_before_ms{-1};
// When this process started (before the debug log was rotated and opened):
// which log belongs to a crash (reliability::PickCrashLog).
const int64_t g_run_start_ms = WallNowMs();
constexpr char kCrashNoticeId[] = "reliability.crashed";
constexpr char kCrashSavedNoticeId[] = "reliability.crashSaved";
constexpr size_t kMaxCrashItems = 20;
constexpr uint64_t kMaxDumpBytes = 64ull * 1024 * 1024;

int64_t FileTimeMs(const fs::path& path) {
  std::error_code ec;
  const auto t = fs::last_write_time(path, ec);
  if (ec) return 0;
  return std::chrono::time_point_cast<std::chrono::milliseconds>(
             t - fs::file_time_type::clock::now() + std::chrono::system_clock::now())
      .time_since_epoch()
      .count();
}

// The whole file, or "" if it is missing or larger than |max_bytes|.
std::string ReadFileBytes(const std::string& path, uint64_t max_bytes) {
  std::error_code ec;
  const fs::path p = veyra::PathFromUtf8(path);
  const uint64_t size = fs::file_size(p, ec);
  if (ec || size > max_bytes) return {};
  std::ifstream in(p, std::ios::binary);
  std::string data(static_cast<size_t>(size), '\0');
  in.read(data.data(), static_cast<std::streamsize>(size));
  data.resize(static_cast<size_t>(in.gcount()));
  return data;
}

// The last |max_bytes| of a file (the log can be 12 MB).
std::string ReadFileTail(const std::string& path, uint64_t max_bytes) {
  std::error_code ec;
  const fs::path p = veyra::PathFromUtf8(path);
  const uint64_t size = fs::file_size(p, ec);
  if (ec) return {};
  std::ifstream in(p, std::ios::binary);
  const uint64_t start = size > max_bytes ? size - max_bytes : 0;
  in.seekg(static_cast<std::streamoff>(start));
  std::string data(static_cast<size_t>(size - start), '\0');
  in.read(data.data(), static_cast<std::streamsize>(data.size()));
  data.resize(static_cast<size_t>(in.gcount()));
  if (start > 0) {
    const size_t nl = data.find('\n');  // Drop the partial first line.
    data.erase(0, nl == std::string::npos ? data.size() : nl + 1);
  }
  return data;
}

// The user's home folder (UTF-8), cut out of the log in reports.
std::string HomeDir() {
#if defined(_WIN32)
  const wchar_t* home = _wgetenv(L"USERPROFILE");
  return home ? Utf8(fs::path(home)) : std::string();
#else
  const char* home = std::getenv("HOME");
  return home ? std::string(home) : std::string();
#endif
}

std::string HostOs() {
#if defined(_WIN32)
  return "Windows";
#elif defined(__APPLE__)
  return "macOS";
#else
  return "Linux";
#endif
}

}  // namespace

// Paths and per-database results used on the maintenance thread.
struct ReliabilityFeature::Shared {
  std::string data_dir;
  std::string profiles_db;
  std::string crash_dir;
  std::string log_path;
  std::string seen_path;  // <root>/Veyra/crash_notice.txt (REL-011).
  // Maintenance thread only.
  std::map<std::string, std::string> check_problems;
  std::string last_backup_problem;
  struct ParsedDump {
    int64_t time_ms = 0;
    uint64_t size = 0;
    std::string process_type;
  };
  std::map<std::string, ParsedDump> parsed;  // By path.

  // Every Crashpad dump (unparsed), newest first. Only Crashpad's own
  // subfolders are read: on macOS its database is the user data root.
  std::vector<CrashItem> ScanDumps() const {
    std::vector<CrashItem> out;
    if (crash_dir.empty()) return out;
    for (const char* folder : reliability::kCrashDumpFolders) {
      std::error_code ec;
      const fs::path dir = veyra::PathFromUtf8(crash_dir) / folder;
      for (auto it = fs::directory_iterator(dir, ec); !ec && it != fs::directory_iterator();
           it.increment(ec)) {
        std::error_code fec;
        const std::string name = Utf8(it->path().filename());
        if (!it->is_regular_file(fec) || !reliability::IsCrashDumpName(name)) continue;
        CrashItem item;
        item.name = name;
        item.path = Utf8(it->path());
        item.size = it->file_size(fec);
        item.time_ms = FileTimeMs(it->path());
        out.push_back(std::move(item));
      }
    }
    std::sort(out.begin(), out.end(),
              [](const CrashItem& a, const CrashItem& b) { return a.time_ms > b.time_ms; });
    return out;
  }

  // ScanDumps with each dump's process type (parsed once per file).
  std::vector<CrashItem> ListCrashes(size_t max_items) {
    std::vector<CrashItem> items = ScanDumps();
    if (items.size() > max_items) items.resize(max_items);
    std::map<std::string, ParsedDump> keep;
    for (CrashItem& item : items) {
      auto it = parsed.find(item.path);
      if (it == parsed.end() || it->second.time_ms != item.time_ms || it->second.size != item.size) {
        reliability::MinidumpInfo info;
        ParsedDump p{item.time_ms, item.size, {}};
        if (reliability::ParseMinidump(ReadFileBytes(item.path, kMaxDumpBytes), &info)) {
          p.process_type = info.process_type;
        }
        it = parsed.insert_or_assign(item.path, p).first;
      }
      item.process_type = it->second.process_type;
      const int64_t seen = g_crash_seen_before_ms.load();
      item.is_new = seen >= 0 && item.time_ms > seen;
      keep.insert(*it);
    }
    parsed.swap(keep);
    return items;
  }

  // The zip for dump |item|, written to |target| (through a temp file).
  bool WriteReport(const CrashItem& item, const std::string& target, uint64_t* bytes,
                   std::string* error) const {
    const std::string dump = ReadFileBytes(item.path, kMaxDumpBytes);
    if (dump.empty()) {
      *error = "the crash dump is gone";
      return false;
    }
    reliability::CrashReportInput in;
    in.veyra_version = VEYRA_VERSION;
    in.engine = std::string("CEF ") + CEF_VERSION;
    in.host_os = HostOs();
    in.dump_name = item.name;
    in.dump_bytes = dump.size();
    in.dump_time_ms = item.time_ms;
    in.dump_parsed = reliability::ParseMinidump(dump, &in.dump);
    in.notes.push_back(std::string("Hardware acceleration: ") +
                       (gpu::HardwareAccelerationSetting() ? "on" : "off"));
    in.notes.push_back(std::string("Build: ") + (VEYRA_TEST_HOOKS ? "development (test hooks)" : "release"));
    // The log of the run that crashed: rotated at every start (REL-007), so
    // after a crash of Veyra itself it is veyra_debug.1.log.
    std::vector<int64_t> log_times;
    for (int i = 0; i <= diagnostics::kLogFilesKept; ++i) {
      log_times.push_back(
          FileTimeMs(veyra::PathFromUtf8(i == 0 ? log_path : diagnostics::RotatedLogPath(log_path, i))));
    }
    const int64_t crash_ms = in.dump_parsed && in.dump.time_ms > 0 ? in.dump.time_ms : item.time_ms;
    const int log_index = reliability::PickCrashLog(
        crash_ms, reliability::IsBrowserProcessType(in.dump.process_type), g_run_start_ms, log_times);
    const std::string log_file =
        log_index < 0 ? std::string()
                      : (log_index == 0 ? log_path : diagnostics::RotatedLogPath(log_path, log_index));
    const std::string log_text =
        log_index < 0
            ? std::string("(The log of the run that crashed is no longer kept: only the last ") +
                  std::to_string(diagnostics::kLogFilesKept + 1) + " runs' logs are.)\n"
            : "(" + FileName(log_file) + ", the run that crashed: its last lines, URLs and the home folder removed.)\n" +
                  reliability::RedactedLogTail(ReadFileTail(log_file, 512 * 1024), HomeDir());
    const int64_t now = std::chrono::duration_cast<std::chrono::milliseconds>(
                            std::chrono::system_clock::now().time_since_epoch())
                            .count();
    const std::string zip = reliability::BuildZip({
        {"report.txt", reliability::CrashReportText(in), now},
        {"log.txt", log_text, now},
        {item.name, dump, item.time_ms},
    });
    std::error_code ec;
    const fs::path final_path = veyra::PathFromUtf8(target);
    const fs::path temp = veyra::PathFromUtf8(target + ".part");
    {
      std::ofstream out(temp, std::ios::binary | std::ios::trunc);
      out.write(zip.data(), static_cast<std::streamsize>(zip.size()));
      if (!out) {
        out.close();
        fs::remove(temp, ec);
        *error = "cannot write the file";
        return false;
      }
    }
    fs::rename(temp, final_path, ec);
    if (ec) {
      fs::remove(temp, ec);
      *error = "cannot write the file";
      return false;
    }
    *bytes = zip.size();
    return true;
  }

  std::string StatePath() const { return db::BackupDirFor(data_dir + "/x.db") + "/" + kStateFile; }

  reliability::State ReadState() const {
    std::ifstream in(veyra::PathFromUtf8(StatePath()), std::ios::binary);
    std::stringstream text;
    text << in.rdbuf();
    return reliability::ParseState(text.str());
  }

  void WriteState(const reliability::State& state) const {
    std::error_code ec;
    const fs::path path = veyra::PathFromUtf8(StatePath());
    fs::create_directories(path.parent_path(), ec);
    const fs::path temp = veyra::PathFromUtf8(StatePath() + ".tmp");
    {
      std::ofstream out(temp, std::ios::binary | std::ios::trunc);
      out << reliability::SerializeState(state);
      if (!out) return;  // Disk full: keep the old state.
    }
    fs::rename(temp, path, ec);
  }

  std::vector<std::string> Databases() const {
    std::vector<std::string> out;
    std::error_code ec;
    for (const auto& entry : fs::directory_iterator(veyra::PathFromUtf8(data_dir), ec)) {
      std::error_code fec;
      const std::string name = Utf8(entry.path().filename());
      if (entry.is_regular_file(fec) && reliability::IsProtectedDatabaseName(name)) {
        out.push_back(data_dir + "/" + name);
      }
    }
    std::sort(out.begin(), out.end());
    std::error_code pec;
    if (!profiles_db.empty() && fs::exists(veyra::PathFromUtf8(profiles_db), pec)) out.push_back(profiles_db);
    return out;
  }

  // Checks one database (and backs it up if due or |force|). Records the
  // result for the status page.
  void Maintain(const std::string& path, int64_t now, bool force) {
    std::string error;
    int code = 0;
    std::unique_ptr<db::Database> conn = db::Database::OpenReadOnly(path, &error, &code);
    if (!conn && db::ClassifyError(code) != db::ErrorClass::kCorrupt) {
      // Some systems refuse read-only WAL access without write access to the
      // -shm file; a normal connection is just as safe for reading.
      conn = db::Database::Open(path, &error, &code);
    }
    std::string problem;
    if (!conn) {
      problem = error.empty() ? "cannot be opened" : error;
    } else if (!conn->QuickCheck(&problem)) {
      if (problem.empty()) problem = "integrity check failed";
    }
    if (!problem.empty()) {
      check_problems[path] = problem.substr(0, 200);
      // A failed quick_check is damage; a file that is merely locked is not.
      if (conn || db::ClassifyError(code) == db::ErrorClass::kCorrupt) {
        db::HealthRegistry::Get().ReportDamaged(path, problem);
      }
      LOG(WARNING) << "reliability: " << FileName(path) << " failed its check: " << problem;
      return;  // Never back up a damaged database over good copies.
    }
    check_problems.erase(path);
    const std::vector<db::BackupFile> backups = db::ListBackups(path);
    const int64_t newest = backups.empty() ? 0 : backups.front().time_ms;
    if (!force && !reliability::BackupDue(now, newest)) return;
    std::error_code ec;
    const uint64_t size = fs::file_size(veyra::PathFromUtf8(path), ec);
    if (size > reliability::kMaxBackupBytes) {
      last_backup_problem = FileName(path) + " is too large to back up";
      return;
    }
    const fs::space_info space = fs::space(veyra::PathFromUtf8(data_dir), ec);
    if (!ec && !reliability::EnoughSpaceForBackup(space.available, size)) {
      last_backup_problem = "not enough free disk space for a backup";
      LOG(WARNING) << "reliability: skipped the backup of " << FileName(path)
                   << ": low disk space";
      return;
    }
    const db::BackupResult result = db::CreateBackup(*conn, path, now);
    if (!result.ok) {
      last_backup_problem = FileName(path) + ": " + result.error;
      LOG(WARNING) << "reliability: backup of " << FileName(path) << " failed: " << result.error;
    }
  }

  ReliabilityFeature::Status Collect() const {
    ReliabilityFeature::Status status;
    status.state = ReadState();
    status.last_backup_problem = last_backup_problem;
    for (const std::string& path : Databases()) {
      ReliabilityFeature::DbReport r;
      r.path = path;
      r.file = FileName(path);
      r.stem = db::DbStem(path);
      std::error_code ec;
      r.size = fs::file_size(veyra::PathFromUtf8(path), ec);
      r.backups = db::ListBackups(path);
      r.pending_restore = db::HasPendingRestore(path);
      if (auto it = check_problems.find(path); it != check_problems.end()) {
        r.check_problem = it->second;
      }
      status.databases.push_back(std::move(r));
    }
    // Crashpad keeps reports as <dir>/reports/<uuid>.dmp (Windows) or in
    // new/pending/completed (macOS, where <dir> is the user data root).
    for (const CrashItem& item : ScanDumps()) {
      ++status.crash_reports;
      status.crash_bytes += item.size;
      status.newest_crash_ms = std::max(status.newest_crash_ms, item.time_ms);
    }
    status.log_bytes = diagnostics::LogFilesSize(log_path);
    return status;
  }
};

ReliabilityFeature::ReliabilityFeature() : alive_(std::make_shared<bool>(true)) {}

ReliabilityFeature::~ReliabilityFeature() { Shutdown(); }

void ReliabilityFeature::Start(FeatureHost& host) {
  host_ = &host;
  const std::string dir = host.DataDir();
  if (dir.empty()) return;  // Nothing on disk to protect.
  data_dir_ = Normalize(dir);
  // <root>/<profile dir>/Veyra -> <root>.
  const fs::path profile_dir = veyra::PathFromUtf8(data_dir_).parent_path();
  root_ = Normalize(Utf8(profile_dir.parent_path()));
  if (Utf8(profile_dir.filename()) == "Default") profiles_db_ = root_ + "/Veyra/profiles.db";
  // Without crash_reporter.cfg there is no Crashpad folder of this run; the
  // folder of another (real) profile root is never listed or opened.
  if (CefCrashReportingEnabled()) crash_dir_ = Normalize(platform::CrashReportsDir(root_));
  log_path_ = root_ + "/veyra_debug.log";

#if VEYRA_TEST_HOOKS  // --veyra-reliability-test (test builds only).
  CefRefPtr<CefCommandLine> cl = CefCommandLine::GetGlobalCommandLine();
  test_mode_ = cl->HasSwitch("veyra-reliability-test");
  // REL-011: Save report writes here instead of asking (no OS dialog in tests).
  if (cl->HasSwitch("veyra-crashreport-test")) {
    crash_save_test_path_ = cl->GetSwitchValue("veyra-crashreport-test").ToString();
    test_mode_ = true;  // Nor a folder window after saving.
  }
  if (cl->HasSwitch("veyra-maintenance-delay-ms")) {
    first_delay_override_ms_ =
        std::max(0, std::atoi(cl->GetSwitchValue("veyra-maintenance-delay-ms").ToString().c_str()));
  }
#endif

  shared_ = std::make_shared<Shared>();
  shared_->data_dir = data_dir_;
  shared_->profiles_db = profiles_db_;
  shared_->crash_dir = crash_dir_;
  shared_->log_path = log_path_;
  shared_->seen_path = root_ + "/Veyra/crash_notice.txt";
  worker_ = std::make_unique<db::DbWorker>(":memory:", std::vector<db::Migration>{});

  std::weak_ptr<bool> weak_alive = alive_;
  ReliabilityFeature* self = this;
  listener_ = db::HealthRegistry::Get().AddListener(
      [weak_alive, self](db::HealthChange change, const db::DbHealth& health) {
        PostToUi([weak_alive, self, change, health] {
          if (auto alive = weak_alive.lock(); alive && *alive) self->OnHealth(change, health);
        });
      });
  // SES-005: GPU crashes and the hardware acceleration setting are app-wide;
  // every profile's settings page shows them.
  gpu_observer_ = gpu::AddObserver([weak_alive, self] {
    if (auto alive = weak_alive.lock(); alive && *alive) self->BroadcastChanged();
  });
  // Databases of features that started before this one.
  for (const db::DbHealth& h : db::HealthRegistry::Get().Snapshot()) {
    if (OwnsPath(h.path)) OnHealth(db::HealthChange::kOpened, h);
  }

  // Read the state off the UI thread; a "running" mark left over means the
  // last run did not shut down cleanly: check soon (REL-002).
  std::shared_ptr<Shared> shared = shared_;
  worker_->Post([shared, weak_alive, self](db::Database&) {
    reliability::State state = shared->ReadState();
    const bool unclean = state.running;
    state.running = true;
    shared->WriteState(state);
    PostToUi([weak_alive, self, unclean] {
      auto alive = weak_alive.lock();
      if (!alive || !*alive) return;
      if (unclean) LOG(WARNING) << "reliability: the last run did not exit cleanly; checking soon";
      int64_t delay = unclean ? reliability::kUncleanStartupDelayMs : reliability::kStartupDelayMs;
      if (self->first_delay_override_ms_ >= 0) delay = self->first_delay_override_ms_;
      self->ScheduleRun(delay);
    });
  });
  CheckCrashesAtStartup();
}

// ------------------------------------------------------------ crash reports (REL-011)

void ReliabilityFeature::CheckCrashesAtStartup() {
  if (crash_dir_.empty() || g_crash_check_claimed || !worker_) return;
  g_crash_check_claimed = true;
  std::shared_ptr<Shared> shared = shared_;
  std::weak_ptr<bool> weak_alive = alive_;
  ReliabilityFeature* self = this;
  worker_->Post([shared, weak_alive, self](db::Database&) {
    const int64_t now = WallNowMs();
    const std::string marker = ReadFileBytes(shared->seen_path, 4096);
    // No marker yet (first run with crash reports): what is there is old news.
    const int64_t seen = marker.empty() ? now : reliability::ParseSeenMarker(marker);
    g_crash_seen_before_ms = seen;
    CrashItem crash;
    int new_count = 0;
    for (const CrashItem& item : shared->ListCrashes(kMaxCrashItems)) {
      if (!item.is_new) continue;
      ++new_count;
      if (crash.name.empty() && reliability::IsBrowserProcessType(item.process_type)) crash = item;
    }
    {
      std::error_code ec;
      fs::create_directories(veyra::PathFromUtf8(shared->seen_path).parent_path(), ec);
      std::ofstream out(veyra::PathFromUtf8(shared->seen_path), std::ios::binary | std::ios::trunc);
      out << reliability::SerializeSeenMarker(now);
    }
    LOG(WARNING) << "reliability: " << new_count << " new crash report(s) since the last start"
                 << (crash.name.empty() ? "" : "; Veyra itself crashed");
    if (crash.name.empty()) return;
    PostToUi([weak_alive, self, crash] {
      auto alive = weak_alive.lock();
      if (!alive || !*alive) return;
      std::weak_ptr<bool> weak = self->alive_;
      const std::string name = crash.name;
      self->Notify({kCrashNoticeId,
                    "Veyra closed unexpectedly. A crash report can help find the cause; it "
                    "stays on this computer unless you send it.",
                    {{"Save report\xE2\x80\xA6", [weak, self, name] {
                        if (auto a = weak.lock(); a && *a) self->SaveCrashReport(name, 0, nullptr);
                      }}}});
    });
  });
}

void ReliabilityFeature::SaveCrashReport(const std::string& name, int window_id,
                                         BridgeCallback callback) {
  auto fail = [callback](int code, const std::string& message) {
    if (callback) ReplyError(callback, code, message);
  };
  if (!worker_ || !host_) return fail(503, "not available");
  std::shared_ptr<Shared> shared = shared_;
  std::weak_ptr<bool> weak_alive = alive_;
  ReliabilityFeature* self = this;
  worker_->Post([shared, weak_alive, self, name, window_id, callback, fail](db::Database&) {
    CrashItem item;
    for (const CrashItem& c : shared->ScanDumps()) {
      if (c.name == name) item = c;
    }
    if (item.name.empty()) return PostToUi([fail] { fail(404, "no such crash report"); });
    const std::string downloads = downloads::platform::DefaultDownloadsDir();
    const std::string file = reliability::CrashReportFileName(item.time_ms);
    const std::string suggested = downloads.empty() ? file : downloads + "/" + file;
    PostToUi([shared, weak_alive, self, item, window_id, callback, fail, suggested] {
      auto alive = weak_alive.lock();
      if (!alive || !*alive || !self->worker_ || !self->host_) return fail(503, "not available");
      auto on_path = [shared, weak_alive, self, item, callback, fail](std::string path) {
        auto alive = weak_alive.lock();
        if (!alive || !*alive || !self->worker_) return fail(503, "not available");
        if (path.empty()) {
          if (callback) {
            CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
            d->SetBool("cancelled", true);
            ReplyDictionary(callback, d);
          }
          return;
        }
        const bool reveal = !self->test_mode_;
        self->worker_->Post([shared, weak_alive, self, item, callback, path, reveal](db::Database&) {
          uint64_t bytes = 0;
          std::string error;
          const bool ok = shared->WriteReport(item, path, &bytes, &error);
          LOG(WARNING) << "reliability: crash report " << (ok ? "saved" : "not saved: " + error)
                       << " (" << bytes << " bytes)";
          PostToUi([weak_alive, self, callback, path, ok, bytes, error, reveal] {
            if (callback) {
              if (!ok) return ReplyError(callback, 500, error);
              CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
              d->SetBool("ok", true);
              d->SetString("path", path);
              d->SetDouble("sizeBytes", static_cast<double>(bytes));
              ReplyDictionary(callback, d);
            }
            auto alive = weak_alive.lock();
            if (!alive || !*alive) return;
            if (!callback) {  // From the notice: say where it went.
              self->Notify({kCrashSavedNoticeId,
                            ok ? "Crash report saved as " + FileName(path) + "."
                               : "Veyra couldn't save the crash report (" + error + ").",
                            ok && reveal ? std::vector<NoticeAction>{{"Show in folder",
                                                                      [path] { platform::RevealFile(path); }}}
                                         : std::vector<NoticeAction>{}});
            }
          });
        });
      };
#if VEYRA_TEST_HOOKS
      if (!self->crash_save_test_path_.empty()) return on_path(self->crash_save_test_path_);
#endif
      self->host_->RunSaveDialog(window_id, "Save crash report", suggested, {".zip"}, on_path);
    });
  });
}

void ReliabilityFeature::Shutdown() {
  if (alive_) *alive_ = false;
  if (listener_) db::HealthRegistry::Get().RemoveListener(listener_);
  listener_ = 0;
  if (gpu_observer_) gpu::RemoveObserver(gpu_observer_);
  gpu_observer_ = 0;
  if (worker_) {
    std::shared_ptr<Shared> shared = shared_;
    worker_->Post([shared](db::Database&) {
      reliability::State state = shared->ReadState();
      state.running = false;
      shared->WriteState(state);
    });
    worker_->Shutdown();
    worker_.reset();
  }
  host_ = nullptr;
}

bool ReliabilityFeature::OwnsPath(const std::string& path) const {
  if (data_dir_.empty()) return false;
  const std::string p = Normalize(path);
  if (!profiles_db_.empty() && p == profiles_db_) return true;
  const std::string prefix = data_dir_ + "/";
  return p.compare(0, prefix.size(), prefix) == 0 &&
         p.find('/', prefix.size()) == std::string::npos;
}

// ------------------------------------------------------------ maintenance

void ReliabilityFeature::ScheduleRun(int64_t delay_ms) {
  const int seq = ++schedule_seq_;  // Replaces any earlier timer.
  std::weak_ptr<bool> weak_alive = alive_;
  ReliabilityFeature* self = this;
  PostDelayedToUi(
      [weak_alive, self, seq] {
        auto alive = weak_alive.lock();
        if (!alive || !*alive || seq != self->schedule_seq_) return;
        self->RunMaintenance(/*force=*/false, nullptr);
      },
      delay_ms);
}

void ReliabilityFeature::RunMaintenance(bool force, std::function<void()> done) {
  if (!worker_) {
    if (done) done();
    return;
  }
  ++schedule_seq_;  // A manual run replaces the pending timer.
  std::shared_ptr<Shared> shared = shared_;
  std::weak_ptr<bool> weak_alive = alive_;
  ReliabilityFeature* self = this;
  worker_->Post([shared, force, weak_alive, self, done](db::Database&) {
    const int64_t now = WallNowMs();
    shared->last_backup_problem.clear();
    bool all_ok = true;
    std::vector<int64_t> newest;
    for (const std::string& path : shared->Databases()) {
      shared->Maintain(path, now, force);
      if (shared->check_problems.count(path)) all_ok = false;
      const std::vector<db::BackupFile> backups = db::ListBackups(path);
      newest.push_back(backups.empty() ? 0 : backups.front().time_ms);
    }
    reliability::State state = shared->ReadState();
    state.last_run_ms = now;
    state.last_check_ms = now;
    state.last_check_ok = all_ok;
    state.running = true;
    shared->WriteState(state);
    const int64_t next = reliability::NextRunDelay(now, now, newest);
    LOG(WARNING) << "reliability: maintenance done (" << newest.size() << " databases, "
                 << (all_ok ? "all passed" : "problems found") << "); next in "
                 << next / 60000 << " min";
    PostToUi([weak_alive, self, next, done] {
      auto alive = weak_alive.lock();
      if (alive && *alive) {
        self->ScheduleRun(next);
        self->BroadcastChanged();
      }
      if (done) done();
    });
  });
}

// ------------------------------------------------------------ health

void ReliabilityFeature::OnHealth(db::HealthChange change, const db::DbHealth& health) {
  if (!OwnsPath(health.path)) return;
  const std::string file = FileName(health.path);
  const std::string label = DatabaseLabel(db::DbStem(health.path));
  // Notice actions may outlive this feature (they live in a window).
  std::weak_ptr<bool> weak_alive = alive_;
  ReliabilityFeature* self = this;
  auto guarded = [weak_alive, self](std::function<void(ReliabilityFeature&)> fn) {
    return std::function<void()>([weak_alive, self, fn] {
      if (auto alive = weak_alive.lock(); alive && *alive) fn(*self);
    });
  };
  auto open_settings = guarded([](ReliabilityFeature& f) {
    if (f.host_) f.host_->OpenUrl(kSettingsUrl, OpenDisposition::kForegroundTab);
  });
  switch (change) {
    case db::HealthChange::kOpened: {
      const std::string key = "opened:" + health.path;
      if (told_.count(key)) break;
      if (health.auto_restored) {
        told_.insert(key);
        LOG(WARNING) << "reliability: " << file << " was damaged and was restored from a backup";
        Notify({"reliability.restored:" + file,
                "Your " + label + " file was damaged. Veyra restored the backup from " +
                    DescribeAge(WallNowMs(), health.restored_from_ms) +
                    "; changes made after it are lost. The damaged file was kept.",
                {{"Details", open_settings}}});
      } else if (health.restored_from_ms > 0) {
        told_.insert(key);
        LOG(WARNING) << "reliability: " << file << " was restored from the chosen backup";
        Notify({"reliability.restored:" + file,
                "Veyra restored your " + label + " from the backup you chose.",
                {{"Details", open_settings}}});
      } else if (health.state != db::DbState::kOk) {
        told_.insert(key);
        LOG(ERROR) << "reliability: " << file << " is " << db::DbStateName(health.state)
                   << ": " << health.detail;
        const std::string why = health.state == db::DbState::kNewer
                                    ? "it was saved by a newer version of Veyra"
                                : health.state == db::DbState::kDamaged
                                    ? "the file is damaged and there is no usable backup"
                                    : "the file is locked or cannot be read";
        Notify({"reliability.unavailable:" + file,
                "Veyra couldn't open your " + label + " (" + why +
                    "). Browsing works; this part stays off for now.",
                {{"Details", open_settings}}});
      }
      break;
    }
    case db::HealthChange::kDamaged: {
      const std::string key = "damaged:" + health.path;
      if (told_.count(key)) break;
      told_.insert(key);
      LOG(ERROR) << "reliability: " << file << " is damaged: " << health.detail;
      const std::string path = health.path;
      Notify({"reliability.damaged:" + file,
              "Veyra found damage in your " + label + " file.",
              {{"Restore backup", guarded([path](ReliabilityFeature& f) { f.RestoreNewest(path); })},
               {"Details", open_settings}}});
      break;
    }
    case db::HealthChange::kDiskFull:
      LOG(WARNING) << "reliability: " << file << ": the disk is full; writes are retried";
      if (!disk_full_told_) {
        disk_full_told_ = true;  // Once per run (REL-009).
        Notify({kDiskNoticeId,
                "Your disk is full, so Veyra can't save changes right now. Free up some "
                "space; Veyra keeps trying and nothing saved so far is lost.",
                {{"Details", open_settings}}});
      }
      break;
    case db::HealthChange::kDiskOk:
      LOG(WARNING) << "reliability: " << file << ": writes succeed again";
      if (host_) host_->HideNotice(kDiskNoticeId);
      break;
    case db::HealthChange::kIoError:
      LOG(ERROR) << "reliability: " << file << ": a write failed (" << health.detail << ")";
      break;
    case db::HealthChange::kClosed:
      break;
  }
  BroadcastChanged();
}

void ReliabilityFeature::RestoreNewest(const std::string& path) {
  if (!worker_) return;
  std::weak_ptr<bool> weak_alive = alive_;
  ReliabilityFeature* self = this;
  worker_->Post([path, weak_alive, self](db::Database&) {
    std::string error = "no usable backup";
    bool ok = false;
    for (const db::BackupFile& b : db::ListBackups(path)) {
      if (db::ScheduleRestore(path, b.path, &error)) {
        ok = true;
        break;
      }
    }
    PostToUi([weak_alive, self, path, ok, error] {
      auto alive = weak_alive.lock();
      if (!alive || !*alive) return;
      const std::string label = DatabaseLabel(db::DbStem(path));
      LOG(WARNING) << "reliability: restore of " << FileName(path)
                   << (ok ? " scheduled for the next start" : " failed: " + error);
      self->Notify({"reliability.damaged:" + FileName(path),
                    ok ? "Close and reopen Veyra to finish restoring your " + label + "."
                       : "Veyra has no usable backup of your " + label + ".",
                    {}});
      self->BroadcastChanged();
    });
  });
}

void ReliabilityFeature::Notify(Notice notice) {
  if (host_ && host_->ShowNotice(notice)) return;
  // No window yet (startup): show it once the first tab exists.
  pending_notices_.erase(std::remove_if(pending_notices_.begin(), pending_notices_.end(),
                                        [&](const Notice& n) { return n.id == notice.id; }),
                         pending_notices_.end());
  pending_notices_.push_back(std::move(notice));
}

void ReliabilityFeature::FlushNotices() {
  if (pending_notices_.empty() || !host_) return;
  std::vector<Notice> notices;
  notices.swap(pending_notices_);
  for (Notice& n : notices) Notify(std::move(n));
}

void ReliabilityFeature::OnTabCreated(const TabInfo& info) {
  if (!info.is_private) FlushNotices();
}

void ReliabilityFeature::OnTabActivated(const TabInfo& info) {
  if (!info.is_private) FlushNotices();
}

void ReliabilityFeature::BroadcastChanged() {
  if (host_) host_->Broadcast(kChangedEvent, CefDictionaryValue::Create());
}

// ------------------------------------------------------------ bridge

bool ReliabilityFeature::AllowCommandFromPage(std::string_view page_host,
                                              std::string_view cmd) const {
  return page_host == "settings" &&
         (cmd == "reliability.status" || cmd == "reliability.runNow" ||
          cmd == "reliability.restore" || cmd == "reliability.cancelRestore" ||
          cmd == "reliability.openFolder" || cmd == "reliability.setHardwareAcceleration" ||
          cmd == "reliability.crashes" || cmd == "reliability.saveCrashReport");
}

CefRefPtr<CefDictionaryValue> ReliabilityFeature::StatusToDictionary(const Status& status) const {
  CefRefPtr<CefDictionaryValue> out = CefDictionaryValue::Create();
  CefRefPtr<CefListValue> dbs = CefListValue::Create();
  bool disk_full = false;
  size_t i = 0;
  for (const DbReport& r : status.databases) {
    CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
    d->SetString("file", r.file);
    d->SetString("label", DatabaseLabel(r.stem));
    d->SetDouble("sizeBytes", static_cast<double>(r.size));
    db::DbHealth health;
    const bool open = db::HealthRegistry::Get().Find(r.path, &health);
    std::string state = open ? db::DbStateName(health.state) : "closed";
    std::string detail = open ? health.detail : std::string();
    if (!r.check_problem.empty()) {
      state = "damaged";
      detail = r.check_problem;
    }
    d->SetString("state", state);
    d->SetString("detail", detail);
    d->SetBool("diskFull", open && health.disk_full);
    disk_full = disk_full || (open && health.disk_full);
    d->SetDouble("restoredFromMs", open ? static_cast<double>(health.restored_from_ms) : 0);
    d->SetBool("autoRestored", open && health.auto_restored);
    d->SetBool("pendingRestore", r.pending_restore);
    CefRefPtr<CefListValue> backups = CefListValue::Create();
    size_t j = 0;
    for (const db::BackupFile& b : r.backups) {
      CefRefPtr<CefDictionaryValue> bd = CefDictionaryValue::Create();
      bd->SetString("name", b.name);
      bd->SetDouble("timeMs", static_cast<double>(b.time_ms));
      bd->SetDouble("sizeBytes", static_cast<double>(b.size));
      backups->SetDictionary(j++, bd);
    }
    d->SetList("backups", backups);
    dbs->SetDictionary(i++, d);
  }
  out->SetList("databases", dbs);
  out->SetDouble("lastRunMs", static_cast<double>(status.state.last_run_ms));
  out->SetDouble("lastCheckMs", static_cast<double>(status.state.last_check_ms));
  out->SetBool("lastCheckOk", status.state.last_check_ok);
  out->SetString("backupProblem", status.last_backup_problem);
  out->SetInt("backupsKept", static_cast<int>(db::kBackupsKept));
  out->SetBool("diskFull", disk_full);
  CefRefPtr<CefDictionaryValue> crashes = CefDictionaryValue::Create();
  crashes->SetInt("count", status.crash_reports);
  crashes->SetDouble("newestMs", static_cast<double>(status.newest_crash_ms));
  crashes->SetDouble("sizeBytes", static_cast<double>(status.crash_bytes));
  crashes->SetBool("enabled", CefCrashReportingEnabled());
  crashes->SetBool("uploads", false);  // There is no upload endpoint (PRIV-001).
  out->SetDictionary("crashReports", crashes);
  CefRefPtr<CefDictionaryValue> logs = CefDictionaryValue::Create();
  logs->SetDouble("sizeBytes", static_cast<double>(status.log_bytes));
  logs->SetBool("urlsRedacted", !diagnostics::LogUrlsEnabled());
  out->SetDictionary("logs", logs);
  // SES-005: app-wide, the same for every profile.
  CefRefPtr<CefDictionaryValue> gpu_status = CefDictionaryValue::Create();
  gpu_status->SetBool("enabled", gpu::HardwareAccelerationSetting());
  gpu_status->SetBool("activeThisRun", gpu::HardwareAccelerationActive());
  gpu_status->SetBool("restartRequired",
                      gpu::HardwareAccelerationSetting() != gpu::HardwareAccelerationActive());
  gpu_status->SetInt("crashesThisRun", gpu::CrashesThisRun());
  out->SetDictionary("hardwareAcceleration", gpu_status);
  return out;
}

void ReliabilityFeature::HandleCommand(const BridgeRequest& request, BridgeCallback callback) {
  CEF_REQUIRE_UI_THREAD();
  const std::string& cmd = request.cmd;
  if (request.is_private) {
    ReplyError(callback, 403, "not available in private windows");
    return;
  }
  if (!worker_) {
    ReplyError(callback, 503, "not available");
    return;
  }
  std::shared_ptr<Shared> shared = shared_;
  std::weak_ptr<bool> weak_alive = alive_;
  ReliabilityFeature* self = this;
  auto reply_status = [shared, weak_alive, self, callback] {
    auto alive = weak_alive.lock();
    if (!alive || !*alive || !self->worker_) return ReplyError(callback, 503, "not available");
    self->worker_->Post([shared, weak_alive, self, callback](db::Database&) {
      Status status = shared->Collect();
      PostToUi([weak_alive, self, callback, status] {
        auto alive = weak_alive.lock();
        if (!alive || !*alive) return ReplyError(callback, 503, "not available");
        ReplyDictionary(callback, self->StatusToDictionary(status));
      });
    });
  };

  if (cmd == "reliability.status") {
    reply_status();
    return;
  }
  if (cmd == "reliability.crashes") {
    worker_->Post([shared, callback](db::Database&) {
      const std::vector<CrashItem> items = shared->ListCrashes(kMaxCrashItems);
      PostToUi([callback, items, enabled = !shared->crash_dir.empty()] {
        CefRefPtr<CefDictionaryValue> out = CefDictionaryValue::Create();
        out->SetBool("enabled", enabled);
        CefRefPtr<CefListValue> list = CefListValue::Create();
        for (const CrashItem& item : items) {
          CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
          d->SetString("id", item.name);
          d->SetDouble("timeMs", static_cast<double>(item.time_ms));
          d->SetString("process", item.process_type);
          d->SetString("processLabel", reliability::ProcessTypeLabel(item.process_type));
          d->SetBool("browser", reliability::IsBrowserProcessType(item.process_type));
          d->SetDouble("sizeBytes", static_cast<double>(item.size));
          d->SetBool("isNew", item.is_new);
          list->SetDictionary(list->GetSize(), d);
        }
        out->SetList("items", list);
        ReplyDictionary(callback, out);
      });
    });
    return;
  }
  if (cmd == "reliability.saveCrashReport") {
    const std::string id = request.args->GetType("id") == VTYPE_STRING
                               ? request.args->GetString("id").ToString()
                               : std::string();
    if (!reliability::IsCrashDumpName(id) || id.find_first_of("/\\") != std::string::npos ||
        id.find("..") != std::string::npos) {
      ReplyError(callback, 400, "id must be a crash report id");
      return;
    }
    if (crash_dir_.empty()) {
      ReplyError(callback, 409, "crash reports are off in this build");
      return;
    }
    SaveCrashReport(id, request.window_id, callback);
    return;
  }
#if VEYRA_TEST_HOOKS
  if (cmd == "reliability.crashTest") {
    // Test builds (tests/reliability/crashreport_e2e*): the browser process
    // crashes the way a bug would (an access violation Crashpad catches).
    ReplyOk(callback);
    LOG(WARNING) << "reliability: crashing the browser process on purpose (test)";
    PostDelayedToUi(
        [] {
          volatile int* volatile nowhere = nullptr;
          *nowhere = 42;
        },
        300);
    return;
  }
#endif
  if (cmd == "reliability.setHardwareAcceleration") {
    if (request.args->GetType("enabled") != VTYPE_BOOL) {
      ReplyError(callback, 400, "enabled: expected a boolean");
      return;
    }
    // Observers (BroadcastChanged) run before the reply.
    gpu::SetHardwareAccelerationSetting(request.args->GetBool("enabled"), [callback](bool ok) {
      if (!ok) return ReplyError(callback, 500, "cannot save the setting");
      CefRefPtr<CefDictionaryValue> out = CefDictionaryValue::Create();
      out->SetBool("ok", true);
      out->SetBool("restartRequired",
                   gpu::HardwareAccelerationSetting() != gpu::HardwareAccelerationActive());
      ReplyDictionary(callback, out);
    });
    return;
  }
  if (cmd == "reliability.runNow") {
    RunMaintenance(/*force=*/true, reply_status);
    return;
  }

  // Database argument: a protected database of this profile, by file name.
  auto db_path = [&](std::string* out) {
    const CefRefPtr<CefDictionaryValue>& args = request.args;
    if (args->GetType("db") != VTYPE_STRING) return false;
    const std::string file = args->GetString("db").ToString();
    if (!reliability::IsProtectedDatabaseName(file)) return false;
    if (file == "profiles.db" && !profiles_db_.empty()) {
      *out = profiles_db_;
    } else {
      *out = data_dir_ + "/" + file;
    }
    return true;
  };

  if (cmd == "reliability.restore") {
    std::string path;
    if (!db_path(&path) || request.args->GetType("backup") != VTYPE_STRING) {
      ReplyError(callback, 400, "db and backup are required");
      return;
    }
    const std::string backup = request.args->GetString("backup").ToString();
    int64_t t = 0;
    if (!db::ParseBackupFileName(backup, db::DbStem(path), &t)) {
      ReplyError(callback, 400, "not a backup of this database");
      return;
    }
    worker_->Post([path, backup, weak_alive, self, callback](db::Database&) {
      std::string error = "no such backup";
      bool ok = false;
      std::error_code ec;
      if (fs::exists(veyra::PathFromUtf8(path), ec)) {
        for (const db::BackupFile& b : db::ListBackups(path)) {
          if (b.name == backup) {
            ok = db::ScheduleRestore(path, b.path, &error);
            break;
          }
        }
      } else {
        error = "no such database";
      }
      LOG(WARNING) << "reliability: restore of " << FileName(path) << " from " << backup
                   << (ok ? " scheduled for the next start" : " refused: " + error);
      PostToUi([weak_alive, self, callback, ok, error] {
        if (!ok) return ReplyError(callback, 409, error);
        CefRefPtr<CefDictionaryValue> out = CefDictionaryValue::Create();
        out->SetBool("ok", true);
        out->SetBool("restartRequired", true);
        ReplyDictionary(callback, out);
        if (auto alive = weak_alive.lock(); alive && *alive) self->BroadcastChanged();
      });
    });
    return;
  }
  if (cmd == "reliability.cancelRestore") {
    std::string path;
    if (!db_path(&path)) {
      ReplyError(callback, 400, "db is required");
      return;
    }
    worker_->Post([path, weak_alive, self, callback](db::Database&) {
      const bool ok = db::CancelRestore(path);
      PostToUi([weak_alive, self, callback, ok] {
        if (!ok) return ReplyError(callback, 500, "cannot cancel the restore");
        ReplyOk(callback);
        if (auto alive = weak_alive.lock(); alive && *alive) self->BroadcastChanged();
      });
    });
    return;
  }
  if (cmd == "reliability.openFolder") {
    const std::string folder = request.args->GetType("folder") == VTYPE_STRING
                                   ? request.args->GetString("folder").ToString()
                                   : std::string();
    std::string target;
    bool reveal = false;
    if (folder == "backups") {
      target = db::BackupDirFor(data_dir_ + "/x.db");
    } else if (folder == "crashes") {
      // macOS: Crashpad's database is the user data root itself; its
      // finished reports are in completed/.
      target = crash_dir_ == root_ ? crash_dir_ + "/completed" : crash_dir_;
      if (target.empty()) {
        ReplyError(callback, 409, "crash reports are off in this build");
        return;
      }
    } else if (folder == "logs") {
      target = log_path_;
      reveal = true;
    } else {
      ReplyError(callback, 400, "folder must be backups, crashes or logs");
      return;
    }
    // In tests the folder is only resolved: no Explorer window pops up.
    const bool open = !test_mode_;
    worker_->Post([target, reveal, open, callback](db::Database&) {
      std::error_code ec;
      if (!reveal) fs::create_directories(veyra::PathFromUtf8(target), ec);
      const bool ok = !open || (reveal ? platform::RevealFile(target) : platform::OpenFolder(target));
      PostToUi([callback, ok] {
        ok ? ReplyOk(callback) : ReplyError(callback, 500, "cannot open the folder");
      });
    });
    return;
  }
  ReplyError(callback, 404, "unknown command");
}

VEYRA_REGISTER_FEATURE(ReliabilityFeature);

}  // namespace veyra
