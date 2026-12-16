// "import" feature (IMP-001, IMP-002, IMP-003): bookmarks, history and the user's own search engines from Chrome,
// Edge and Brave on this computer, from Settings > Import and the welcome page. Passwords are not read from those
// browsers (see core/chromium_import.h): the pages guide the user to a CSV export and Veyra's CSV import (PWD-005).
//
// How a run goes: the source files are read on the file thread (the SQLite ones through a private copy under
// <profile>/Veyra/import-tmp/, deleted right after), then the bookmarks feature's and the history feature's own
// database threads write them (bookmarks::BookmarkSyncAccess / history::HistorySyncAccess, core/import_apply.h), then
// the search feature adds the engines. Nothing existing is changed; duplicates are skipped and counted. The bookmarks
// of a run can be undone (moved to Recently deleted) as long as Veyra runs.
//
// Bridge (docs/bridge/import.md), from veyra://settings and veyra://welcome only:
//   import.detect {}  -> {profiles: [{id, browser, browserName, name, dirName, bookmarks, history, engines}]}
//   import.run {id, bookmarks?, history?, engines?, mode?: "folder"|"merge"} -> {bookmarks, history, engines, undo}
//   import.undo {undo} -> {removed}
//
// Test builds: --veyra-import-roots-test=<folder> reads browsers from <folder> laid out like %LOCALAPPDATA% (Windows)
// or ~/Library/Application Support (macOS) instead of the real ones (tests/import writes fixture profiles there).
// Without it a test build finds no browsers at all: tests never read the browsers of the computer they run on.

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <random>

#include "app/features/bookmarks/core/bookmark_store.h"
#include "app/features/bookmarks/core/bookmark_sync_access.h"
#include "app/features/feature.h"
#include "app/features/history/core/history_sync_access.h"
#include "app/features/import/core/chromium_import.h"
#include "app/features/import/core/import_apply.h"
#include "app/features/import/feature_call.h"
#include "app/services/util/utf8_path.h"
#include "include/base/cef_callback.h"
#include "include/base/cef_logging.h"
#include "include/cef_task.h"
#include "include/wrapper/cef_closure_task.h"
#include "include/wrapper/cef_helpers.h"
#include "veyra_build_config.h"

#if VEYRA_TEST_HOOKS
#include "include/cef_command_line.h"
#endif

namespace veyra {
namespace {

namespace fs = std::filesystem;

constexpr size_t kMaxBookmarksFileBytes = 256u * 1024 * 1024;
constexpr size_t kMaxIdBytes = 128;
#if VEYRA_TEST_HOOKS
constexpr char kRootsSwitch[] = "veyra-import-roots-test";
#endif

void PostToFileThread(std::function<void()> task) {
  CefPostTask(TID_FILE_USER_VISIBLE, base::BindOnce([](std::function<void()> t) { t(); }, std::move(task)));
}

int64_t NowMs() {
  using namespace std::chrono;
  return duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
}

#if defined(__APPLE__)
constexpr bool kMac = true;
#else
constexpr bool kMac = false;
#endif

// Where the browsers keep their data on this computer: %LOCALAPPDATA% / ~/Library/Application Support.
std::string BrowsersBase() {
#if VEYRA_TEST_HOOKS
  CefRefPtr<CefCommandLine> cl = CefCommandLine::GetGlobalCommandLine();
  return cl && cl->HasSwitch(kRootsSwitch) ? cl->GetSwitchValue(kRootsSwitch).ToString() : std::string();
#else
#if defined(_WIN32)
  const wchar_t* local = _wgetenv(L"LOCALAPPDATA");
  return local && *local ? PathToUtf8(fs::path(local)) : std::string();
#else
  const char* home = std::getenv("HOME");
  return home && *home ? std::string(home) + "/Library/Application Support" : std::string();
#endif
#endif
}

std::string ProfileId(const importer::SourceProfile& p) { return p.browser + "/" + p.dir_name; }

std::string NewToken() {
  std::random_device rd;
  static const char kHex[] = "0123456789abcdef";
  std::string t;
  for (int i = 0; i < 16; ++i) t.push_back(kHex[rd() % 16]);
  return t;
}

bool ArgBool(CefRefPtr<CefDictionaryValue> args, const char* key, bool fallback) {
  return args->GetType(key) == VTYPE_BOOL ? args->GetBool(key) : fallback;
}

// What the file thread read for one run.
struct ReadResult {
  bool found = false;  // The profile exists.
  std::string browser_name;
  importer::ParsedBookmarks bookmarks;
  bool want_bookmarks = false;
  importer::ParsedHistory history;
  bool want_history = false;
  importer::ParsedEngines engines;
  bool want_engines = false;
};

class ImportFeature : public Feature {
 public:
  std::string_view name() const override { return "import"; }

