// "downloads" feature: the CefDownloadHandler of every window. Chooses the
// target path (downloads.directory / downloads.askWhere prefs, or
// --veyra-download-dir for tests), tracks every download with its control
// callback, keeps the list in <DataDir>/downloads.db (DownloadStore on its own
// DbWorker thread; private-window downloads stay in memory), checks
// Mark-of-the-Web after completion, shows taskbar progress, serves the
// downloads bridge commands (docs/bridge/downloads.md) to the sidebar and
// veyra://downloads/, and opens that page on Ctrl+J. Downloads started by a
// "Save link / image / video as" menu item always show the save dialog, like
// Chrome (core/save_as.h explains how they are recognized).
//
// DL-010: a few risky downloads are held before they are saved (Keep /
// Discard in the list and a notice; core/download_risk.h says which), and
// Chromium's "download multiple files" prompt is answered by a notice.
//
// Covers: DL-001, DL-002 (folder, ask where, save as), DL-003, DL-004 (open confirm), DL-010,
//         DL-005 (events for the sidebar indicator), DL-006 (Windows taskbar),
//         INC-006, KEY (Ctrl+J)

#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "app/features/downloads/core/download_gesture.h"
#include "app/features/downloads/core/download_model.h"
#include "app/features/downloads/core/download_risk.h"
#include "app/features/downloads/core/save_as.h"
#include "app/features/feature.h"
#include "app/services/db/db_worker.h"
#include "include/cef_browser.h"
#include "veyra_build_config.h"

namespace veyra {

namespace downloads {
class DownloadStore;
}

class DownloadsFeature : public Feature {
 public:
  DownloadsFeature();
  ~DownloadsFeature() override;

  std::string_view name() const override { return "downloads"; }
  void Start(FeatureHost& host) override;
  void Shutdown() override;

  void OnWindowClosed(int window_id, bool last_window) override;
  std::vector<commands::CommandSpec> Commands() const override;
  bool RunCommand(std::string_view id, const TabInfo& active) override;

  bool AllowCommandFromPage(std::string_view page_host, std::string_view cmd) const override;
  void HandleCommand(const BridgeRequest& request, BridgeCallback callback) override;

  CefRefPtr<CefDownloadHandler> GetDownloadHandler() override;
  void OnSaveAsCommand(int browser_id, const std::string& url) override;
  bool OnNavigationStarting(int browser_id, bool main_frame, const std::string& url, bool user_gesture,
                            uint32_t transition, bool is_redirect) override;
  bool OnPermissionPrompt(const TabInfo& tab, const std::string& requesting_origin, uint32_t permissions,
                          CefRefPtr<CefPermissionPromptCallback> callback) override;
  void OnTabClosed(const TabInfo& info, bool window_closing) override;

  // CefDownloadHandler calls, forwarded by the handler (UI thread).
  bool CanDownload(CefRefPtr<CefBrowser> browser, const std::string& url);
  bool BeforeDownload(CefRefPtr<CefBrowser> browser, CefRefPtr<CefDownloadItem> item,
                      const std::string& suggested_name,
                      CefRefPtr<CefBeforeDownloadCallback> callback);
  void DownloadUpdated(CefRefPtr<CefBrowser> browser, CefRefPtr<CefDownloadItem> item,
                       CefRefPtr<CefDownloadItemCallback> callback);

  // PG-007 (screenshot tool, app/features/screenshot): saves |bytes| as a new file |name| (made unique: "name (1).png")
  // in the downloads folder (downloads.directory, else the OS Downloads folder; never asks) on the file thread and
  // lists it as a finished download (private: memory only, INC-006). |done| (UI thread) gets the full path, "" if
  // it could not be written.
  void SaveGeneratedFile(const std::string& name, const std::string& mime, std::vector<uint8_t> bytes,
                         bool is_private, std::function<void(const std::string& path)> done);

#if VEYRA_TEST_HOOKS
  // Tests: every entry, listed or not (a cancelled save dialog leaves none).
  size_t EntryCountForTest() const { return entries_.size(); }
#endif

  // UI-thread state shared with posted tasks, which may outlive the feature.
  struct Shared;

