// --veyra-reliability-test[=main|restored|applied]: end-to-end checks of
// reliability and diagnostics, driven from the first window (a VeyraWindow
// member kept out of veyra_window.cc). tests/reliability/reliability_e2e.ps1
// runs the phases against one temporary profile:
//
//  main      integrity check + backups ran (REL-002/003); a forced backup
//            prunes old copies down to 7; disk full injected into
//            session.db (db::DbWorker::SetSizeLimitForTesting, a real
//            SQLITE_FULL) -> the notice bar tells the user once, the file
//            stays intact, the pending snapshot is written once there is
//            room (REL-009); a page with an endless loop -> the hung-page
//            notice, Wait asks again later, Close page shows the crashed
//            page (SES-006); chrome://crash -> crashed page (SES-004) and a
//            local crash report (SES-010); chrome://gpucrash -> pages still
//            render afterwards and the restart is counted; two more GPU
//            crashes -> the notice offers turning hardware acceleration
//            off, its button saves that (SES-005); a Shields list update
//            that fails (404 from the loopback fixture server,
//            --veyra-test-shields-list-url=fixtures) records the error for
//            the Shields settings only, keeps the engine, shows no notice
//            and pages still load (REL-004).
//  restored  (the script damaged bookmarks.db in between) the file was
//            moved aside and the latest backup restored with its bookmark,
//            and the notice says so (REL-002/005); the settings page's
//            System section schedules a restore of history.db; this run
//            started with --disable-gpu (the saved choice) and the settings
//            bridge turns hardware acceleration back on (SES-005).
//  applied   the scheduled restore was applied at startup; no
//            --disable-gpu any more.
//
// "RELTEST <check> PASS|FAIL" and "RELTEST screenshot <name>" (the script
// captures the window then) in the debug log; "RELTEST RESULT PASS|FAIL";
// exit code 0 only on pass.
//
// Covers: REL-002, REL-003, REL-004, REL-005, REL-009, SES-004, SES-005,
// SES-006, SES-010

#include <filesystem>
#include <string>
#include <system_error>
#include <vector>

#include "app/core/error_pages.h"
#include "app/core/gpu_crashes.h"
#include "app/core/profile_hub.h"
#include "app/core/settings.h"
#include "app/features/reliability/core/gpu_crashes.h"
#include "app/features/shields/list_updater.h"
#include "app/services/shields/shields_service.h"
#include "app/core/veyra_app.h"
#include "app/core/veyra_window.h"
#include "app/platform/tab_host.h"
#include "app/services/db/database.h"
#include "app/services/db/db_worker.h"
#include "app/services/db/health.h"
#include "app/services/db/recovery.h"
#include "app/services/util/utf8_path.h"
#include "include/base/cef_callback.h"
#include "include/base/cef_logging.h"
#include "include/cef_command_line.h"
#include "include/cef_crash_util.h"
#include "include/cef_parser.h"
#include "include/wrapper/cef_closure_task.h"

