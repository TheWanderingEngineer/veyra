#include "app/features/downloads/downloads_feature.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <mutex>
#include <utility>

#include "app/core/devtools_call.h"
#include "app/features/downloads/core/danger.h"
#include "app/features/downloads/core/download_store.h"
#include "app/features/downloads/core/file_kind.h"
#include "app/features/downloads/core/file_names.h"
#include "app/features/downloads/core/save_as.h"
#include "app/features/downloads/download_platform.h"
#include "app/features/meters/core/meters_math.h"
#include "app/services/prefs/prefs.h"
#include "app/services/util/utf8_path.h"
#include "include/base/cef_callback.h"
#include "include/base/cef_logging.h"
#include "include/cef_command_line.h"
#include "include/cef_request_context.h"
#include "include/cef_task.h"
#include "include/wrapper/cef_closure_task.h"
#include "include/wrapper/cef_helpers.h"
#include "veyra_build_config.h"

namespace veyra {

using downloads::Danger;
using downloads::DownloadRecord;
using downloads::DownloadStore;
using downloads::State;
namespace platform = downloads::platform;

namespace {

constexpr char kPageUrl[] = "veyra://downloads/";
constexpr char kChangedEvent[] = "downloads.changed";
constexpr char kDirectoryPref[] = "downloads.directory";
constexpr char kAskWherePref[] = "downloads.askWhere";
// The folder of the last file saved through the save dialog, proposed the
// next time it shows (like Chrome). Device-local (not synced), never set by
// private windows.
constexpr char kLastSaveDirPref[] = "downloads.lastSaveDir";
// DL-010: hold risky downloads before saving (Settings, Downloads).
constexpr char kWarnRiskyPref[] = "downloads.warnRisky";
constexpr char kHeldNoticeId[] = "downloads.held";
constexpr char kMultipleNoticeId[] = "downloads.multiple";
// How long the page may take to say whether the user interacted with it.
constexpr int64_t kActivationTimeoutMs = 2000;
// An unanswered "download multiple files" prompt is dismissed after this.
constexpr int64_t kMultiplePromptMs = 120000;
// A download whose tab closed and whose file stopped growing this long is
// given up as interrupted.
constexpr int64_t kOrphanStallMs = 10 * 60 * 1000;
// DL-010: Veyra's own interrupt reason (stored like Chromium's): every byte
// arrived, then the file was gone or locked before Chromium could finish it.
// Windows Defender does that to a detected file as soon as Chromium closes
// it (seen with EICAR), so Chromium only reports FILE_FAILED (its quarantine
// step finds the file missing) instead of FILE_VIRUS_INFECTED.
constexpr int kRemovedAfterDownload = 1007;
// Tests: this folder instead of downloads.directory, and downloads.askWhere
// counts as off (keeps automated runs hermetic). "Save ... as" still asks:
// the test answers the dialog itself (app/core/basics_selftest.cc).
#if VEYRA_TEST_HOOKS  // Tests: downloads go to this folder (test builds only).
constexpr char kDownloadDirSwitch[] = "veyra-download-dir";
#endif
constexpr int64_t kMaxTimeMs = 1'000'000'000'000'000;
constexpr int64_t kMaxListItems = static_cast<int64_t>(downloads::kMaxStoredDownloads);

int64_t NowMs() {
  using namespace std::chrono;
  return duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
}

// For "Save ... as" requests (does not jump with the wall clock).
int64_t SteadyMs() {
  using namespace std::chrono;
  return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

void PostDelayedToUi(std::function<void()> task, int64_t delay_ms) {
  CefPostDelayedTask(TID_UI, base::BindOnce([](std::function<void()> t) { t(); }, std::move(task)),
                     delay_ms);
}

// Blocking file work (folder checks, existence, MOTW) stays off the UI thread.
void PostToFileThread(std::function<void()> task) {
  CefPostTask(TID_FILE_USER_VISIBLE,
              base::BindOnce([](std::function<void()> t) { t(); }, std::move(task)));
}

std::filesystem::path ToPath(const std::string& utf8) { return veyra::PathFromUtf8(utf8); }

std::string ParentDir(const std::string& path) {
  const std::u8string s = ToPath(path).parent_path().u8string();
  return std::string(s.begin(), s.end());
}

bool Exists(const std::string& path) {
  std::error_code ec;
  return !path.empty() && std::filesystem::exists(ToPath(path), ec);
}

// Key for reserved target paths: Windows file names are case-insensitive.
std::string Fold(const std::string& path) {
  std::string out = path;
  for (char& c : out) {
    if (c == '\\') c = '/';
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
  }
  return out;
}

State StateOf(CefRefPtr<CefDownloadItem> item) {
  if (item->IsComplete()) return State::kComplete;
  if (item->IsCanceled()) return State::kCancelled;
  if (item->IsInterrupted()) return State::kInterrupted;
  if (item->IsPaused()) return State::kPaused;
  return State::kInProgress;
}

// Coarse reason for the UI (cef_download_interrupt_reason_t ranges).
const char* ErrorCategory(int reason) {
  // DL-010: the antivirus (Windows: Defender through IAttachmentExecute,
  // when Chromium marks the file) removed it or a policy blocked it.
  if (reason == 7) return "virus";     // FILE_VIRUS_INFECTED
  if (reason == 11) return "blocked";  // FILE_BLOCKED
  if (reason == 12) return "security"; // FILE_SECURITY_CHECK_FAILED
  if (reason == kRemovedAfterDownload) return "removed";
  if (reason >= 1 && reason < 20) return "file";
  if (reason >= 20 && reason < 30) return "network";
  if (reason >= 30 && reason < 40) return "server";
  if (reason == 41) return "shutdown";
  if (reason == 50) return "crash";
  return "";
}

bool IsWebUrl(const std::string& url) {
  return url.rfind("https://", 0) == 0 || url.rfind("http://", 0) == 0;
}

// DL-010: the notice bar's words for a held download (the list says the same:
// ui/src/components/downloads/model.ts heldMessage).
std::string HeldText(const std::string& reason, const std::string& file_name) {
  const std::string name = "\"" + file_name + "\"";
  if (reason == "shell-file") {
    return name + " is a Windows shortcut-type file that can leak your Windows sign-in just by being shown in a "
                  "folder. Sites almost never need to send it.";
  }
  if (reason == "disguised") return name + " is a program made to look like a document or picture.";
  if (reason == "insecure") {
    return name + " is a program sent over an unsecured connection (http): it could have been swapped on the way.";
  }
  if (reason == "data-url") return name + " is a program the page made up itself, not a file from its server.";
  if (reason == "foreign-blob") return name + " is a program made by another site than the one you are on.";
  if (reason == "no-gesture") return "This site started downloading the program " + name + " without a click from you.";
  return name + " looks risky.";
}

// Chromium's user-activation state of the page, read in an isolated world
// (out of the page's reach: it cannot fake it). Answers kYes / kNo, or
// kUnknown if the page is not a web page or does not answer.
constexpr char kActivationExpr[] =
    "[location.protocol, !!(navigator.userActivation && navigator.userActivation.hasBeenActive)]";

// DL-008: the first bytes of a finished file, for its category (file_kind.h).
// File thread. Empty when it cannot be read.
std::string ReadHead(const std::string& path) {
  std::string head;
  if (path.empty()) return head;
  std::ifstream in(ToPath(path), std::ios::binary);
  if (!in) return head;
  head.resize(downloads::kSignatureBytes);
  in.read(head.data(), static_cast<std::streamsize>(head.size()));
  head.resize(static_cast<size_t>(std::max<std::streamsize>(0, in.gcount())));
  return head;
}

// |file_kind|: the category from the file's own bytes (downloads.list only,
// DL-008); every item also carries "kind" from its name and MIME type.
CefRefPtr<CefDictionaryValue> ItemJson(const DownloadRecord& r, bool controllable,
                                       const bool* file_exists = nullptr,
                                       const std::string* file_kind = nullptr) {
  CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
  d->SetDouble("id", static_cast<double>(r.id));
  d->SetString("url", r.url);
  d->SetString("fileName", r.file_name);
  d->SetString("path", r.path);
  d->SetString("mime", r.mime);
  d->SetDouble("totalBytes", static_cast<double>(r.total_bytes));
  d->SetDouble("receivedBytes", static_cast<double>(r.received_bytes));
  d->SetDouble("speed", static_cast<double>(r.speed));
  d->SetString("state", std::string(downloads::StateName(r.state)));
  d->SetString("danger", std::string(downloads::DangerName(r.danger)));
  d->SetDouble("startTime", static_cast<double>(r.start_time));
  d->SetDouble("endTime", static_cast<double>(r.end_time));
  d->SetBool("private", r.is_private);
  d->SetBool("live", controllable);
  // DL-010: why it waits for Keep / Discard (download_risk.h RiskReasonName), "" if it does not.
  d->SetString("held", r.held);
  d->SetString("error", r.state == State::kInterrupted ? ErrorCategory(r.interrupt_reason) : "");
  if (file_exists) d->SetBool("fileExists", *file_exists);
  d->SetString("kind", std::string(downloads::KindName(downloads::DetectKind(r.file_name, r.mime))));
  if (file_kind && !file_kind->empty()) d->SetString("fileKind", *file_kind);
  return d;
}

// Bridge arguments are untrusted: each reader checks type and range and keeps
// the first problem (HTTP-like 400).
class Args {
 public:
  explicit Args(CefRefPtr<CefDictionaryValue> args) : args_(std::move(args)) {}

  bool Int(const char* key, int64_t min, int64_t max, int64_t* out,
           const int64_t* fallback = nullptr) {
    if (!args_->HasKey(key) || args_->GetType(key) == VTYPE_NULL) {
      if (fallback) {
        *out = *fallback;
        return true;
      }
      return Fail(std::string(key) + " is required");
    }
    CefRefPtr<CefValue> v = args_->GetValue(key);
    int64_t value = 0;
    if (v->GetType() == VTYPE_INT) {
      value = v->GetInt();
    } else if (v->GetType() == VTYPE_DOUBLE) {
      const double d = v->GetDouble();
      if (!std::isfinite(d) || d != std::floor(d) || std::fabs(d) > 9.0e15) {
        return Fail(std::string(key) + " must be an integer");
      }
      value = static_cast<int64_t>(d);
    } else {
      return Fail(std::string(key) + " must be an integer");
    }
    if (value < min || value > max) return Fail(std::string(key) + " is out of range");
    *out = value;
    return true;
  }

  bool Bool(const char* key, bool* out, bool fallback) {
    if (!args_->HasKey(key) || args_->GetType(key) == VTYPE_NULL) {
      *out = fallback;
      return true;
    }
    if (args_->GetType(key) != VTYPE_BOOL) return Fail(std::string(key) + " must be a boolean");
    *out = args_->GetBool(key);
    return true;
  }

  const std::string& error() const { return error_; }

 private:
  bool Fail(std::string message) {
    if (error_.empty()) error_ = std::move(message);
    return false;
  }

  CefRefPtr<CefDictionaryValue> args_;
  std::string error_;
};

}  // namespace

// UI-thread state that posted tasks may touch after the feature is gone. The
// reservation set is also used on the file thread (hence the mutex).
struct DownloadsFeature::Shared {
  FeatureHost* host = nullptr;            // Static singleton (window code).
  DownloadsFeature* feature = nullptr;    // Valid while |alive|.
  bool alive = false;
  std::mutex reserve_mutex;
  std::set<std::string> reserved;         // Folded target paths in use.
};

namespace {

// Every window's CefDownloadHandler (Feature::GetDownloadHandler). Windows
// keep it after the feature shut down, so it only forwards while alive.
class DownloadHandler : public CefDownloadHandler {
 public:
  explicit DownloadHandler(std::shared_ptr<DownloadsFeature::Shared> shared)
      : shared_(std::move(shared)) {}