 private:
  // Where and how a download is saved once it may go ahead.
  struct Target {
    std::string dir;       // Configured folder ("" = the OS Downloads folder).
    std::string last_dir;  // Folder the save dialog proposes.
    std::string name;      // Sanitized file name.
    bool ask = false;      // Show the save dialog.
  };
  struct Entry {
    downloads::DownloadRecord rec;
    bool live = false;  // Started in this session: Chromium still knows it.
    uint32_t cef_id = 0;
    CefRefPtr<CefDownloadItemCallback> control;
    int browser_id = 0;
    std::string referrer;  // Tab URL when it started (memory only, for MOTW).
    std::string reserved;  // Reserved target path (folded), released at the end.
    bool choosing = false;  // Its save dialog is open: not listed yet (DL-002).
    // DL-010: the target is not chosen yet (being assessed, or held until
    // Keep / Discard). Chromium waits for this callback and writes the bytes
    // to a temporary file meanwhile; |target| is what to continue with.
    CefRefPtr<CefBeforeDownloadCallback> pending;
    Target target;
    bool assessing = false;  // Waiting for the page's answer: not listed yet.
    std::string temp_path;   // Chromium's temporary file while |pending|.
    // Its tab closed while it ran: CEF reports nothing more about it, so the
    // file itself is followed (CheckOrphans).
    bool orphan = false;
    int64_t orphan_change_ms = 0;  // Last time its file grew.
  };
  struct BrowserRef {
    CefRefPtr<CefBrowser> browser;
    bool is_private = false;
  };

  Entry* EnsureEntry(CefRefPtr<CefBrowser> browser, CefRefPtr<CefDownloadItem> item);
  void OnTargetChosen(int64_t id, const std::string& path, bool ask);
  // Picks the target path on the file thread and continues the download.
  void ChooseTarget(int64_t id);
  // DL-010: whether |id| may be saved now; continues or holds it.
  void Decide(int64_t id, const downloads::RiskInput& input);
  void Hold(int64_t id, downloads::RiskReason reason);
  void Keep(int64_t id);
  // A held download is cancelled (Chromium deletes its temporary file) and
  // removed from the list.
  void Discard(int64_t id);
  void ShowHeldNotice();
  bool WarnRisky() const;
  // Asks the page of |browser| whether the user ever interacted with it.
  void AskUserActivation(CefRefPtr<CefBrowser> browser, std::function<void(downloads::Gesture)> done);
  // DL-003: Mark-of-the-Web repair of a finished download.
  void RepairMotw(const Entry& e);
  // Downloads whose tab closed (CEF stops reporting them): followed by
  // their file until it is complete.
  void ScheduleOrphanCheck(int64_t delay_ms);
  void CheckOrphans();
  struct OrphanSeen {
    int64_t id = 0;
    int64_t size = -1;    // -1: the file is gone.
    bool marked = false;  // Mark-of-the-Web / quarantine: Chromium finished it.
  };
  void OnOrphansSeen(const std::vector<OrphanSeen>& seen);
  void AnswerMultiple(bool allow);
  void ReleaseReservation(Entry& e);
  void Persist(const downloads::DownloadRecord& rec);
  void RemoveEntries(const std::vector<int64_t>& ids);
  void EnforceCap();
  void Emit(int64_t id, bool force);
  void BroadcastItems(const std::vector<int64_t>& ids);
  void UpdateTaskbar();
  bool WindowIsPrivate(int window_id) const;
  // Listed for this caller (a download whose save dialog is still open is
  // not listed yet: DL-002).
  bool Visible(const Entry& e, bool caller_private) const {
    return !e.choosing && !e.assessing && (!e.rec.is_private || caller_private);
  }
  CefRefPtr<CefBrowser> BrowserForRetry(const Entry& e);
  void Post(std::function<void(downloads::DownloadStore&)> task);

  std::shared_ptr<Shared> shared_;
  CefRefPtr<CefDownloadHandler> handler_;
  std::map<int64_t, Entry> entries_;  // By id; ids grow with time.
  std::map<uint32_t, int64_t> by_cef_;
  std::set<uint32_t> ignored_cef_;    // Removed from the list while running.
  std::map<int, BrowserRef> browsers_;
  downloads::ProgressThrottle throttle_{250};
  std::set<int64_t> trailing_;        // Delayed progress event scheduled.
  std::set<void*> taskbar_windows_;
  downloads::SaveAsRequests save_as_;  // Recent "Save ... as" menu commands.
  downloads::GestureTracker gesture_;  // DL-010: user actions behind downloads.
  // DL-010: the answer per site ("scheme://host:port") to "download multiple
  // files?", for this session only.
  std::map<std::string, bool> multiple_decisions_;
  // DL-010: the "multiple files" prompt waiting for an answer (one at a time;
  // Chromium does not ask again while one is open).
  CefRefPtr<CefPermissionPromptCallback> multiple_prompt_;
  std::string multiple_origin_;
  int multiple_tab_ = 0;
  bool orphan_check_scheduled_ = false;
  int64_t next_id_ = 1;
  // DL-008: "<id>\n<path>" -> category from the file's first bytes. Used on
  // the file thread only (downloads.list).
  std::shared_ptr<std::map<std::string, std::string>> kind_cache_ =
      std::make_shared<std::map<std::string, std::string>>();

  // Database thread only.
  std::unique_ptr<downloads::DownloadStore> store_;
  // Declared last so it is destroyed (joined) first.
  std::unique_ptr<db::DbWorker> worker_;
};

}  // namespace veyra