namespace veyra {
namespace {

namespace fs = std::filesystem;

constexpr char kPad[] = "RELTEST-PAD";
constexpr char kBookmarkUrl[] = "https://reltest.invalid/bookmark";
// A page that stops handling input a moment after its first paint (Chromium
// drops input that arrives before a page has painted). Its blocking
// listeners make Chromium deliver input to the (looping) main thread instead
// of acknowledging it on the compositor thread; unacknowledged input is what
// the hang monitor waits for.
constexpr char kHungUrl[] =
    "data:text/html,<title>Endless loop</title><body onmousedown='0' onkeydown='0'>"
    "<h1>This page will stop responding</h1><script>"
    "addEventListener('wheel',()=>{},{passive:false});"
    "setTimeout(()=>{for(;;){}},1500)</script>";
constexpr char kAfterGpuUrl[] = "data:text/html,<title>AfterGpu</title><h1>After GPU crash</h1>";
constexpr char kAfterShieldsUrl[] =
    "data:text/html,<title>AfterShields</title><h1>After a failed list update</h1>";

struct RelTestState {
  bool ok = true;
  std::string phase;
  int polls = 0;
  int hung_tab = 0;
  int crash_tab = 0;
  int gpu_tab = 0;
  int gpu_crashes = 0;  // gpu::CrashesThisRun() after the last crash.
  int shields_tab = 0;
  int crash_reports_before = -1;
  std::vector<int> big_tabs;
  // Latest reliability.status reply (parsed), refreshed by the poll steps.
  CefRefPtr<CefDictionaryValue> status;
  bool status_pending = false;
  int call_seq = 0;  // Only the newest call's reply counts.
  bool reply_ok = false;
  std::string reply;
};

RelTestState& T() {
  static RelTestState state;
  return state;
}

void Check(const char* what, bool ok, const std::string& detail = {}) {
  LOG(WARNING) << "RELTEST " << what << (ok ? " PASS" : " FAIL")
               << (detail.empty() ? "" : " ") << detail;
  if (!ok) T().ok = false;
}

class RelTestCallback : public CefMessageRouterBrowserSide::Callback {
 public:
  explicit RelTestCallback(std::function<void(bool, const std::string&)> done)
      : done_(std::move(done)) {}
  void Success(const CefString& response) override {
    if (done_) done_(true, response.ToString());
  }
  void Success(const void*, size_t) override {
    if (done_) done_(true, std::string());
  }
  void Failure(int code, const CefString& message) override {
    if (done_) done_(false, std::to_string(code) + " " + message.ToString());
  }