  // Every download a web page starts (never Veyra's own: StartDownload).
  // Never refuses: Chromium's own limiter handles many downloads in a row
  // (its prompt is answered in OnPermissionPrompt).
  bool CanDownload(CefRefPtr<CefBrowser> browser, const CefString& url,
                   const CefString& request_method) override {
    CEF_REQUIRE_UI_THREAD();
    if (shared_->alive && shared_->feature) shared_->feature->CanDownload(browser, url.ToString());
    return true;
  }

  bool OnBeforeDownload(CefRefPtr<CefBrowser> browser, CefRefPtr<CefDownloadItem> item,
                        const CefString& suggested_name,
                        CefRefPtr<CefBeforeDownloadCallback> callback) override {
    CEF_REQUIRE_UI_THREAD();
    if (!shared_->alive || !shared_->feature) return false;
    return shared_->feature->BeforeDownload(browser, item, suggested_name.ToString(), callback);
  }

  void OnDownloadUpdated(CefRefPtr<CefBrowser> browser, CefRefPtr<CefDownloadItem> item,
                         CefRefPtr<CefDownloadItemCallback> callback) override {
    CEF_REQUIRE_UI_THREAD();
    // Live usage meters (MEM-008): download bytes count as Veyra's network traffic while they arrive.
    meters::NetCounters::Get().DownloadProgress(item->GetId(),
                                                static_cast<uint64_t>(std::max<int64_t>(0, item->GetReceivedBytes())));
    if (item->IsComplete() || item->IsCanceled() || item->IsInterrupted()) {
      meters::NetCounters::Get().DownloadDone(item->GetId());
    }
    if (shared_->alive && shared_->feature) shared_->feature->DownloadUpdated(browser, item, callback);
  }