  void Start(FeatureHost& host) override {
    host_ = &host;
    alive_ = std::make_shared<bool>(true);
    base_ = BrowsersBase();
  }
  void Shutdown() override {
    if (alive_) *alive_ = false;
    host_ = nullptr;
  }

  bool AllowCommandFromPage(std::string_view page_host, std::string_view cmd) const override {
    return (page_host == "settings" || page_host == "welcome") &&
           (cmd == "import.detect" || cmd == "import.run" || cmd == "import.undo");
  }

  void HandleCommand(const BridgeRequest& request, BridgeCallback callback) override {
    if (!host_) return ReplyError(callback, 503, "import is not available");
    if (request.is_private) return ReplyError(callback, 403, "not from a private window");
    // The sidebar may call any command; imports read other browsers' files: only the two pages that offer them.
    if (request.page_host != "settings" && request.page_host != "welcome") return ReplyError(callback, 403, "forbidden");
    if (request.cmd == "import.detect") return Detect(callback);
    if (request.cmd == "import.run") return Run(request, callback);
    if (request.cmd == "import.undo") return Undo(request, callback);
    ReplyError(callback, 404, "unknown command");
  }

 private:
  // Runs |task| on the UI thread if this feature still runs.
  std::function<void(std::function<void(ImportFeature&)>)> UiPoster() {
    std::weak_ptr<bool> alive = alive_;
    ImportFeature* self = this;
    return [alive, self](std::function<void(ImportFeature&)> task) {
      PostToUi([alive, self, task = std::move(task)] {
        if (auto a = alive.lock(); a && *a) task(*self);
      });
    };
  }

  void Detect(BridgeCallback callback) {
    const std::string base = base_;
    PostToFileThread([base, callback] {
      const auto profiles = importer::DetectProfiles(importer::KnownBrowsers(base, kMac));
      PostToUi([profiles, callback] {
        CefRefPtr<CefListValue> list = CefListValue::Create();
        for (const auto& p : profiles) {
          CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
          d->SetString("id", ProfileId(p));
          d->SetString("browser", p.browser);
          d->SetString("browserName", p.browser_name);
          d->SetString("name", p.name);
          d->SetString("dirName", p.dir_name);
          d->SetBool("bookmarks", p.bookmarks);
          d->SetBool("history", p.history);
          d->SetBool("engines", p.engines);
          list->SetDictionary(list->GetSize(), d);
        }
        CefRefPtr<CefDictionaryValue> out = CefDictionaryValue::Create();
        out->SetList("profiles", list);
        ReplyDictionary(callback, out);
      });
    });
  }