 private:
  std::function<void(bool, const std::string&)> done_;
  IMPLEMENT_REFCOUNTING(RelTestCallback);
};

CefRefPtr<CefDictionaryValue> ParseObject(const std::string& json) {
  CefRefPtr<CefValue> v = CefParseJSON(json, JSON_PARSER_RFC);
  return v && v->GetType() == VTYPE_DICTIONARY ? v->GetDictionary() : nullptr;
}

// The database entry |file| of a status reply (null if missing).
CefRefPtr<CefDictionaryValue> DbEntry(CefRefPtr<CefDictionaryValue> status, const std::string& file) {
  if (!status) return nullptr;
  CefRefPtr<CefListValue> list = status->GetList("databases");
  for (size_t i = 0; list && i < list->GetSize(); ++i) {
    CefRefPtr<CefDictionaryValue> d = list->GetDictionary(i);
    if (d && d->GetString("file").ToString() == file) return d;
  }
  return nullptr;
}

size_t BackupCount(CefRefPtr<CefDictionaryValue> db) {
  CefRefPtr<CefListValue> list = db ? db->GetList("backups") : nullptr;
  return list ? list->GetSize() : 0;
}

int CrashCount(CefRefPtr<CefDictionaryValue> status) {
  CefRefPtr<CefDictionaryValue> c = status ? status->GetDictionary("crashReports") : nullptr;
  return c ? c->GetInt("count") : -1;
}

std::string Utf8(const fs::path& p) {
  const auto s = p.u8string();
  return std::string(s.begin(), s.end());
}

// Rows of a read-only query on a database file (test helper, UI thread:
// the files are tiny).
int64_t CountRows(const std::string& path, const std::string& sql) {
  std::unique_ptr<db::Database> conn = db::Database::OpenReadOnly(path);
  if (!conn) return -1;
  auto stmt = conn->Prepare(sql);
  return stmt && stmt->Step() ? stmt->ColumnInt64(0) : -1;
}

}  // namespace

void VeyraWindow::RunReliabilityTestStep(int step) {
  RelTestState& t = T();
  if (!window_ || closing_) return;
  auto next = [this](int s, int delay_ms) {
    CefPostDelayedTask(TID_UI,
                       base::BindOnce(&VeyraWindow::RunReliabilityTestStep,
                                      CefRefPtr<VeyraWindow>(this), s),
                       delay_ms);
  };
  // Calls a feature command as the sidebar would; the reply lands in
  // t.reply_ok / t.reply (and t.status for reliability.status/runNow).
  auto call = [this](const std::string& cmd, CefRefPtr<CefDictionaryValue> args) {
    RelTestState& s = T();
    Feature* f = Features().FindForCommand(cmd);
    s.status_pending = true;
    const int seq = ++s.call_seq;
    s.reply.clear();
    if (!f) {
      s.status_pending = false;
      s.reply_ok = false;
      s.reply = "no feature";
      return;
    }
    BridgeRequest req;
    req.cmd = cmd;
    req.args = args ? args : CefDictionaryValue::Create();
    req.page_host = "ui";
    req.window_id = window_id_;
    const bool is_status = cmd == "reliability.status" || cmd == "reliability.runNow";
    f->HandleCommand(req, new RelTestCallback([is_status, seq](bool ok, const std::string& json) {
      RelTestState& st = T();
      if (seq != st.call_seq) return;
      st.status_pending = false;
      st.reply_ok = ok;
      st.reply = json;
      if (ok && is_status) st.status = ParseObject(json);
    }));
  };
  auto finish = [this, &t] {
    LOG(WARNING) << "RELTEST RESULT " << (t.ok ? "PASS" : "FAIL");
    SetBrowserExitCode(t.ok ? 0 : 1);
    db::DbWorker::SetSizeLimitForTesting("session.db", false);
    window_->Close();
  };
  // Sends input the page cannot handle while it loops (Chromium's hang
  // monitor only counts unacknowledged input events).
  auto poke = [this](int tab_id) {
    Tab* tab = FindTabById(tab_id);
    if (!tab || !tab->browser) return;
    CefRefPtr<CefBrowserHost> host = tab->browser->GetHost();
    // Key events only reach a focused page (the window itself may be in the
    // background while the test runs).
    host->SetFocus(true);
    // Real window messages (CEF's Send*Event calls are meant for windowless
    // browsers), then the CEF calls as a fallback.
    platform::PostTestInputToTabWindow(host->GetWindowHandle());
    CefMouseEvent mouse;
    mouse.x = 40;
    mouse.y = 40;
    host->SendMouseMoveEvent(mouse, false);
    host->SendMouseClickEvent(mouse, MBT_LEFT, false, 1);
    host->SendMouseClickEvent(mouse, MBT_LEFT, true, 1);
    host->SendMouseWheelEvent(mouse, 0, -120);
    CefKeyEvent key;
    key.windows_key_code = 'X';
    key.native_key_code = 0x2D;  // Scan code of X.
    key.type = KEYEVENT_RAWKEYDOWN;
    host->SendKeyEvent(key);
    key.type = KEYEVENT_CHAR;
    key.windows_key_code = 'x';
    key.character = key.unmodified_character = 'x';
    host->SendKeyEvent(key);
    key.type = KEYEVENT_KEYUP;
    key.windows_key_code = 'X';
    host->SendKeyEvent(key);
  };
  auto has_notice = [this](const std::string& id) {
    return notice_bar_ && notice_bar_->visible() && notice_bar_->id() == id;
  };
  auto on_crashed_page = [this](int tab_id) {
    Tab* tab = FindTabById(tab_id);
    if (!tab || !tab->browser) return false;
    ErrorPageParams params;
    return ParseErrorPageUrl(tab->browser->GetMainFrame()->GetURL().ToString(), &params) &&
           params.kind == ErrorPageKind::kCrashed;
  };
  const std::string data_dir = profile_->data_dir();

  if (step == 0) {
    t.phase = CefCommandLine::GetGlobalCommandLine()->GetSwitchValue("veyra-reliability-test").ToString();
    if (t.phase.empty()) t.phase = "main";
    LOG(WARNING) << "RELTEST phase " << t.phase;
    db::DbWorker::SetRetryDelayForTesting(std::chrono::milliseconds(2000));
    if (t.phase == "restored") return next(300, 2000);
    if (t.phase == "applied") return next(400, 2000);
    // Single checks (development): the hung page or the GPU crash only.
    if (t.phase == "hung" || t.phase == "gpu") {
      const bool hung = t.phase == "hung";
      NewTab(hung ? kHungUrl : "data:text/html,<title>GpuCrash</title>", /*activate=*/true);
      (hung ? t.hung_tab : t.gpu_tab) = tabs_.back()->id;
      return next(hung ? 7 : 15, 1500);
    }
  }

  switch (step) {
    // ------------------------------------------------------------- main
    case 0: {
      CefRefPtr<CefDictionaryValue> args = CefDictionaryValue::Create();
      args->SetString("title", "RELTEST bookmark");
      args->SetString("url", kBookmarkUrl);
      call("bookmarks.add", args);
      t.polls = 0;
      return next(1, 1000);
    }
    case 1: {  // The first maintenance (delay set by the script) has run.
      if (!t.status_pending) call("reliability.status", nullptr);
      const double last_run = t.status ? t.status->GetDouble("lastRunMs") : 0;
      if (last_run <= 0 && ++t.polls < 40) return next(1, 500);
      bool backups = true;
      std::string missing;
      for (const char* file : {"bookmarks.db", "history.db", "session.db", "prefs.db", "profiles.db"}) {
        if (BackupCount(DbEntry(t.status, file)) == 0) {
          backups = false;
          missing += std::string(" ") + file;
        }
      }
      Check("integrity-check-ran", last_run > 0 && t.status->GetBool("lastCheckOk"));
      Check("backups-created", backups, missing.empty() ? "" : "missing:" + missing);
      // Seed 8 old copies of the newest history backup, then force a backup.
      const std::string history = data_dir + "/history.db";
      const std::vector<db::BackupFile> existing = db::ListBackups(history);
      int seeded = 0;
      if (!existing.empty()) {
        for (int day = 1; day <= 8; ++day) {
          const int64_t old_ms = (1767225600LL + day * 86400LL) * 1000;  // Jan 2026.
          std::error_code ec;
          fs::copy_file(veyra::PathFromUtf8(existing.front().path),
                        veyra::PathFromUtf8(db::BackupDirFor(history) + "/" +
                                   db::BackupFileName("history", old_ms)),
                        fs::copy_options::overwrite_existing, ec);
          if (!ec) ++seeded;
        }
      }
      Check("backup-seeded", seeded == 8);
      call("reliability.runNow", nullptr);
      t.polls = 0;
      return next(2, 500);
    }
    case 2: {
      if (t.status_pending && ++t.polls < 60) return next(2, 500);
      CefRefPtr<CefDictionaryValue> history = DbEntry(t.status, "history.db");
      const size_t count = BackupCount(history);
      const double newest = count ? history->GetList("backups")->GetDictionary(0)->GetDouble("timeMs") : 0;
      const double now = static_cast<double>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                                 std::chrono::system_clock::now().time_since_epoch())
                                                 .count());
      Check("backup-rotated", count == db::kBackupsKept && now - newest < 120000,
            "count=" + std::to_string(count));
      // REL-009: disk full in session.db, then enough session changes to
      // need new pages.
      db::DbWorker::SetSizeLimitForTesting("session.db", true);
      std::string pad(2500, 'x');
      for (int i = 0; i < 6; ++i) {
        NewTab("data:text/html,<title>" + std::string(kPad) + std::to_string(i) + "</title>" + pad,
               /*activate=*/false);
        t.big_tabs.push_back(tabs_.back()->id);
      }
      t.polls = 0;
      return next(3, 1000);
    }
    case 3: {
      if (!has_notice("reliability.disk") && ++t.polls < 20) return next(3, 1000);
      Check("disk-full-notice", has_notice("reliability.disk"),
            notice_bar_ ? notice_bar_->text() : "");
      LOG(WARNING) << "RELTEST screenshot disk-full";
      return next(4, 2500);
    }
    case 4: {
      std::string detail;
      Check("disk-full-no-corruption", db::VerifyDatabaseFile(data_dir + "/session.db", &detail), detail);
      // The user closes the notice; more failed writes must not bring it back.
      if (notice_bar_ && notice_bar_->visible()) OnNoticeClicked(notice_bar_->id(), -1);
      NewTab("data:text/html,<title>" + std::string(kPad) + "-more</title>" + std::string(2500, 'y'),
             /*activate=*/false);
      t.big_tabs.push_back(tabs_.back()->id);
      return next(5, 8000);
    }
    case 5: {
      Check("disk-full-told-once", !has_notice("reliability.disk"));
      db::DbWorker::SetSizeLimitForTesting("session.db", false);
      // Lifting the cap is seen before the worker's next task; the pending
      // snapshot is retried after the (test) retry delay.
      NewTab("data:text/html,<title>after</title>", /*activate=*/false);
      t.big_tabs.push_back(tabs_.back()->id);
      t.polls = 0;
      return next(6, 2000);
    }
    case 6: {
      const int64_t rows = CountRows(data_dir + "/session.db",
                                     "SELECT COUNT(*) FROM snapshot_tabs WHERE title LIKE '" +
                                         std::string(kPad) + "%'");
      if (rows < 7 && ++t.polls < 15) return next(6, 1000);
      Check("disk-full-retried", rows >= 7, "rows=" + std::to_string(rows));
      CloseTabs(t.big_tabs);
      return next(23, 3000);  // Let the closed tabs' browsers go first.
    }
    case 23:
      // SES-006: a page that stops responding.
      NewTab(kHungUrl, /*activate=*/true);
      t.hung_tab = tabs_.back()->id;
      t.polls = 0;
      return next(7, 1500);
    case 7: {
      // Hidden tabs have no hang monitor: keep the page in front.
      if (active_tab_id_ != t.hung_tab) ActivateTab(t.hung_tab);
      const std::string id = "hung:" + std::to_string(t.hung_tab);
      if (!has_notice(id) && ++t.polls < 45) {
        poke(t.hung_tab);
        return next(7, 1000);
      }
      Check("hung-notice", has_notice(id),
            (notice_bar_ ? notice_bar_->text() : std::string()) + " active=" +
                std::to_string(active_tab_id_) + " hung=" + std::to_string(t.hung_tab) +
                " notices=" + std::to_string(notices_.size()));
      LOG(WARNING) << "RELTEST screenshot hung";
      return next(8, 3000);
    }
    case 8: {
      const std::string id = "hung:" + std::to_string(t.hung_tab);
      OnNoticeClicked(id, 0);  // Wait.
      Check("hung-wait-hides", !has_notice(id));
      t.polls = 0;
      return next(9, 1000);
    }
    case 9: {
      const std::string id = "hung:" + std::to_string(t.hung_tab);
      if (!has_notice(id) && ++t.polls < 45) {
        poke(t.hung_tab);
        return next(9, 1000);
      }
      Check("hung-wait-asks-again", has_notice(id));
      OnNoticeClicked(id, 1);  // Close page.
      t.polls = 0;
      return next(10, 1000);
    }
    case 10: {
      if (!on_crashed_page(t.hung_tab) && ++t.polls < 15) return next(10, 1000);
      Check("hung-close-page", on_crashed_page(t.hung_tab));
      if (t.phase == "hung") {
        LOG(WARNING) << "RELTEST screenshot hung-closed";
        return next(21, 2500);
      }
      call("reliability.status", nullptr);
      return next(11, 1000);
    }
    case 11: {
      t.crash_reports_before = CrashCount(t.status);
      NewTab("data:text/html,<title>CrashMe</title>", /*activate=*/true);
      t.crash_tab = tabs_.back()->id;
      return next(12, 2000);
    }
    case 12: {
      if (Tab* tab = FindTabById(t.crash_tab); tab && tab->browser) {
        tab->browser->GetMainFrame()->LoadURL("chrome://crash");
      }
      t.polls = 0;
      return next(13, 2000);
    }
    case 13: {
      if (!on_crashed_page(t.crash_tab) && ++t.polls < 10) return next(13, 1000);
      Check("crash-page", on_crashed_page(t.crash_tab));
      t.polls = 0;
      return next(14, 1000);
    }
    case 14: {
      if (!CefCrashReportingEnabled()) {
        // Builds without crash_reporter.cfg (the dev/test presets) have no
        // Crashpad; the script enables it with -CrashReports.
        LOG(WARNING) << "RELTEST crash-dump-local SKIP (crash reporting is off in this build)";
      } else {
        if (!t.status_pending) call("reliability.status", nullptr);
        const int now_count = CrashCount(t.status);
        if (now_count <= t.crash_reports_before && ++t.polls < 30) return next(14, 1000);
        Check("crash-dump-local", now_count > t.crash_reports_before && t.crash_reports_before >= 0,
              "before=" + std::to_string(t.crash_reports_before) + " after=" + std::to_string(now_count));
      }
      // SES-005: crash the GPU process; Chromium starts a new one.
      NewTab("data:text/html,<title>GpuCrash</title>", /*activate=*/true);
      t.gpu_tab = tabs_.back()->id;
      return next(15, 1500);
    }
    case 15: {
      if (Tab* tab = FindTabById(t.gpu_tab); tab && tab->browser) {
        tab->browser->GetMainFrame()->LoadURL("chrome://gpucrash");
      }
      return next(16, 4000);
    }
    case 16: {
      NewTab(kAfterGpuUrl, /*activate=*/true);
      t.gpu_tab = tabs_.back()->id;
      t.polls = 0;
      return next(17, 1000);
    }
    case 17: {
      Tab* tab = FindTabById(t.gpu_tab);
      const bool loaded = tab && tab->title == "AfterGpu" && ui_browser_;
      if (!loaded && ++t.polls < 15) return next(17, 1000);
      // The page and the sidebar repaint on the new GPU process (checked on
      // the screenshot; a window hidden behind others would not repaint until
      // shown, hence the script's --disable-backgrounding-occluded-windows).
      Check("gpu-recovered", loaded);
      LOG(WARNING) << "RELTEST screenshot gpu";
      t.polls = 0;
      return next(24, 2500);
    }
    case 24: {
      // SES-005: Chromium launched a new GPU process; Veyra counted it
      // (VeyraApp::OnBeforeChildProcessLaunch, app/core/gpu_crashes.h).
      if (gpu::CrashesThisRun() < 1 && ++t.polls < 15) return next(24, 1000);
      Check("gpu-crash-counted", gpu::CrashesThisRun() >= 1,
            "crashes=" + std::to_string(gpu::CrashesThisRun()));
      Check("gpu-no-offer-after-one", !has_notice(gpu::kOfferNoticeId));
      t.gpu_crashes = gpu::CrashesThisRun();
      if (Tab* tab = FindTabById(t.gpu_tab); tab && tab->browser) {
        tab->browser->GetMainFrame()->LoadURL("chrome://gpucrash");
      }
      t.polls = 0;
      return next(25, 2000);
    }
    case 25: {
      // Crash again until the threshold is reached (2 more real crashes).
      const int now = gpu::CrashesThisRun();
      if (now <= t.gpu_crashes && ++t.polls < 15) return next(25, 1000);
      if (now <= t.gpu_crashes) {
        Check("gpu-crash-counted-again", false, "crashes=" + std::to_string(now));
        return next(21, 500);
      }
      t.gpu_crashes = now;
      if (now < reliability::kGpuCrashOfferThreshold) {
        if (Tab* tab = FindTabById(t.gpu_tab); tab && tab->browser) {
          tab->browser->GetMainFrame()->LoadURL("chrome://gpucrash");
        }
        t.polls = 0;
        return next(25, 2000);
      }
      t.polls = 0;
      return next(26, 500);
    }
    case 26: {
      if (!has_notice(gpu::kOfferNoticeId) && ++t.polls < 10) return next(26, 500);
      Check("gpu-offer-notice", has_notice(gpu::kOfferNoticeId),
            "crashes=" + std::to_string(gpu::CrashesThisRun()) + " " +
                (notice_bar_ ? notice_bar_->text() : std::string()));
      Check("gpu-offer-action",
            notice_bar_ && notice_bar_->actions().size() == 1 &&
                notice_bar_->actions()[0] == "Turn off hardware acceleration");
      LOG(WARNING) << "RELTEST screenshot gpu-offer";
      return next(27, 2500);
    }
    case 27:
      OnNoticeClicked(gpu::kOfferNoticeId, 0);  // Turn off hardware acceleration.
      t.polls = 0;
      return next(28, 500);
    case 28: {
      const bool saved = !gpu::HardwareAccelerationSetting();
      if (!saved && ++t.polls < 10) return next(28, 500);
      Check("gpu-setting-saved",
            saved && !reliability::ReadHardwareAccelerationEnabled(RunUserDataRoot()) &&
                gpu::HardwareAccelerationActive());
      Check("gpu-saved-notice", has_notice(gpu::kSavedNoticeId) && !has_notice(gpu::kOfferNoticeId),
            notice_bar_ ? notice_bar_->text() : std::string());
      call("reliability.status", nullptr);
      t.polls = 0;
      return next(29, 500);
    }
    case 29: {
      if (t.status_pending && ++t.polls < 20) return next(29, 500);
      CefRefPtr<CefDictionaryValue> hw = t.status ? t.status->GetDictionary("hardwareAcceleration") : nullptr;
      Check("gpu-status", hw && !hw->GetBool("enabled") && hw->GetBool("activeThisRun") &&
                              hw->GetBool("restartRequired") &&
                              hw->GetInt("crashesThisRun") >= reliability::kGpuCrashOfferThreshold);
      if (has_notice(gpu::kSavedNoticeId)) OnNoticeClicked(gpu::kSavedNoticeId, -1);
      if (t.phase == "gpu") return next(21, 500);
      // REL-004: a Shields list update that fails (the lists come from a
      // 404 on the loopback fixture server) while the user browses.
      shields::ShieldsService& service = shields::ShieldsService::Get();
      Check("shields-ready", service.initialized() && service.standard_ready());
      ListUpdater::Get().UpdateNow();
      NewTab(kAfterShieldsUrl, /*activate=*/true);
      t.shields_tab = tabs_.back()->id;
      t.polls = 0;
      return next(30, 1000);
    }
    case 30: {
      shields::ShieldsService& service = shields::ShieldsService::Get();
      bool all_failed = true;
      int enabled = 0;
      std::string errors;
      for (const shields::ListInfo& l : service.Lists()) {
        if (!l.enabled) continue;
        ++enabled;
        if (l.error.empty()) all_failed = false;
        if (errors.empty()) errors = l.id + ": " + l.error;
      }
      if ((service.updating() || !all_failed) && ++t.polls < 30) return next(30, 1000);
      Check("shields-update-failed", !service.updating() && enabled > 0 && all_failed, errors);
      // The last good copy (here: the bundled lists) keeps blocking.
      Check("shields-engine-kept", service.standard_ready());
      // Errors show in the Shields settings only (ShieldsSection.svelte,
      // "Last update failed"): no notice in the window.
      std::string ids;
      for (const WindowNotice& n : notices_) ids += " " + n.id;
      Check("shields-no-notice", notices_.empty(), ids);
      Tab* tab = FindTabById(t.shields_tab);
      Check("shields-browsing-works", tab && tab->title == "AfterShields",
            tab ? tab->title : std::string("no tab"));
      return next(21, 500);
    }
    case 21:
      return finish();