 private:
  std::shared_ptr<DownloadsFeature::Shared> shared_;
  IMPLEMENT_REFCOUNTING(DownloadHandler);
};

}  // namespace

DownloadsFeature::DownloadsFeature() : shared_(std::make_shared<Shared>()) {}

DownloadsFeature::~DownloadsFeature() { Shutdown(); }

void DownloadsFeature::Start(FeatureHost& host) {
  shared_->host = &host;
  shared_->feature = this;
  shared_->alive = true;

  // DL-002. "" = the OS Downloads folder. Edited by veyra://settings/.
  prefs::Prefs& prefs = host.Prefs();
  prefs.Register(kDirectoryPref, std::string());
  prefs.Register(kAskWherePref, false);
  prefs.Register(kLastSaveDirPref, std::string());
  prefs.Register(kWarnRiskyPref, true);

  handler_ = new DownloadHandler(shared_);

  const std::string dir = host.DataDir();
  const std::string path = dir.empty() ? ":memory:" : dir + "/downloads.db";
  worker_ = std::make_unique<db::DbWorker>(path, DownloadStore::Migrations(), [](const std::string& error) {
    LOG(ERROR) << "Downloads database unavailable: " << error;
  });
  // The table is small (<= 1000 rows): load it before the first window opens
  // so the list and the id counter are complete from the start.
  auto rows = std::make_shared<std::vector<DownloadRecord>>();
  const int64_t now = NowMs();
  Post([rows, now](DownloadStore& store) { *rows = store.LoadForStartup(now); });
  worker_->Flush();
  for (DownloadRecord& r : *rows) {
    next_id_ = std::max(next_id_, r.id + 1);
    Entry e;
    e.rec = std::move(r);
    const int64_t id = e.rec.id;
    entries_.emplace(id, std::move(e));
  }
}

void DownloadsFeature::Shutdown() {
  if (!worker_) return;
  // Downloads still running become "interrupted" (retry offers them again).
  const int64_t now = NowMs();
  std::vector<int64_t> unchosen;
  for (auto& [id, e] : entries_) {
    if (e.choosing || e.pending) {
      // Quit while its save dialog was open, or while it was held (DL-010):
      // never became a download (dropping |pending| cancels it).
      if (!e.rec.is_private) unchosen.push_back(id);
      e.control = nullptr;
      const bool held = static_cast<bool>(e.pending);
      e.pending = nullptr;
      // Chromium deletes the temporary file of a cancelled download, but on
      // the Mac the process may end first: never leave a held file behind.
      if (held && !e.temp_path.empty() && downloads::BaseName(e.temp_path) != e.rec.file_name) {
        std::error_code ec;
        std::filesystem::remove(ToPath(e.temp_path), ec);  // Still open on Windows: Chromium does it there.
      }
      continue;
    }
    if (e.live && downloads::IsActive(e.rec.state)) {
      e.rec.state = State::kInterrupted;
      e.rec.end_time = now;
      e.rec.speed = 0;
      Persist(e.rec);
    }
    e.control = nullptr;
  }
  if (!unchosen.empty()) {
    Post([unchosen](DownloadStore& store) { store.Remove(unchosen); });
  }
  for (void* window : taskbar_windows_) {
    platform::SetTaskbarProgress(window, platform::TaskbarState::kNone, 0, 0);
  }
  taskbar_windows_.clear();
  platform::ShutdownTaskbar();
  if (multiple_prompt_) {
    multiple_prompt_->Continue(CEF_PERMISSION_RESULT_DISMISS);
    multiple_prompt_ = nullptr;
  }
  browsers_.clear();
  shared_->alive = false;
  shared_->feature = nullptr;
  worker_->Shutdown();  // Runs every queued write first.
  worker_.reset();
  store_.reset();
}

CefRefPtr<CefDownloadHandler> DownloadsFeature::GetDownloadHandler() { return handler_; }

void DownloadsFeature::Post(std::function<void(DownloadStore&)> task) {
  if (!worker_) return;
  worker_->Post([this, task = std::move(task)](db::Database& db) {
    // The worker is joined before |this| goes away, so |this| is valid here.
    if (!store_) store_ = std::make_unique<DownloadStore>(db);
    task(*store_);
  });
}

void DownloadsFeature::Persist(const DownloadRecord& rec) {
  if (rec.is_private) return;  // INC-006: memory only.
  Post([rec](DownloadStore& store) {
    if (!store.Put(rec)) LOG(ERROR) << "Cannot store download " << rec.id;
  });
}

// ------------------------------------------------------------ CEF handler

DownloadsFeature::Entry* DownloadsFeature::EnsureEntry(CefRefPtr<CefBrowser> browser,
                                                       CefRefPtr<CefDownloadItem> item) {
  if (!item || !item->IsValid()) return nullptr;
  const uint32_t cef_id = item->GetId();
  if (ignored_cef_.count(cef_id)) return nullptr;
  if (auto it = by_cef_.find(cef_id); it != by_cef_.end()) {
    auto entry = entries_.find(it->second);
    if (entry != entries_.end()) return &entry->second;
    by_cef_.erase(it);
  }

  Entry e;
  e.live = true;
  e.cef_id = cef_id;
  DownloadRecord& r = e.rec;
  r.id = next_id_++;
  r.url = item->GetURL().ToString();
  r.mime = item->GetMimeType().ToString();
  const std::string full = item->GetFullPath().ToString();
  r.path = full;
  r.file_name = downloads::SanitizeFileName(
      full.empty() ? item->GetSuggestedFileName().ToString() : downloads::BaseName(full));
  r.danger = downloads::ClassifyDanger(r.file_name, r.mime);
  r.start_time = NowMs();

  if (browser) {
    // Private: a tab of a private window (INC-006), or for other browsers
    // (popups) an in-memory request context.
    bool is_private = false;
    TabInfo tab;
    if (shared_->host && shared_->host->FindTabByBrowserId(browser->GetIdentifier(), &tab)) {
      is_private = tab.is_private;
      e.referrer = tab.url;
    } else if (CefRefPtr<CefRequestContext> context = browser->GetHost()->GetRequestContext()) {
      is_private = !context->IsGlobal() && context->GetCachePath().empty();
    }
    r.is_private = is_private;
    e.browser_id = browser->GetIdentifier();
    browsers_[e.browser_id] = {browser, is_private};
  }

  const int64_t id = r.id;
  by_cef_[cef_id] = id;
  Persist(r);
  Entry& stored = entries_.emplace(id, std::move(e)).first->second;
  EnforceCap();
  return &stored;
}

bool DownloadsFeature::BeforeDownload(CefRefPtr<CefBrowser> browser, CefRefPtr<CefDownloadItem> item,
                                      const std::string& suggested_name,
                                      CefRefPtr<CefBeforeDownloadCallback> callback) {
  CEF_REQUIRE_UI_THREAD();
  Entry* e = EnsureEntry(browser, item);
  if (!e) return true;  // Removed from the list meanwhile: not executing cancels it.
  const std::string name =
      downloads::SanitizeFileName(suggested_name.empty() ? e->rec.file_name : suggested_name);
  e->rec.file_name = name;
  e->rec.danger = downloads::ClassifyDanger(name, e->rec.mime);

  Target t;
  t.name = name;
  if (shared_->host) {
    t.dir = shared_->host->Prefs().GetString(kDirectoryPref);
    t.ask = shared_->host->Prefs().GetBool(kAskWherePref);
  }
#if VEYRA_TEST_HOOKS
  CefRefPtr<CefCommandLine> cl = CefCommandLine::GetGlobalCommandLine();
  if (cl->HasSwitch(kDownloadDirSwitch)) {
    t.dir = cl->GetSwitchValue(kDownloadDirSwitch).ToString();
    t.ask = false;
  }
#endif
  // DL-002: a download started by "Save link / image / video as" always
  // asks, like Chrome (how it is recognized: core/save_as.h); the test
  // switch above only turns downloads.askWhere off.
  const bool save_as =
      browser && item->IsValid() &&
      save_as_.Take(browser->GetIdentifier(), item->GetOriginalUrl().ToString(), item->GetURL().ToString(),
                    SteadyMs());
  if (save_as) t.ask = true;
  // Asked: the dialog proposes the folder last saved to through it, else the
  // download folder.
  if (t.ask && shared_->host) t.last_dir = shared_->host->Prefs().GetString(kLastSaveDirPref);
  e->target = t;
  e->pending = callback;
  const int64_t id = e->rec.id;

  // DL-010: a few risky downloads wait for Keep / Discard (core/download_risk.h).
  // "Save ... as" is the user's own choice of file: never held.
  if (save_as || !WarnRisky()) {
    ChooseTarget(id);
    return true;
  }
  downloads::RiskInput in;
  in.file_name = name;
  in.raw_name = suggested_name;
  in.url = item->GetURL().ToString();
  in.original_url = item->GetOriginalUrl().ToString();
  in.page_url = e->referrer;
  in.platform = downloads::CurrentRiskPlatform();
  if (!downloads::NeedsGesture(in)) {
    Decide(id, in);
    return true;
  }
  // A program with nothing else against it: held only if no user action is
  // behind it (download_gesture.h).
  const int browser_id = browser ? browser->GetIdentifier() : 0;
  if (gesture_.Lookup(browser_id, in.original_url, in.url, SteadyMs()) == downloads::GestureTracker::Answer::kUser) {
    in.gesture = downloads::Gesture::kYes;
    Decide(id, in);
    return true;
  }
  if (!browser || !IsWebUrl(in.page_url)) {
    // No web page of its own (a new tab, a pop-up, an internal page): nothing
    // to ask; never a false alarm.
    Decide(id, in);
    return true;
  }
  e->assessing = true;  // Not listed until decided (a moment).
  std::shared_ptr<Shared> shared = shared_;
  AskUserActivation(browser, [shared, id, in](downloads::Gesture gesture) mutable {
    if (!shared->alive || !shared->feature) return;
    in.gesture = gesture;
    shared->feature->Decide(id, in);
  });
  return true;
}

void DownloadsFeature::ChooseTarget(int64_t id) {
  auto it = entries_.find(id);
  if (it == entries_.end() || !it->second.pending) return;
  Entry& e = it->second;
  CefRefPtr<CefBeforeDownloadCallback> callback = e.pending;
  e.pending = nullptr;
  const Target t = e.target;
  const bool ask = t.ask && !e.orphan;  // No window left to show the dialog in: the download folder.
  // Until the user picks a file the download is not listed (Chrome shows it
  // only afterwards); a cancelled dialog leaves nothing behind
  // (DownloadUpdated).
  e.choosing = ask;

  std::shared_ptr<Shared> shared = shared_;
  PostToFileThread([shared, id, t, ask, callback] {
    // The folder last saved to (asked downloads, if it still exists), the
    // configured folder if usable, else the OS Downloads folder.
    std::string target_dir;
    std::error_code ec;
    if (!t.last_dir.empty() && ToPath(t.last_dir).is_absolute() &&
        std::filesystem::is_directory(ToPath(t.last_dir), ec)) {
      target_dir = t.last_dir;
    }
    for (const std::string& candidate : {t.dir, std::string()}) {
      if (!target_dir.empty()) break;
      const std::string d = candidate.empty() ? platform::DefaultDownloadsDir() : candidate;
      if (d.empty() || !ToPath(d).is_absolute()) continue;  // Relative: no defined base.
      std::filesystem::create_directories(ToPath(d), ec);
      if (std::filesystem::is_directory(ToPath(d), ec)) {
        target_dir = d;
        break;
      }
      // REL-007: no path (it names the Windows user).
      LOG(WARNING) << "Download folder not usable (" << (candidate.empty() ? "default" : "chosen") << ")";
    }
    std::string path;
    if (!target_dir.empty()) {
      std::lock_guard<std::mutex> lock(shared->reserve_mutex);
      path = downloads::UniquePath(target_dir, t.name, [&](const std::string& p) {
        return shared->reserved.count(Fold(p)) > 0 || Exists(p);
      });
#if defined(_WIN32)
      std::replace(path.begin(), path.end(), '/', '\\');
#endif
      shared->reserved.insert(Fold(path));
    }
    PostToUi([shared, id, path, ask, callback] {
      if (shared->alive && shared->feature) {
        shared->feature->OnTargetChosen(id, path, ask);
      } else if (!path.empty()) {
        std::lock_guard<std::mutex> lock(shared->reserve_mutex);
        shared->reserved.erase(Fold(path));
      }
      // Empty path: CEF uses the temp folder. |ask| shows the save dialog
      // with |path| proposed (DL-002); cancelling it cancels the download
      // (CEF continues with an empty target).
      callback->Continue(path, ask);
    });
  });
}

// ------------------------------------------------------------ PG-007 generated files

void DownloadsFeature::SaveGeneratedFile(const std::string& name, const std::string& mime,
                                         std::vector<uint8_t> bytes, bool is_private,
                                         std::function<void(const std::string& path)> done) {
  std::string dir = shared_->host ? shared_->host->Prefs().GetString(kDirectoryPref) : std::string();
#if VEYRA_TEST_HOOKS
  CefRefPtr<CefCommandLine> cl = CefCommandLine::GetGlobalCommandLine();
  if (cl->HasSwitch(kDownloadDirSwitch)) dir = cl->GetSwitchValue(kDownloadDirSwitch).ToString();
#endif
  const std::string clean = downloads::SanitizeFileName(name);
  std::shared_ptr<Shared> shared = shared_;
  auto data = std::make_shared<std::vector<uint8_t>>(std::move(bytes));
  PostToFileThread([shared, dir, clean, mime, data, is_private, done] {
    std::string path;
    std::error_code ec;
    for (const std::string& candidate : {dir, std::string()}) {
      const std::string d = candidate.empty() ? platform::DefaultDownloadsDir() : candidate;
      if (d.empty() || !ToPath(d).is_absolute()) continue;
      std::filesystem::create_directories(ToPath(d), ec);
      if (!std::filesystem::is_directory(ToPath(d), ec)) continue;
      std::lock_guard<std::mutex> lock(shared->reserve_mutex);
      path = downloads::UniquePath(d, clean, [&](const std::string& p) {
        return shared->reserved.count(Fold(p)) > 0 || Exists(p);
      });
#if defined(_WIN32)
      std::replace(path.begin(), path.end(), '/', '\\');
#endif
      break;
    }
    bool ok = false;
    if (!path.empty()) {
      std::ofstream out(ToPath(path), std::ios::binary | std::ios::trunc);
      ok = out && out.write(reinterpret_cast<const char*>(data->data()), static_cast<std::streamsize>(data->size())) &&
           (out.close(), !out.fail());
      if (!ok) std::filesystem::remove(ToPath(path), ec);
    }
    const int64_t size = static_cast<int64_t>(data->size());
    PostToUi([shared, path = ok ? path : std::string(), mime, size, is_private, done] {
      if (!path.empty() && shared->alive && shared->feature) {
        DownloadsFeature& self = *shared->feature;
        Entry e;
        e.rec.id = self.next_id_++;
        e.rec.path = path;
        e.rec.file_name = downloads::BaseName(path);
        e.rec.mime = mime;
        e.rec.total_bytes = size;
        e.rec.received_bytes = size;
        e.rec.state = State::kComplete;
        e.rec.start_time = e.rec.end_time = NowMs();
        e.rec.is_private = is_private;
        const int64_t id = e.rec.id;
        self.Persist(e.rec);
        self.entries_.emplace(id, std::move(e));
        self.BroadcastItems({id});
        self.EnforceCap();
      }
      if (done) done(path);
    });
  });
}

// ------------------------------------------------------------ DL-010 risk

bool DownloadsFeature::WarnRisky() const {
  return !shared_->host || shared_->host->Prefs().GetBool(kWarnRiskyPref);
}

bool DownloadsFeature::CanDownload(CefRefPtr<CefBrowser> browser, const std::string& url) {
#if VEYRA_TEST_HOOKS
  // Tests: Chromium's own download folder is the test folder too: a download
  // waiting for its target (held, DL-010) is written to a temporary file
  // there, never in the user's Downloads folder.
  CefRefPtr<CefCommandLine> cl = CefCommandLine::GetGlobalCommandLine();
  if (browser && cl->HasSwitch(kDownloadDirSwitch)) {
    CefRefPtr<CefRequestContext> context = browser->GetHost()->GetRequestContext();
    const char kChromiumDirPref[] = "download.default_directory";
    if (context && context->CanSetPreference(kChromiumDirPref)) {
      CefRefPtr<CefValue> value = CefValue::Create();
      value->SetString(cl->GetSwitchValue(kDownloadDirSwitch));
      CefString error;
      if (!context->SetPreference(kChromiumDirPref, value, error)) {
        LOG(WARNING) << "Cannot set the test download folder: " << error.ToString();
      }
    }
  }
#endif
  gesture_.NoteWebDownload(url, SteadyMs());
  return true;
}

bool DownloadsFeature::OnNavigationStarting(int browser_id, bool main_frame, const std::string& url,
                                            bool user_gesture, uint32_t transition, bool is_redirect) {
  const bool user = user_gesture || downloads::IsBrowserInitiatedTransition(transition);
  VLOG(1) << "Navigation " << browser_id << (main_frame ? " main" : " sub") << " gesture=" << user_gesture
          << " transition=0x" << std::hex << transition << std::dec << (is_redirect ? " redirect" : "");
  gesture_.NoteNavigation(browser_id, main_frame, url, user, is_redirect, SteadyMs());
  return false;
}

void DownloadsFeature::AskUserActivation(CefRefPtr<CefBrowser> browser,
                                         std::function<void(downloads::Gesture)> done) {
  using downloads::Gesture;
  auto fired = std::make_shared<bool>(false);
  auto finish = [fired, done](Gesture g) {
    if (*fired) return;
    *fired = true;
    done(g);
  };
  PostDelayedToUi([finish] { finish(Gesture::kUnknown); }, kActivationTimeoutMs);
  devtools::Call(browser, "Page.getFrameTree", CefDictionaryValue::Create(), [browser, finish](
                                                                                 CefRefPtr<CefDictionaryValue> tree) {
    std::string frame_id;
    if (tree && tree->GetType("frameTree") == VTYPE_DICTIONARY) {
      CefRefPtr<CefDictionaryValue> ft = tree->GetDictionary("frameTree");
      if (ft->GetType("frame") == VTYPE_DICTIONARY) frame_id = ft->GetDictionary("frame")->GetString("id");
    }
    if (frame_id.empty()) return finish(Gesture::kUnknown);
    CefRefPtr<CefDictionaryValue> p = CefDictionaryValue::Create();
    p->SetString("frameId", frame_id);
    p->SetString("worldName", "veyra-downloads");
    p->SetBool("grantUniveralAccess", false);  // (sic: the protocol's spelling)
    devtools::Call(browser, "Page.createIsolatedWorld", p, [browser, finish](CefRefPtr<CefDictionaryValue> r) {
      const int context_id =
          r && r->GetType("executionContextId") == VTYPE_INT ? r->GetInt("executionContextId") : 0;
      if (!context_id) return finish(Gesture::kUnknown);
      CefRefPtr<CefDictionaryValue> e = CefDictionaryValue::Create();
      e->SetString("expression", kActivationExpr);
      e->SetInt("contextId", context_id);
      e->SetBool("returnByValue", true);
      devtools::Call(browser, "Runtime.evaluate", e, [finish](CefRefPtr<CefDictionaryValue> v) {
        if (!v || v->GetType("result") != VTYPE_DICTIONARY) return finish(Gesture::kUnknown);
        CefRefPtr<CefDictionaryValue> res = v->GetDictionary("result");
        if (res->GetType("value") != VTYPE_LIST) return finish(Gesture::kUnknown);
        CefRefPtr<CefListValue> list = res->GetList("value");
        if (list->GetSize() != 2 || list->GetType(0) != VTYPE_STRING || list->GetType(1) != VTYPE_BOOL) {
          return finish(Gesture::kUnknown);
        }
        const std::string protocol = list->GetString(0);
        if (protocol != "https:" && protocol != "http:") return finish(Gesture::kUnknown);
        finish(list->GetBool(1) ? Gesture::kYes : Gesture::kNo);
      });
    });
  });
}

void DownloadsFeature::Decide(int64_t id, const downloads::RiskInput& input) {
  auto it = entries_.find(id);
  if (it == entries_.end()) return;
  Entry& e = it->second;
  const bool was_assessing = e.assessing;
  e.assessing = false;
  if (!e.pending) {
    if (was_assessing) Emit(id, true);
    return;
  }
  const downloads::RiskReason reason = downloads::AssessDownload(input);
  if (reason != downloads::RiskReason::kNone) {
    Hold(id, reason);
    return;
  }
  if (was_assessing) Emit(id, true);
  ChooseTarget(id);
}

void DownloadsFeature::Hold(int64_t id, downloads::RiskReason reason) {
  auto it = entries_.find(id);
  if (it == entries_.end()) return;
  Entry& e = it->second;
  e.rec.held = std::string(downloads::RiskReasonName(reason));
  // REL-007: no URL or file name in the log.
  LOG(INFO) << "Download " << id << " held before saving: " << e.rec.held;
  Emit(id, true);
  ShowHeldNotice();
}

void DownloadsFeature::ShowHeldNotice() {
  if (!shared_->host) return;
  // The newest held download of a normal window (private ones only show in
  // their own list: the notice goes to a normal window).
  const Entry* newest = nullptr;
  for (const auto& [id, e] : entries_) {
    if (!e.rec.held.empty() && e.pending && !e.rec.is_private) newest = &e;
  }
  if (!newest) {
    shared_->host->HideNotice(kHeldNoticeId);
    return;
  }
  const int64_t id = newest->rec.id;
  std::shared_ptr<Shared> shared = shared_;
  Notice notice;
  notice.id = kHeldNoticeId;
  notice.text = "Veyra stopped a download. " + HeldText(newest->rec.held, newest->rec.file_name);
  notice.actions.push_back({"Discard", [shared, id] {
                              if (shared->alive && shared->feature) shared->feature->Discard(id);
                            }});
  notice.actions.push_back({"Keep", [shared, id] {
                              if (shared->alive && shared->feature) shared->feature->Keep(id);
                            }});
  shared_->host->ShowNotice(notice);
}

void DownloadsFeature::Keep(int64_t id) {
  auto it = entries_.find(id);
  if (it == entries_.end() || it->second.rec.held.empty()) return;
  Entry& e = it->second;
  LOG(INFO) << "Download " << id << " kept (" << e.rec.held << ")";
  e.rec.held.clear();
  Emit(id, true);
  ChooseTarget(id);
  ShowHeldNotice();  // The next held one, or none.
}

void DownloadsFeature::Discard(int64_t id) {
  auto it = entries_.find(id);
  if (it == entries_.end()) return;
  Entry& e = it->second;
  LOG(INFO) << "Download " << id << " discarded";
  // Dropping the target callback cancels the download: Chromium deletes the
  // temporary file it wrote meanwhile.
  e.pending = nullptr;
  if (e.live && e.control && downloads::IsActive(e.rec.state)) e.control->Cancel();
  RemoveEntries({id});
  ShowHeldNotice();
}

// ----------------------------------------------- DL-010 multiple downloads

// Chromium remembers an answer to "download multiple files" for good (a site
// setting, Settings > Privacy); Veyra only for the session: the setting goes
// back to "ask" once Chromium wrote it.
static void ForgetMultipleSetting(std::shared_ptr<DownloadsFeature::Shared> shared, const std::string& site,
                                  int tab_id) {
  PostDelayedToUi(
      [shared, site, tab_id] {
        if (!shared->alive || !shared->host) return;
        CefRefPtr<CefBrowser> browser = shared->host->TabBrowser(tab_id);
        CefRefPtr<CefRequestContext> context =
            browser ? browser->GetHost()->GetRequestContext() : shared->host->RequestContext();
        if (context) {
          context->SetContentSetting(site + "/", CefString(), CEF_CONTENT_SETTING_TYPE_AUTOMATIC_DOWNLOADS,
                                     CEF_CONTENT_SETTING_VALUE_DEFAULT);
        }
      },
      500);
}

bool DownloadsFeature::OnPermissionPrompt(const TabInfo& tab, const std::string& requesting_origin,
                                          uint32_t permissions, CefRefPtr<CefPermissionPromptCallback> callback) {
  CEF_REQUIRE_UI_THREAD();
  // Only the "download multiple files" prompt alone, of normal windows
  // (private windows: the notice would show in a normal window).
  if (permissions != CEF_PERMISSION_TYPE_MULTIPLE_DOWNLOADS || tab.is_private || !shared_->host) return false;
  const std::string site = downloads::WebOrigin(requesting_origin);
  if (site.empty()) return false;
  std::shared_ptr<Shared> shared = shared_;
  if (auto it = multiple_decisions_.find(site); it != multiple_decisions_.end()) {
    callback->Continue(it->second ? CEF_PERMISSION_RESULT_ACCEPT : CEF_PERMISSION_RESULT_DENY);
    ForgetMultipleSetting(shared_, site, tab.tab_id);
    return true;
  }
  if (multiple_prompt_) multiple_prompt_->Continue(CEF_PERMISSION_RESULT_DISMISS);
  multiple_prompt_ = callback;
  multiple_origin_ = site;
  multiple_tab_ = tab.tab_id;
  LOG(INFO) << "A site asks to download multiple files";
  std::string host = site.substr(site.find("://") + 3);
  Notice notice;
  notice.id = kMultipleNoticeId;
  notice.text = host + " wants to download several files.";
  notice.actions.push_back({"Block", [shared] {
                              if (shared->alive && shared->feature) shared->feature->AnswerMultiple(false);
                            }});
  notice.actions.push_back({"Allow", [shared] {
                              if (shared->alive && shared->feature) shared->feature->AnswerMultiple(true);
                            }});
  shared_->host->ShowNotice(notice);
  // Not answered (the notice was closed): the waiting download is dropped, the
  // site may ask again.
  CefRefPtr<CefPermissionPromptCallback> asked = callback;
  PostDelayedToUi(
      [shared, asked] {
        if (!shared->alive || !shared->feature || shared->feature->multiple_prompt_ != asked) return;
        shared->feature->multiple_prompt_ = nullptr;
        asked->Continue(CEF_PERMISSION_RESULT_DISMISS);
        if (shared->host) shared->host->HideNotice(kMultipleNoticeId);
      },
      kMultiplePromptMs);
  return true;
}

void DownloadsFeature::AnswerMultiple(bool allow) {
  if (!multiple_prompt_) return;
  CefRefPtr<CefPermissionPromptCallback> callback = multiple_prompt_;
  multiple_prompt_ = nullptr;
  const std::string site = multiple_origin_;
  multiple_decisions_[site] = allow;
  LOG(INFO) << "Multiple downloads " << (allow ? "allowed" : "blocked") << " for a site (this session)";
  callback->Continue(allow ? CEF_PERMISSION_RESULT_ACCEPT : CEF_PERMISSION_RESULT_DENY);
  if (shared_->host) shared_->host->HideNotice(kMultipleNoticeId);
  ForgetMultipleSetting(shared_, site, multiple_tab_);
}

void DownloadsFeature::OnTabClosed(const TabInfo& info, bool window_closing) {
  gesture_.Forget(info.browser_id);
  // Its downloads go on without reports from CEF: follow their files.
  ScheduleOrphanCheck(1500);
}

// ------------------------------------------------ downloads of closed tabs

void DownloadsFeature::ScheduleOrphanCheck(int64_t delay_ms) {
  if (orphan_check_scheduled_) return;
  orphan_check_scheduled_ = true;
  std::shared_ptr<Shared> shared = shared_;
  PostDelayedToUi(
      [shared] {
        if (shared->alive && shared->feature) shared->feature->CheckOrphans();
      },
      delay_ms);
}

void DownloadsFeature::CheckOrphans() {
  orphan_check_scheduled_ = false;
  auto probes = std::make_shared<std::vector<std::pair<int64_t, std::string>>>();
  for (auto& [id, e] : entries_) {
    if (!e.live || e.pending || e.choosing || !downloads::IsActive(e.rec.state) || e.rec.path.empty()) continue;
    if (!e.orphan) {
      auto b = browsers_.find(e.browser_id);
      const bool gone = b == browsers_.end() || !b->second.browser || !b->second.browser->IsValid();
      if (!gone) continue;
      // CEF stops reporting a download once its browser is gone (it goes on
      // silently): Chromium writes straight to the final name, so its file
      // tells how far it is; the Mark-of-the-Web / quarantine that Chromium
      // adds at the end says it is complete.
      e.orphan = true;
      e.orphan_change_ms = SteadyMs();
      LOG(INFO) << "Download " << id << ": its tab closed, following its file";
    }
    probes->emplace_back(id, e.rec.path);
  }
  if (probes->empty()) return;
  std::shared_ptr<Shared> shared = shared_;
  PostToFileThread([shared, probes] {
    auto seen = std::make_shared<std::vector<OrphanSeen>>();
    for (const auto& [id, path] : *probes) {
      OrphanSeen s;
      s.id = id;
      std::error_code ec;
      const auto size = std::filesystem::file_size(ToPath(path), ec);
      s.size = ec ? -1 : static_cast<int64_t>(size);
      s.marked = !ec && platform::HasSourceMark(path);
      seen->push_back(s);
    }
    PostToUi([shared, seen] {
      if (shared->alive && shared->feature) shared->feature->OnOrphansSeen(*seen);
    });
  });
}

void DownloadsFeature::OnOrphansSeen(const std::vector<OrphanSeen>& seen) {
  bool again = false;
  const int64_t now = SteadyMs();
  for (const OrphanSeen& s : seen) {
    auto it = entries_.find(s.id);
    if (it == entries_.end()) continue;
    Entry& e = it->second;
    DownloadRecord& r = e.rec;
    if (!e.orphan || !downloads::IsActive(r.state)) continue;
    State state = r.state;
    if (s.size < 0) {
      state = State::kInterrupted;  // Removed (by the antivirus, or by hand).
      r.interrupt_reason = r.total_bytes > 0 && r.received_bytes >= r.total_bytes ? kRemovedAfterDownload
                                                                                   : 1;  // FILE_FAILED
    } else if (s.marked && (r.total_bytes <= 0 || s.size >= r.total_bytes)) {
      state = State::kComplete;
      r.received_bytes = s.size;
      r.total_bytes = s.size;
    } else {
      if (s.size != r.received_bytes) {
        r.received_bytes = s.size;
        e.orphan_change_ms = now;
        Emit(r.id, false);
      }
      if (r.state == State::kInProgress && now - e.orphan_change_ms > kOrphanStallMs) {
        state = State::kInterrupted;
        r.interrupt_reason = 0;
      }
    }
    if (state == r.state) {
      again = true;
      continue;
    }
    r.state = state;
    r.speed = 0;
    r.end_time = NowMs();
    e.control = nullptr;
    ReleaseReservation(e);
    if (state == State::kComplete) {
      RepairMotw(e);
      if (shared_->host) shared_->host->Cue("download", r.is_private);
    }
    Persist(r);
    Emit(r.id, true);
  }
  if (again) ScheduleOrphanCheck(1000);
}

void DownloadsFeature::RepairMotw(const Entry& e) {
  // DL-003: Chromium writes Mark-of-the-Web itself (verified on CEF 158:
  // ZoneId=3 + HostUrl). Repair it if missing; strip URLs for private
  // downloads.
  const DownloadRecord& r = e.rec;
  if (r.path.empty()) return;
  const std::string path = r.path;
  const std::string contents = downloads::BuildZoneIdentifier(r.url, e.referrer, r.is_private);
  const bool strip = r.is_private;
  PostToFileThread([path, contents, strip] {
    switch (platform::EnsureZoneIdentifier(path, contents, strip)) {
      case platform::ZoneResult::kAlreadyPresent:
        VLOG(1) << "Mark-of-the-Web present";
        break;
      case platform::ZoneResult::kWritten:
        LOG(INFO) << "Mark-of-the-Web written by Veyra";
        break;
      case platform::ZoneResult::kFailed:
        LOG(WARNING) << "Cannot write Mark-of-the-Web for a download";
        break;
      case platform::ZoneResult::kUnsupported:
        break;
    }
  });
}

void DownloadsFeature::OnSaveAsCommand(int browser_id, const std::string& url) {
  CEF_REQUIRE_UI_THREAD();
  save_as_.Note(browser_id, url, SteadyMs());
}

void DownloadsFeature::OnTargetChosen(int64_t id, const std::string& path, bool ask) {
  auto it = entries_.find(id);
  if (it == entries_.end()) {
    std::lock_guard<std::mutex> lock(shared_->reserve_mutex);
    shared_->reserved.erase(Fold(path));
    return;
  }
  if (path.empty()) return;
  Entry& e = it->second;
  e.reserved = Fold(path);
  if (!downloads::IsActive(e.rec.state)) {
    ReleaseReservation(e);  // Finished before the folder was even chosen.
    return;
  }
  // Asked: |path| is only the dialog's proposal (kept reserved meanwhile);
  // Chromium reports the file the user picked.
  if (!ask && e.rec.path.empty()) {
    e.rec.path = path;
    e.rec.file_name = downloads::BaseName(path);
    e.rec.danger = downloads::ClassifyDanger(e.rec.file_name, e.rec.mime);
    Persist(e.rec);
    Emit(id, true);
  }
  // Its tab already closed (a link tab that showed no page, or the user closed
  // it while the download was held): CEF reports nothing (CheckOrphans).
  auto b = browsers_.find(e.browser_id);
  if (b == browsers_.end() || !b->second.browser || !b->second.browser->IsValid()) ScheduleOrphanCheck(1000);
}

void DownloadsFeature::ReleaseReservation(Entry& e) {
  if (e.reserved.empty()) return;
  std::lock_guard<std::mutex> lock(shared_->reserve_mutex);
  shared_->reserved.erase(e.reserved);
  e.reserved.clear();
}

void DownloadsFeature::DownloadUpdated(CefRefPtr<CefBrowser> browser, CefRefPtr<CefDownloadItem> item,
                                       CefRefPtr<CefDownloadItemCallback> callback) {
  CEF_REQUIRE_UI_THREAD();
  const bool known = item && item->IsValid() && by_cef_.count(item->GetId());
  Entry* e = EnsureEntry(browser, item);
  if (!e) return;
  DownloadRecord& r = e->rec;
  const DownloadRecord before = r;

  const std::string full = item->GetFullPath().ToString();
  e->orphan = false;  // CEF reports it (again).
  // DL-010: while its target is not chosen (held, or being assessed) Chromium
  // writes to a temporary file: that is not the download's path.
  bool held_ended = false;
  if (e->pending) {
    if (!full.empty()) e->temp_path = full;
    if (!item->IsInProgress()) {  // Cancelled or failed while it waited.
      e->pending = nullptr;
      e->assessing = false;
      held_ended = !r.held.empty();
      r.held.clear();
    }
  }
  const bool has_path = !full.empty() && full != e->temp_path;
  if (e->choosing) {
    if (item->IsCanceled()) {
      // DL-002: the save dialog was cancelled (CEF then cancels the
      // download): no entry, nothing stored, like Chrome.
      RemoveEntries({r.id});
      return;
    }
    if (has_path) {
      // The user picked a file: listed from now on. Its folder is proposed
      // next time (not for private windows: INC-006).
      e->choosing = false;
      if (shared_->host && !r.is_private) {
        const std::string folder = ParentDir(full);
        if (!folder.empty()) shared_->host->Prefs().Set(kLastSaveDirPref, folder);
      }
    } else if (!item->IsInProgress()) {
      e->choosing = false;  // Failed before a file was picked: show why.
    }
  }
  if (has_path && full != r.path) {
    r.path = full;
    r.file_name = downloads::BaseName(full);
  }
  const std::string url = item->GetURL().ToString();
  if (!url.empty()) r.url = url;
  const std::string mime = item->GetMimeType().ToString();
  if (!mime.empty()) r.mime = mime;
  r.danger = downloads::ClassifyDanger(r.file_name, r.mime);
  r.received_bytes = item->GetReceivedBytes();
  const int64_t total = item->GetTotalBytes();
  r.total_bytes = total > 0 ? total : -1;
  r.speed = std::max<int64_t>(0, item->GetCurrentSpeed());

  const State state = StateOf(item);
  const bool state_changed = state != r.state;
  r.state = state;
  if (downloads::IsActive(state)) {
    e->control = callback;
    r.end_time = 0;
  } else {
    r.speed = 0;
    if (state_changed || r.end_time == 0) r.end_time = NowMs();
  }
  r.interrupt_reason = state == State::kInterrupted ? item->GetInterruptReason() : 0;
  if (state == State::kInterrupted) e->control = callback;  // Resume may still work.
  // FILE_FAILED / ACCESS_DENIED / SECURITY_CHECK_FAILED after the last byte: removed by the antivirus.
  if (state_changed && state == State::kInterrupted &&
      (r.interrupt_reason == 1 || r.interrupt_reason == 2 || r.interrupt_reason == 12) && before.total_bytes > 0 &&
      before.received_bytes >= before.total_bytes) {
    LOG(INFO) << "Download " << r.id << " removed right after it arrived (reason " << r.interrupt_reason
              << "): most likely the antivirus";
    r.interrupt_reason = kRemovedAfterDownload;
  }

  if (state_changed) {
    if (state == State::kComplete) {
      if (r.received_bytes > 0) r.total_bytes = r.received_bytes;
      RepairMotw(*e);  // DL-003
    }
    if (!downloads::IsActive(state)) {
      ReleaseReservation(*e);
      if (state != State::kInterrupted) e->control = nullptr;
    }
    // SFX-001: a sound for a finished or failed download (not for a cancel,
    // a quit or a crash).
    if (shared_->host && state == State::kComplete) shared_->host->Cue("download", r.is_private);
    if (shared_->host && state == State::kInterrupted && *ErrorCategory(r.interrupt_reason) != '\0' &&
        (r.interrupt_reason < 40 || r.interrupt_reason == kRemovedAfterDownload)) {
      shared_->host->Cue("error", r.is_private);
    }
  }

  const bool path_changed = r.path != before.path;
  if (state_changed || path_changed || !known) Persist(r);
  const bool progress_changed = r.received_bytes != before.received_bytes ||
                                r.total_bytes != before.total_bytes || r.speed != before.speed;
  if (state_changed || path_changed || !known) {
    Emit(r.id, true);
  } else if (progress_changed) {
    Emit(r.id, false);
  }
  if (held_ended) {
    Emit(r.id, true);
    ShowHeldNotice();
  }
}

// ---------------------------------------------------------------- events

void DownloadsFeature::Emit(int64_t id, bool force) {
  const int64_t now = NowMs();
  if (throttle_.ShouldEmit(id, now, force)) {
    BroadcastItems({id});
    UpdateTaskbar();
    return;
  }
  // Throttled: make sure the latest progress still goes out (trailing edge).
  if (!trailing_.insert(id).second) return;
  std::shared_ptr<Shared> shared = shared_;
  PostDelayedToUi(
      [shared, id] {
        if (!shared->alive || !shared->feature) return;
        shared->feature->trailing_.erase(id);
        if (shared->feature->entries_.count(id)) shared->feature->Emit(id, false);
      },
      std::max<int64_t>(1, throttle_.NextAllowed(id) - now));
}

void DownloadsFeature::BroadcastItems(const std::vector<int64_t>& ids) {
  if (!shared_->host) return;
  CefRefPtr<CefListValue> items = CefListValue::Create();
  bool private_changed = false;
  for (int64_t id : ids) {
    auto it = entries_.find(id);
    // Save dialog open, or being assessed (DL-010): not listed yet.
    if (it == entries_.end() || it->second.choosing || it->second.assessing) continue;
    // Private downloads are never sent to every window: private windows ask
    // again with downloads.list (which shows them only to private windows).
    if (it->second.rec.is_private) {
      private_changed = true;
      continue;
    }
    items->SetDictionary(items->GetSize(),
                         ItemJson(it->second.rec, it->second.live && it->second.control));
  }
  if (items->GetSize() == 0 && !private_changed) return;
  CefRefPtr<CefDictionaryValue> data = CefDictionaryValue::Create();
  data->SetList("items", items);
  if (private_changed) data->SetBool("privateChanged", true);
  shared_->host->Broadcast(kChangedEvent, data);
}

void DownloadsFeature::RemoveEntries(const std::vector<int64_t>& ids) {
  std::vector<int64_t> stored;
  CefRefPtr<CefListValue> removed = CefListValue::Create();
  for (int64_t id : ids) {
    auto it = entries_.find(id);
    if (it == entries_.end()) continue;
    Entry& e = it->second;
    if (e.live) {
      ignored_cef_.insert(e.cef_id);
      by_cef_.erase(e.cef_id);
    }
    ReleaseReservation(e);
    throttle_.Forget(id);
    if (!e.rec.is_private) stored.push_back(id);
    removed->SetDouble(removed->GetSize(), static_cast<double>(id));
    entries_.erase(it);
  }
  if (removed->GetSize() == 0) return;
  if (!stored.empty()) {
    Post([stored](DownloadStore& store) {
      if (!store.Remove(stored)) LOG(ERROR) << "Cannot remove downloads from the list";
    });
  }
  if (shared_->host) {
    CefRefPtr<CefDictionaryValue> data = CefDictionaryValue::Create();
    data->SetList("items", CefListValue::Create());
    data->SetList("removed", removed);
    shared_->host->Broadcast(kChangedEvent, data);
  }
  UpdateTaskbar();
}

void DownloadsFeature::EnforceCap() {
  if (entries_.size() <= downloads::kMaxStoredDownloads) return;
  size_t excess = entries_.size() - downloads::kMaxStoredDownloads;
  std::vector<int64_t> oldest;
  for (const auto& [id, e] : entries_) {  // Oldest first.
    if (excess == 0) break;
    if (downloads::IsActive(e.rec.state)) continue;
    oldest.push_back(id);
    --excess;
  }
  RemoveEntries(oldest);
}

// DL-006: one progress bar per top-level window that has active downloads.
void DownloadsFeature::UpdateTaskbar() {
  struct Progress {
    int64_t done = 0;
    int64_t total = 0;
    bool unknown = false;
    bool all_paused = true;
  };
  std::map<void*, Progress> windows;
  for (const auto& [id, e] : entries_) {
    if (!e.live || e.choosing || e.pending || !downloads::IsActive(e.rec.state)) continue;
    auto b = browsers_.find(e.browser_id);
    if (b == browsers_.end() || !b->second.browser || !b->second.browser->IsValid()) continue;
    void* root = platform::RootWindowOf(
        reinterpret_cast<void*>(b->second.browser->GetHost()->GetWindowHandle()));
    if (!root) continue;
    Progress& p = windows[root];
    if (e.rec.total_bytes > 0) {
      p.done += e.rec.received_bytes;
      p.total += e.rec.total_bytes;
    } else {
      p.unknown = true;
    }
    if (e.rec.state != State::kPaused) p.all_paused = false;
  }
  for (void* window : taskbar_windows_) {
    if (!windows.count(window)) platform::SetTaskbarProgress(window, platform::TaskbarState::kNone, 0, 0);
  }
  taskbar_windows_.clear();
  for (const auto& [window, p] : windows) {
    platform::TaskbarState state = platform::TaskbarState::kNormal;
    if (p.all_paused) {
      state = platform::TaskbarState::kPaused;
    } else if (p.unknown || p.total <= 0) {
      state = platform::TaskbarState::kIndeterminate;
    }
    platform::SetTaskbarProgress(window, state, p.done, p.total);
    taskbar_windows_.insert(window);
  }
}

// ------------------------------------------------------------ window events

bool DownloadsFeature::WindowIsPrivate(int window_id) const {
  if (!shared_->host) return false;
  for (const TabInfo& tab : shared_->host->AllTabs()) {
    if (tab.window_id == window_id && tab.is_private) return true;
  }
  return false;
}

// INC-006: when the last private window closes, its downloads leave the list
// (the files stay on disk; running ones end with the private session).
void DownloadsFeature::OnWindowClosed(int window_id, bool last_window) {
  if (!shared_->host) return;
  for (const TabInfo& tab : shared_->host->AllTabs()) {
    if (tab.is_private && tab.window_id != window_id) return;  // Session goes on.
  }
  std::vector<int64_t> ids;
  for (auto& [id, e] : entries_) {
    if (!e.rec.is_private) continue;
    if (e.live && e.control && e.rec.state != State::kComplete) e.control->Cancel();
    ids.push_back(id);
  }
  RemoveEntries(ids);
  for (auto it = browsers_.begin(); it != browsers_.end();) {
    it = it->second.is_private ? browsers_.erase(it) : std::next(it);
  }
}

// Downloads page in a new foreground tab: Ctrl+J; on macOS Cmd+Shift+J
// (KEY-001 table) and Cmd+Option+L (Chrome's).
std::vector<commands::CommandSpec> DownloadsFeature::Commands() const {
  return {{.id = "downloads.open",
           .title = "Downloads",
           .category = "Pages",
           .keywords = "files saved",
           .win_keys = {"Ctrl+J"},
           .mac_keys = {"Cmd+Shift+J", "Cmd+Alt+L"}}};
}

bool DownloadsFeature::RunCommand(std::string_view id, const TabInfo& active) {
  if (id != "downloads.open") return false;
  if (shared_->host) {
    shared_->host->OpenUrl(kPageUrl, OpenDisposition::kForegroundTab, active.tab_id);
  }
  return true;
}

// ----------------------------------------------------------------- bridge

bool DownloadsFeature::AllowCommandFromPage(std::string_view page_host, std::string_view cmd) const {
  if (page_host == "downloads") return cmd.rfind("downloads.", 0) == 0;
  if (page_host == "settings") {
    return cmd == "downloads.list" || cmd == "downloads.clearFinished" || cmd == "downloads.clearRange";
  }
  return false;
}

CefRefPtr<CefBrowser> DownloadsFeature::BrowserForRetry(const Entry& e) {
  for (auto it = browsers_.begin(); it != browsers_.end();) {
    if (!it->second.browser || !it->second.browser->IsValid()) {
      it = browsers_.erase(it);
    } else {
      ++it;
    }
  }
  if (auto it = browsers_.find(e.browser_id); it != browsers_.end()) return it->second.browser;
  for (const auto& [id, ref] : browsers_) {
    if (ref.is_private == e.rec.is_private) return ref.browser;
  }
  return nullptr;
}

void DownloadsFeature::HandleCommand(const BridgeRequest& request, BridgeCallback callback) {
  CEF_REQUIRE_UI_THREAD();
  const std::string& cmd = request.cmd;
  Args args(request.args);
  auto bad_args = [&] { ReplyError(callback, 400, args.error()); };
  const bool caller_private = WindowIsPrivate(request.window_id);

  // The download named by args.id, if the caller may see it.
  auto target = [&]() -> Entry* {
    int64_t id = 0;
    if (!args.Int("id", 1, kMaxTimeMs, &id)) {
      bad_args();
      return nullptr;
    }
    auto it = entries_.find(id);
    if (it == entries_.end() || !Visible(it->second, caller_private)) {
      ReplyError(callback, 404, "unknown download");
      return nullptr;
    }
    return &it->second;
  };

  if (cmd == "downloads.list") {
    int64_t limit = 0;
    const int64_t default_limit = kMaxListItems;
    if (!args.Int("limit", 1, kMaxListItems, &limit, &default_limit)) return bad_args();
    struct Row {
      DownloadRecord rec;
      bool live;
    };
    auto rows = std::make_shared<std::vector<Row>>();
    for (auto it = entries_.rbegin(); it != entries_.rend() && static_cast<int64_t>(rows->size()) < limit;
         ++it) {
      if (Visible(it->second, caller_private)) {
        rows->push_back({it->second.rec, it->second.live && it->second.control});
      }
    }
    // Finished files may have been moved or deleted since: check on disk.
    // DL-008: and their category from their first bytes (cached per id and
    // path on the file thread: each file is read once).
    PostToFileThread([rows, callback, cache = kind_cache_] {
      auto exists = std::make_shared<std::vector<bool>>();
      auto kinds = std::make_shared<std::vector<std::string>>();
      for (const Row& row : *rows) {
        const bool here = row.rec.state == State::kComplete && Exists(row.rec.path);
        exists->push_back(here);
        std::string kind;
        if (here) {
          const std::string key = std::to_string(row.rec.id) + "\n" + row.rec.path;
          auto it = cache->find(key);
          if (it == cache->end()) {
            const std::string head = ReadHead(row.rec.path);
            kind = head.empty() ? std::string()
                                : std::string(downloads::KindName(
                                      downloads::DetectKind(row.rec.file_name, row.rec.mime, head)));
            if (cache->size() > 4 * downloads::kMaxStoredDownloads) cache->clear();
            (*cache)[key] = kind;
          } else {
            kind = it->second;
          }
        }
        kinds->push_back(std::move(kind));
      }
      PostToUi([rows, exists, kinds, callback] {
        CefRefPtr<CefListValue> items = CefListValue::Create();
        for (size_t i = 0; i < rows->size(); ++i) {
          const bool file_exists = (*exists)[i];
          const bool complete = (*rows)[i].rec.state == State::kComplete;
          items->SetDictionary(i, ItemJson((*rows)[i].rec, (*rows)[i].live, complete ? &file_exists : nullptr,
                                           &(*kinds)[i]));
        }
        CefRefPtr<CefDictionaryValue> out = CefDictionaryValue::Create();
        out->SetList("items", items);
        ReplyDictionary(callback, out);
      });
    });
    return;
  }

  // DL-010: a held download is saved (through the normal save, the save
  // dialog included when downloads.askWhere is on) or thrown away.
  if (cmd == "downloads.keep" || cmd == "downloads.discard") {
    Entry* e = target();
    if (!e) return;
    if (e->rec.held.empty() || !e->pending) {
      ReplyError(callback, 409, "download is not held");
      return;
    }
    cmd == "downloads.keep" ? Keep(e->rec.id) : Discard(e->rec.id);
    ReplyOk(callback);
    return;
  }

  if (cmd == "downloads.pause" || cmd == "downloads.resume" || cmd == "downloads.cancel") {
    Entry* e = target();
    if (!e) return;
    if (e->pending && cmd == "downloads.cancel") {  // Held (DL-010).
      Discard(e->rec.id);
      ReplyOk(callback);
      return;
    }
    if (!e->live || !e->control) {
      ReplyError(callback, 409, "download is not running in this session");
      return;
    }
    const State s = e->rec.state;
    if (cmd == "downloads.pause" && s == State::kInProgress) {
      e->control->Pause();
    } else if (cmd == "downloads.resume" && (s == State::kPaused || s == State::kInterrupted)) {
      e->control->Resume();
    } else if (cmd == "downloads.cancel" && (downloads::IsActive(s) || s == State::kInterrupted)) {
      e->control->Cancel();
    } else {
      ReplyError(callback, 409, "not possible in state " + std::string(downloads::StateName(s)));
      return;
    }
    if (e->orphan) {
      // Its tab is gone, so CEF will not report the change: show it now.
      e->rec.state = cmd == "downloads.pause"    ? State::kPaused
                     : cmd == "downloads.resume" ? State::kInProgress
                                                 : State::kCancelled;
      if (e->rec.state == State::kCancelled) {
        e->rec.end_time = NowMs();
        e->control = nullptr;
        ReleaseReservation(*e);
      }
      e->orphan_change_ms = SteadyMs();
      Persist(e->rec);
      Emit(e->rec.id, true);
      if (downloads::IsActive(e->rec.state)) ScheduleOrphanCheck(1000);
    }
    ReplyOk(callback);
    return;
  }

  if (cmd == "downloads.retry") {
    Entry* e = target();
    if (!e) return;
    if (downloads::IsActive(e->rec.state)) {
      ReplyError(callback, 409, "download is still running");
      return;
    }
    const std::string url = e->rec.url;
    const int64_t id = e->rec.id;
    if (CefRefPtr<CefBrowser> browser = BrowserForRetry(*e)) {
      browser->GetHost()->StartDownload(url);
    } else if (!e->rec.is_private && IsWebUrl(url) && shared_->host) {
      // No browser seen yet this session: load the URL in a background tab,
      // which starts the download again.
      shared_->host->OpenUrl(url, OpenDisposition::kBackgroundTab);
    } else {
      ReplyError(callback, 409, "cannot download this again: its window is closed");
      return;
    }
    RemoveEntries({id});  // The new download gets its own entry.
    ReplyOk(callback);
    return;
  }

  if (cmd == "downloads.open") {
    bool confirmed = false;
    if (!args.Bool("confirmDangerous", &confirmed, false)) return bad_args();
    Entry* e = target();
    if (!e) return;
    if (e->rec.state != State::kComplete) {
      ReplyError(callback, 409, "download is not complete");
      return;
    }
    // DL-004: the UI must have asked the user first.
    if (e->rec.danger != Danger::kSafe && !confirmed) {
      ReplyError(callback, 428, "confirmation required");
      return;
    }
    const std::string path = e->rec.path;
    PostToFileThread([path, callback] {
      if (!Exists(path)) {
        PostToUi([callback] { ReplyError(callback, 410, "file is missing"); });
        return;
      }
      const bool ok = platform::OpenFile(path);
      PostToUi([callback, ok] { ok ? ReplyOk(callback) : ReplyError(callback, 500, "cannot open file"); });
    });
    return;
  }

  if (cmd == "downloads.showInFolder") {
    Entry* e = target();
    if (!e) return;
    const std::string path = e->rec.path;
    PostToFileThread([path, callback] {
      std::string show = path;
      if (!Exists(show)) {
        // Gone (or not written yet): open the folder it was saved to.
        const std::string parent = ParentDir(path);
        show = Exists(parent) ? parent : std::string();
      }
      if (show.empty()) {
        PostToUi([callback] { ReplyError(callback, 410, "file is missing"); });
        return;
      }
      const bool ok = platform::ShowInFolder(show);
      PostToUi([callback, ok] { ok ? ReplyOk(callback) : ReplyError(callback, 500, "cannot show folder"); });
    });
    return;
  }

  if (cmd == "downloads.remove") {
    Entry* e = target();
    if (!e) return;
    if (e->pending) {  // Held (DL-010).
      Discard(e->rec.id);
      ReplyOk(callback);
      return;
    }
    if (e->live && e->control && downloads::IsActive(e->rec.state)) e->control->Cancel();
    RemoveEntries({e->rec.id});
    ReplyOk(callback);
    return;
  }

  if (cmd == "downloads.clearFinished" || cmd == "downloads.clearRange") {
    int64_t from = 0, to = kMaxTimeMs;
    if (cmd == "downloads.clearRange") {
      if (!args.Int("from", 0, kMaxTimeMs, &from) || !args.Int("to", 0, kMaxTimeMs, &to)) return bad_args();
      if (from > to) {
        ReplyError(callback, 400, "from must not be after to");
        return;
      }
    }
    std::vector<int64_t> ids;
    for (const auto& [id, e] : entries_) {
      if (Visible(e, caller_private) && !downloads::IsActive(e.rec.state) && e.rec.start_time >= from &&
          e.rec.start_time <= to) {
        ids.push_back(id);
      }
    }
    RemoveEntries(ids);
    ReplyOk(callback);
    return;
  }

  ReplyError(callback, 404, "unknown command");
}

VEYRA_REGISTER_FEATURE(DownloadsFeature);

}  // namespace veyra