  void Run(const BridgeRequest& request, BridgeCallback callback) {
    if (busy_) return ReplyError(callback, 409, "an import is running");
    const CefRefPtr<CefDictionaryValue>& args = request.args;
    if (args->GetType("id") != VTYPE_STRING) return ReplyError(callback, 400, "id: expected a string");
    const std::string id = args->GetString("id").ToString();
    if (id.empty() || id.size() > kMaxIdBytes) return ReplyError(callback, 400, "id: bad value");
    std::string mode = args->GetType("mode") == VTYPE_STRING ? args->GetString("mode").ToString() : "folder";
    if (mode != "folder" && mode != "merge") return ReplyError(callback, 400, "mode: folder or merge");
    auto read = std::make_shared<ReadResult>();
    read->want_bookmarks = ArgBool(args, "bookmarks", true);
    read->want_history = ArgBool(args, "history", true);
    read->want_engines = ArgBool(args, "engines", true);
    if (!read->want_bookmarks && !read->want_history && !read->want_engines) {
      return ReplyError(callback, 400, "nothing to import");
    }
    busy_ = true;
    const std::string base = base_;
    const std::string tmp = host_->DataDir() + "/import-tmp";
    auto post = UiPoster();
    PostToFileThread([base, tmp, id, read, mode, callback, post] {
      for (const auto& p : importer::DetectProfiles(importer::KnownBrowsers(base, kMac))) {
        if (ProfileId(p) != id) continue;
        read->found = true;
        read->browser_name = p.browser_name;
        const fs::path dir = PathFromUtf8(p.dir);
        if (read->want_bookmarks) {
          std::string text;
          std::error_code ec;
          const auto size = fs::file_size(dir / "Bookmarks", ec);
          if (!p.bookmarks) {
            read->bookmarks.error = "This profile has no bookmarks.";
          } else if (ec || size > kMaxBookmarksFileBytes) {
            read->bookmarks.error = "The bookmarks file is too large.";
          } else {
            std::ifstream in(dir / "Bookmarks", std::ios::binary);
            text.resize(static_cast<size_t>(size));
            if (in && (size == 0 || in.read(text.data(), static_cast<std::streamsize>(size)))) {
              read->bookmarks = importer::ParseChromiumBookmarks(text);
            } else {
              read->bookmarks.error = "The bookmarks file could not be read.";
            }
          }
        }
        std::error_code ec;
        fs::create_directories(PathFromUtf8(tmp), ec);
        auto copy_and_read = [&](const char* file, const auto& reader, auto* out, bool exists) {
          if (!exists) {
            out->error = "This profile has none.";
            return;
          }
          const std::string copy = tmp + "/" + file;
          if (!importer::CopyDatabase(PathToUtf8(dir / file), copy)) {
            out->error = "The file could not be copied (is the disk full?).";
          } else {
            *out = reader(copy);
          }
          std::error_code rm;
          for (const char* suffix : {"", "-wal", "-shm", "-journal"}) fs::remove(PathFromUtf8(copy + suffix), rm);
        };
        if (read->want_history) {
          copy_and_read("History", [](const std::string& c) { return importer::ReadChromiumHistory(c, 0); },
                        &read->history, p.history);
        }
        if (read->want_engines) {
          copy_and_read("Web Data", [](const std::string& c) { return importer::ReadChromiumEngines(c); },
                        &read->engines, p.engines);
        }
        fs::remove(PathFromUtf8(tmp), ec);
        break;
      }
      post([read, mode, callback](ImportFeature& self) { self.Write(read, mode, callback); });
    });
  }

  // The report, filled while the three writers run one after the other.
  struct Report {
    CefRefPtr<CefDictionaryValue> bookmarks = CefDictionaryValue::Create();
    CefRefPtr<CefDictionaryValue> history = CefDictionaryValue::Create();
    CefRefPtr<CefDictionaryValue> engines = CefDictionaryValue::Create();
    std::vector<int64_t> undo_ids;
  };

  void Write(std::shared_ptr<ReadResult> read, const std::string& mode, BridgeCallback callback) {
    if (!read->found) {
      busy_ = false;
      return ReplyError(callback, 404, "that browser profile is gone");
    }
    auto report = std::make_shared<Report>();
    WriteBookmarks(read, mode, report, [this, read, report, callback] {
      WriteHistory(read, report, [this, read, report, callback] {
        WriteEngines(read, report, [this, report, callback] { Finish(report, callback); });
      });
    });
  }