    // ------------------------------------------------------------- restored
    case 300: {
      db::DbHealth h;
      const bool found = db::HealthRegistry::Get().Find(data_dir + "/bookmarks.db", &h);
      Check("auto-restored", found && h.auto_restored && h.state == db::DbState::kOk,
            found ? std::string("state=") + db::DbStateName(h.state) : "not open");
      bool shown = false;
      for (const WindowNotice& n : notices_) shown = shown || n.id == "reliability.restored:bookmarks.db";
      Check("restored-notice", shown);
      int damaged = 0;
      std::error_code ec;
      for (const auto& e : fs::directory_iterator(
               veyra::PathFromUtf8(db::BackupDirFor(data_dir + "/bookmarks.db") + "/" + db::kDamagedDirName), ec)) {
        if (Utf8(e.path().filename()).rfind("bookmarks-", 0) == 0) ++damaged;
      }
      Check("damaged-kept", damaged >= 1);
      LOG(WARNING) << "RELTEST screenshot restored-notice";
      CefRefPtr<CefDictionaryValue> args = CefDictionaryValue::Create();
      args->SetString("query", "reltest.invalid");
      call("bookmarks.search", args);
      return next(301, 2500);
    }
    case 301: {
      Check("restored-data", t.reply_ok && t.reply.find(kBookmarkUrl) != std::string::npos);
      // Restore UI (veyra://settings/#system), then the same restore
      // through its bridge command.
      NewTab("veyra://settings/#system", /*activate=*/true);
      return next(302, 3500);
    }
    case 302: {
      const std::vector<db::BackupFile> backups = db::ListBackups(data_dir + "/history.db");
      CefRefPtr<CefDictionaryValue> args = CefDictionaryValue::Create();
      args->SetString("db", "history.db");
      args->SetString("backup", backups.empty() ? std::string("none") : backups.front().name);
      call("reliability.restore", args);
      return next(303, 1500);
    }
    case 303: {
      Check("restore-scheduled",
            t.reply_ok && t.reply.find("restartRequired") != std::string::npos &&
                db::HasPendingRestore(data_dir + "/history.db"),
            t.reply);
      // The settings page re-reads the status on reliability.changed.
      LOG(WARNING) << "RELTEST screenshot settings";
      return next(304, 3000);
    }
    case 304: {
      // SES-005: the choice saved in main applies at this start.
      Check("gpu-off-after-restart",
            !gpu::HardwareAccelerationActive() && !gpu::HardwareAccelerationSetting() &&
                CefCommandLine::GetGlobalCommandLine()->HasSwitch("disable-gpu"));
      CefRefPtr<CefDictionaryValue> args = CefDictionaryValue::Create();
      args->SetBool("enabled", true);
      call("reliability.setHardwareAcceleration", args);
      t.polls = 0;
      return next(305, 500);
    }
    case 305: {
      if (t.status_pending && ++t.polls < 20) return next(305, 500);
      Check("gpu-turned-on",
            t.reply_ok && t.reply.find("restartRequired") != std::string::npos &&
                gpu::HardwareAccelerationSetting() &&
                reliability::ReadHardwareAccelerationEnabled(RunUserDataRoot()),
            t.reply);
      return next(306, 500);
    }
    case 306:
      return finish();

    // ------------------------------------------------------------- applied
    case 400: {
      db::DbHealth h;
      const bool found = db::HealthRegistry::Get().Find(data_dir + "/history.db", &h);
      Check("restore-applied", found && h.restored_from_ms > 0 && !h.auto_restored &&
                                   !db::HasPendingRestore(data_dir + "/history.db"));
      bool shown = false;
      for (const WindowNotice& n : notices_) shown = shown || n.id == "reliability.restored:history.db";
      Check("restore-applied-notice", shown);
      Check("gpu-on-after-restart", gpu::HardwareAccelerationActive() &&
                                        !CefCommandLine::GetGlobalCommandLine()->HasSwitch("disable-gpu"));
      return next(401, 500);
    }
    case 401:
    default:
      return finish();
  }
}

}  // namespace veyra