  void WriteBookmarks(std::shared_ptr<ReadResult> read, const std::string& mode, std::shared_ptr<Report> report,
                      std::function<void()> next) {
    CefRefPtr<CefDictionaryValue> d = report->bookmarks;
    if (!read->want_bookmarks) return next();
    d->SetInt("found", read->bookmarks.bookmarks);
    d->SetInt("skipped", read->bookmarks.skipped);
    if (!read->bookmarks.ok) {
      d->SetString("error", read->bookmarks.error);
      return next();
    }
    bookmarks::BookmarkSyncAccess* access = bookmarks::FindBookmarkSyncAccess(host_->DataDir());
    if (!access) {
      d->SetString("error", "Bookmarks are not available.");
      return next();
    }
    const auto how = mode == "merge" ? importer::BookmarkMode::kMerge : importer::BookmarkMode::kFolder;
    const std::string folder = "Imported from " + read->browser_name;
    auto post = UiPoster();
    access->PostDb([read, how, folder, report, next, post](db::Database* db) {
      importer::BookmarkImportResult r;
      if (db) {
        bookmarks::BookmarkStore store(*db);
        r = importer::ApplyBookmarks(store, read->bookmarks, how, folder);
      }
      post([r, report, next](ImportFeature& self) {
        CefRefPtr<CefDictionaryValue> d = report->bookmarks;
        if (!r.ok) d->SetString("error", "Bookmarks are not available.");
        d->SetInt("added", r.added);
        d->SetInt("folders", r.folders);
        d->SetInt("duplicates", r.duplicates);
        d->SetInt("failed", r.failed);
        report->undo_ids = r.undo_ids;
        if (r.added || r.folders) {
          if (auto* a = bookmarks::FindBookmarkSyncAccess(self.host_->DataDir())) a->ChangedLocally();
        }
        next();
      });
    });
  }

  void WriteHistory(std::shared_ptr<ReadResult> read, std::shared_ptr<Report> report, std::function<void()> next) {
    CefRefPtr<CefDictionaryValue> d = report->history;
    if (!read->want_history) return next();
    d->SetInt("found", static_cast<int>(read->history.visits.size()));
    if (!read->history.ok) {
      d->SetString("error", read->history.error);
      return next();
    }
    history::HistorySyncAccess* access = history::FindHistorySyncAccess(host_->DataDir());
    if (!access) {
      d->SetString("error", "History is not available.");
      return next();
    }
    auto post = UiPoster();
    const int read_skipped = read->history.skipped;
    access->PostDb([read, report, next, post, read_skipped](db::Database* db) {
      importer::HistoryImportResult r;
      if (db) r = importer::ApplyHistory(*db, read->history.visits, NowMs());
      // The visits are written: free them on this thread.
      read->history.visits.clear();
      read->history.visits.shrink_to_fit();
      post([r, report, next, read_skipped](ImportFeature& self) {
        CefRefPtr<CefDictionaryValue> d = report->history;
        if (!r.ok) d->SetString("error", "History could not be saved.");
        d->SetInt("added", r.added);
        d->SetInt("pages", r.pages);
        d->SetInt("duplicates", r.duplicates);
        d->SetInt("skipped", r.skipped + read_skipped);
        if (r.added) {
          if (auto* a = history::FindHistorySyncAccess(self.host_->DataDir())) a->ChangedLocally();
        }
        next();
      });
    });
  }

  void WriteEngines(std::shared_ptr<ReadResult> read, std::shared_ptr<Report> report, std::function<void()> next) {
    CefRefPtr<CefDictionaryValue> d = report->engines;
    if (!read->want_engines) return next();
    d->SetInt("found", static_cast<int>(read->engines.engines.size()));
    d->SetInt("added", 0);
    d->SetInt("duplicates", 0);
    if (!read->engines.ok) {
      d->SetString("error", read->engines.error);
      return next();
    }
    if (read->engines.engines.empty()) return next();
    // The engines Veyra has: an engine with the same address is a duplicate.
    auto post = UiPoster();
    CallFeature(*host_, "search.getEngines", nullptr, [read, report, next, post](FeatureReply reply) {
      auto existing = std::make_shared<std::vector<std::string>>();
      if (reply.ok && reply.value && reply.value->GetType() == VTYPE_DICTIONARY) {
        CefRefPtr<CefDictionaryValue> v = reply.value->GetDictionary();
        CefRefPtr<CefListValue> engines = v->GetType("engines") == VTYPE_LIST ? v->GetList("engines") : nullptr;
        for (size_t i = 0; engines && i < engines->GetSize(); ++i) {
          if (engines->GetType(i) != VTYPE_DICTIONARY) continue;
          CefRefPtr<CefDictionaryValue> e = engines->GetDictionary(i);
          if (e->GetType("url") == VTYPE_STRING) existing->push_back(e->GetString("url").ToString());
        }
      }
      post([read, report, next, existing](ImportFeature& self) { self.AddEngine(read, report, existing, 0, next); });
    });
  }

  // Adds engine |i| and the ones after it, one at a time (the search feature validates each).
  void AddEngine(std::shared_ptr<ReadResult> read, std::shared_ptr<Report> report,
                 std::shared_ptr<std::vector<std::string>> existing, size_t i, std::function<void()> next) {
    CefRefPtr<CefDictionaryValue> d = report->engines;
    const auto& list = read->engines.engines;
    while (i < list.size() &&
           std::find(existing->begin(), existing->end(), list[i].url_template) != existing->end()) {
      d->SetInt("duplicates", d->GetInt("duplicates") + 1);
      ++i;
    }
    if (i >= list.size()) return next();
    CefRefPtr<CefDictionaryValue> args = CefDictionaryValue::Create();
    args->SetString("name", list[i].name);
    args->SetString("keyword", list[i].keyword);
    args->SetString("url", list[i].url_template);
    auto post = UiPoster();
    CallFeature(*host_, "search.addEngine", args, [read, report, existing, i, next, post](FeatureReply reply) {
      post([read, report, existing, i, next, ok = reply.ok](ImportFeature& self) {
        CefRefPtr<CefDictionaryValue> d = report->engines;
        // Refused (its keyword is taken, the list is full...): counted as a duplicate the user already has.
        d->SetInt(ok ? "added" : "duplicates", d->GetInt(ok ? "added" : "duplicates") + 1);
        self.AddEngine(read, report, existing, i + 1, next);
      });
    });
  }

  void Finish(std::shared_ptr<Report> report, BridgeCallback callback) {
    busy_ = false;
    CefRefPtr<CefDictionaryValue> out = CefDictionaryValue::Create();
    out->SetDictionary("bookmarks", report->bookmarks);
    out->SetDictionary("history", report->history);
    out->SetDictionary("engines", report->engines);
    std::string token;
    if (!report->undo_ids.empty()) {
      token = NewToken();
      undo_[token] = report->undo_ids;
    }
    out->SetString("undo", token);
    LOG(INFO) << "import: done";
    ReplyDictionary(callback, out);
  }

  void Undo(const BridgeRequest& request, BridgeCallback callback) {
    const std::string token =
        request.args->GetType("undo") == VTYPE_STRING ? request.args->GetString("undo").ToString() : "";
    auto it = undo_.find(token);
    if (token.empty() || it == undo_.end()) return ReplyError(callback, 404, "nothing to undo");
    bookmarks::BookmarkSyncAccess* access = bookmarks::FindBookmarkSyncAccess(host_->DataDir());
    if (!access) return ReplyError(callback, 503, "bookmarks are not available");
    std::vector<int64_t> ids = std::move(it->second);
    undo_.erase(it);
    auto post = UiPoster();
    access->PostDb([ids, callback, post](db::Database* db) {
      int removed = 0;
      if (db) {
        bookmarks::BookmarkStore store(*db);
        // One by one: an id the user deleted or moved meanwhile does not stop the others.
        for (int64_t id : ids) {
          if (store.Remove({id}) == bookmarks::Status::kOk) ++removed;
        }
      }
      post([removed, callback](ImportFeature& self) {
        if (removed) {
          if (auto* a = bookmarks::FindBookmarkSyncAccess(self.host_->DataDir())) a->ChangedLocally();
        }
        CefRefPtr<CefDictionaryValue> out = CefDictionaryValue::Create();
        out->SetInt("removed", removed);
        ReplyDictionary(callback, out);
      });
    });
  }

  FeatureHost* host_ = nullptr;
  std::shared_ptr<bool> alive_;
  std::string base_;
  bool busy_ = false;
  std::map<std::string, std::vector<int64_t>> undo_;
};

}  // namespace

VEYRA_REGISTER_FEATURE(ImportFeature);

}  // namespace veyra
