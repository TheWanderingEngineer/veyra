#include "app/features/newtab/live_backgrounds.h"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <functional>
#include <memory>
#include <system_error>
#include <utility>

#include "app/core/profile_hub.h"
#include "app/core/settings.h"
#include "app/features/feature.h"
#include "app/features/newtab/core/newtab_store.h"
#include "app/features/update/update_client.h"
#include "app/services/db/database.h"
#include "app/services/update/crypto.h"
#include "app/services/update/manifest.h"
#include "app/services/update/package.h"
#include "app/services/update/sha256.h"
#include "app/services/util/utf8_path.h"
#include "include/base/cef_callback.h"
#include "include/base/cef_logging.h"
#include "include/cef_command_line.h"
#include "include/cef_task.h"
#include "include/cef_urlrequest.h"
#include "include/wrapper/cef_closure_task.h"
#include "include/wrapper/cef_helpers.h"
#include "veyra_build_config.h"  // VEYRA_TEST_HOOKS

namespace veyra {
namespace {

namespace fs = std::filesystem;

constexpr int64_t kProgressIntervalMs = 250;
constexpr int kMaxRetries = 2;
constexpr int64_t kRetryDelayMs[kMaxRetries] = {2000, 8000};
// The cleanup waits a little after a clip is applied (the page lets go of the old video) and after the start.
constexpr int64_t kCleanupDelayMs = 3000;
constexpr int64_t kStartupCleanupDelayMs = 20000;
// A video verified this recently is kept by any cleanup: the page chooses a picked clip right after it is ready.
constexpr int64_t kFreshMs = 10000;
constexpr int kVideoLane = 0;
constexpr int kSmallLane = 1;
constexpr char kOrigin[] = "veyra://livebg/";

int64_t NowMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(
             std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

void PostToFile(std::function<void()> task) {
  CefPostTask(TID_FILE_USER_VISIBLE, base::BindOnce([](std::function<void()> t) { t(); }, std::move(task)));
}

void PostToUiDelayed(std::function<void()> task, int64_t delay_ms) {
  CefPostDelayedTask(TID_UI, base::BindOnce([](std::function<void()> t) { t(); }, std::move(task)), delay_ms);
}

const char* StateName(int state) {
  static const char* const kNames[] = {"none", "queued", "downloading", "verifying", "ready", "failed"};
  return state >= 0 && state < 6 ? kNames[state] : "none";
}

bool IsPart(const std::string& name) { return name.size() > 5 && name.compare(name.size() - 5, 5, ".part") == 0; }

}  // namespace

// One HTTP GET of a catalog file (optionally resuming at an offset).
class LiveBackgrounds::Fetch : public CefURLRequestClient {
 public:
  Fetch(int generation, int lane) : generation_(generation), lane_(lane) {}

  void Start(const std::string& url, uint64_t from) {
    CefRefPtr<CefRequest> request = CefRequest::Create();
    request->SetURL(url);
    request->SetMethod("GET");
    if (from > 0) request->SetHeaderByName("Range", "bytes=" + std::to_string(from) + "-", true);
    // As the update client: no cookies or stored credentials, no HTTP cache, no redirects.
    request->SetFlags(UR_FLAG_DISABLE_CACHE | UR_FLAG_NO_RETRY_ON_5XX | UR_FLAG_STOP_ON_REDIRECT);
    request_ = CefURLRequest::Create(request, this, nullptr);
  }
  void Cancel() {
    cancelled_ = true;
    if (request_) request_->Cancel();
  }

  void OnRequestComplete(CefRefPtr<CefURLRequest> request) override {
    request_ = nullptr;
    if (cancelled_) return;
    CefRefPtr<CefResponse> response = request->GetResponse();
    const int status = response ? response->GetStatus() : 0;
    std::string error;
    const bool network = request->GetRequestStatus() != UR_SUCCESS;
    if (network) {
      error = "network error " + std::to_string(static_cast<int>(request->GetRequestError()));
    } else if (status != 200 && status != 206) {
      error = "server answered HTTP " + std::to_string(status);
    }
    LiveBackgrounds& self = LiveBackgrounds::Get();
    if (generation_ == self.generation_) self.OnFetchDone(lane_, status, error, network);
  }
  void OnUploadProgress(CefRefPtr<CefURLRequest>, int64_t, int64_t) override {}
  void OnDownloadProgress(CefRefPtr<CefURLRequest>, int64_t, int64_t) override {}
  void OnDownloadData(CefRefPtr<CefURLRequest> request, const void* data, size_t size) override {
    if (cancelled_) return;
    CefRefPtr<CefResponse> response = request->GetResponse();
    LiveBackgrounds& self = LiveBackgrounds::Get();
    if (generation_ == self.generation_) self.OnData(lane_, data, size, response ? response->GetStatus() : 0);
  }
  bool GetAuthCredentials(bool, const CefString&, int, const CefString&, const CefString&,
                          CefRefPtr<CefAuthCallback>) override {
    return false;
  }

 private:
  const int generation_;
  const int lane_;
  CefRefPtr<CefURLRequest> request_;
  bool cancelled_ = false;
  IMPLEMENT_REFCOUNTING(Fetch);
};

// static
LiveBackgrounds& LiveBackgrounds::Get() {
  static LiveBackgrounds* instance = new LiveBackgrounds();  // Never destroyed.
  return *instance;
}

void LiveBackgrounds::AddListener(Listener* listener) {
  CEF_REQUIRE_UI_THREAD();
  if (!initialized_) Init();
  listeners_.insert(listener);
}

void LiveBackgrounds::RemoveListener(Listener* listener) {
  CEF_REQUIRE_UI_THREAD();
  listeners_.erase(listener);
  if (!listeners_.empty()) return;
  // Every profile shut down (quit): stop the transfers; their .part files stay for the next run to resume.
  ++generation_;
  for (int lane = 0; lane < 2; ++lane) {
    CancelLane(lane);
    // Nothing is left waiting: the next page that needs a file asks again (and resumes its .part).
    lanes_[lane].queue.clear();
  }
  for (auto& [name, f] : files_) {
    if (f.state == State::kQueued || f.state == State::kDownloading) f.state = State::kNone;
  }
}

void LiveBackgrounds::CancelLane(int lane) {
  Lane& l = lanes_[lane];
  if (l.fetch) l.fetch->Cancel();  // OnRequestComplete then does nothing
  l.fetch = nullptr;
  if (l.out) std::fclose(l.out);
  l.out = nullptr;
  l.active.clear();
}

void LiveBackgrounds::Init() {
  initialized_ = true;
  catalog_ = newtab::BuiltInLiveCatalog();
#if VEYRA_TEST_HOOKS
  CefRefPtr<CefCommandLine> cl = CefCommandLine::GetGlobalCommandLine();
  // Test builds: a catalog file (the end-to-end test's own clips and hashes) and a loopback base URL.
  if (cl && cl->HasSwitch("veyra-livebg-catalog-test")) {
    std::string text, error;
    if (update::ReadSmallFile(cl->GetSwitchValue("veyra-livebg-catalog-test").ToString(), &text, 1024 * 1024)) {
      if (auto parsed = newtab::ParseLiveCatalog(text, &error)) {
        catalog_ = std::move(*parsed);
      } else {
        LOG(ERROR) << "livebg: test catalog rejected: " << error;
      }
    }
  }
  if (cl && cl->HasSwitch("veyra-livebg-base-test")) {
    base_override_ = cl->GetSwitchValue("veyra-livebg-base-test").ToString();
  }
#endif
  RefreshBase();
  const std::string& root = RunUserDataRoot();
  if (!root.empty()) folder_ = update::Utf8Path(PathFromUtf8(root) / "Veyra" / "backgrounds");
  for (const newtab::LiveBackground& e : catalog_) {
    files_[e.file];
    files_[e.poster];
    if (!e.preview.empty()) files_[e.preview];
  }
  if (folder_.empty()) return;
  // Clean the folder and find what is already there (file thread).
  const std::string folder = folder_;
  const std::vector<newtab::LiveBackground> catalog = catalog_;
  PostToFile([folder, catalog] {
    std::error_code ec;
    const fs::path dir = PathFromUtf8(folder);
    fs::create_directories(dir, ec);
    std::vector<newtab::CacheFile> found;
    std::map<std::string, int64_t> times;
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
      std::error_code e2;
      if (!it->is_regular_file(e2)) continue;
      const std::string name = update::Utf8Path(it->path().filename());
      found.push_back({name, static_cast<uint64_t>(it->file_size(e2))});
      const auto known = newtab::FindLiveFile(catalog, name);
      if (known && known->kind == newtab::LiveFileKind::kPreview) {
        times[name] = static_cast<int64_t>(it->last_write_time(e2).time_since_epoch().count());
      }
    }
    std::set<std::string> stale;
    for (const std::string& name : newtab::StaleLiveFiles(catalog, found)) {
      std::error_code e3;
      fs::remove(dir / PathFromUtf8(name), e3);
      stale.insert(name);
      times.erase(name);
      LOG(WARNING) << "livebg: removed " << name << " from the cache";
    }
    std::set<std::string> ready;
    std::map<std::string, uint64_t> parts;
    for (const newtab::CacheFile& f : found) {
      if (stale.count(f.name)) continue;
      if (IsPart(f.name)) {
        parts[f.name.substr(0, f.name.size() - 5)] = f.size;
      } else {
        ready.insert(f.name);
      }
    }
    PostToUi([ready = std::move(ready), parts = std::move(parts), times = std::move(times)]() mutable {
      LiveBackgrounds::Get().OnScanned(std::move(ready), std::move(parts), std::move(times));
    });
  });
}

void LiveBackgrounds::OnScanned(std::set<std::string> ready, std::map<std::string, uint64_t> parts,
                                std::map<std::string, int64_t> preview_times) {
  scanned_ = true;
  for (const std::string& name : ready) {
    auto known = newtab::FindLiveFile(catalog_, name);
    if (!known) continue;
    FileState& f = files_[name];
    f.state = State::kReady;
    f.received = known->bytes();
    std::lock_guard<std::mutex> hold(ready_lock_);
    ready_paths_[name] = PathOf(name);
  }
  for (const auto& [name, size] : parts) {
    auto it = files_.find(name);
    if (it != files_.end() && it->second.state != State::kReady) it->second.received = size;
  }
  // Previews: their file times give the LRU order of earlier runs (oldest first).
  std::vector<std::pair<int64_t, std::string>> by_time;
  for (const auto& [name, time] : preview_times) by_time.emplace_back(time, name);
  std::sort(by_time.begin(), by_time.end());
  for (const auto& [time, name] : by_time) preview_used_[name] = ++use_tick_;
  for (const newtab::LiveBackground& e : catalog_) Notify(e.file, false);
  Pump();
  // Videos left from an earlier run that no profile uses any more (a delete that failed while a file was open).
  ScheduleCleanup("", kStartupCleanupDelayMs);
}

void LiveBackgrounds::RefreshBase() {
  // The feed may be set or changed in Settings > Updates while Veyra runs.
  base_ = base_override_.empty() ? UpdateClient::Get().FeedUrl() : base_override_;
  if (!base_.empty() && base_.back() != '/') base_ += '/';
  if (!update::IsValidFeedUrl(base_)) base_.clear();
}

std::set<std::string> LiveBackgrounds::KnownIds() {
  if (!initialized_) Init();
  std::set<std::string> ids;
  for (const newtab::LiveBackground& e : catalog_) ids.insert(e.id);
  return ids;
}

bool LiveBackgrounds::Known(const std::string& id) const { return newtab::FindLive(catalog_, id) != nullptr; }

std::string LiveBackgrounds::PathOf(const std::string& file) const {
  return update::Utf8Path(PathFromUtf8(folder_) / PathFromUtf8(file));
}

const LiveBackgrounds::FileState* LiveBackgrounds::StateOf(const std::string& file) const {
  auto it = files_.find(file);
  return it == files_.end() ? nullptr : &it->second;
}

bool LiveBackgrounds::IsReady(const std::string& file) const {
  const FileState* f = StateOf(file);
  return f && f->state == State::kReady;
}

CefRefPtr<CefDictionaryValue> LiveBackgrounds::ItemOf(const newtab::LiveBackground& e) const {
  CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
  d->SetString("id", e.id);
  d->SetString("name", e.name);
  d->SetString("collection", e.collection);
  d->SetString("tags", e.tags);
  d->SetInt("bytes", static_cast<int>(e.bytes));
  d->SetInt("posterBytes", static_cast<int>(e.poster_bytes));
  d->SetInt("previewBytes", static_cast<int>(e.preview_bytes));
  d->SetInt("width", e.width);
  d->SetInt("height", e.height);
  d->SetString("tone", e.tone);
  d->SetInt("seconds", e.seconds);
  const FileState* poster = StateOf(e.poster);
  const FileState* video = StateOf(e.file);
  const FileState* preview = e.preview.empty() ? nullptr : StateOf(e.preview);
  if (poster && poster->state == State::kReady) {
    d->SetString("poster", std::string(kOrigin) + e.poster);
  } else {
    d->SetNull("poster");
  }
  d->SetString("posterState", StateName(static_cast<int>(poster ? poster->state : State::kNone)));
  if (preview && preview->state == State::kReady) {
    d->SetString("preview", std::string(kOrigin) + e.preview);
  } else {
    d->SetNull("preview");
  }
  d->SetString("previewState", StateName(static_cast<int>(preview ? preview->state : State::kNone)));
  if (video && video->state == State::kReady) {
    d->SetString("video", std::string(kOrigin) + e.file);
  } else {
    d->SetNull("video");
  }
  d->SetString("state", StateName(static_cast<int>(video ? video->state : State::kNone)));
  d->SetInt("received", static_cast<int>(video ? std::min<uint64_t>(video->received, e.bytes) : 0));
  if (video && video->state == State::kFailed) d->SetString("error", video->error);
  return d;
}

CefRefPtr<CefDictionaryValue> LiveBackgrounds::List(bool posters) {
  CEF_REQUIRE_UI_THREAD();
  if (!initialized_) Init();
  RefreshBase();
  const bool available = !base_.empty() && !folder_.empty();
  if (posters && available) {
    bool queued = false;
    for (const newtab::LiveBackground& e : catalog_) queued = Enqueue(e.poster) || queued;
    if (queued) Pump();
  }
  CefRefPtr<CefListValue> collections = CefListValue::Create();
  for (const newtab::LiveCollection& c : newtab::LiveCollections()) {
    CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
    d->SetString("id", std::string(c.id));
    d->SetString("name", std::string(c.name));
    d->SetString("description", std::string(c.description));
    collections->SetDictionary(collections->GetSize(), d);
  }
  CefRefPtr<CefListValue> items = CefListValue::Create();
  for (size_t i = 0; i < catalog_.size(); ++i) items->SetDictionary(i, ItemOf(catalog_[i]));
  CefRefPtr<CefDictionaryValue> out = CefDictionaryValue::Create();
  out->SetBool("available", available);
  out->SetList("collections", collections);
  out->SetList("items", items);
  return out;
}

CefRefPtr<CefDictionaryValue> LiveBackgrounds::Item(const std::string& id) {
  const newtab::LiveBackground* e = newtab::FindLive(catalog_, id);
  return e ? ItemOf(*e) : nullptr;
}

int LiveBackgrounds::Posters(const std::vector<std::string>& ids) {
  CEF_REQUIRE_UI_THREAD();
  if (!initialized_) Init();
  RefreshBase();
  if (base_.empty() || folder_.empty()) return 0;
  int queued = 0;
  // The cards asked last are the ones in view now: they go first (the queue is newest first for small files).
  for (const std::string& id : ids) {
    const newtab::LiveBackground* e = newtab::FindLive(catalog_, id);
    if (e && Enqueue(e->poster)) ++queued;
  }
  if (queued) Pump();
  return queued;
}

bool LiveBackgrounds::Preview(const std::string& id, std::string* why) {
  CEF_REQUIRE_UI_THREAD();
  if (!initialized_) Init();
  RefreshBase();
  const newtab::LiveBackground* e = newtab::FindLive(catalog_, id);
  if (!e) {
    *why = "unknown live background";
    return false;
  }
  if (e->preview.empty()) {
    *why = "no preview";
    return false;
  }
  preview_used_[e->preview] = ++use_tick_;
  if (IsReady(e->preview)) {
    // Touch the file: its time keeps the LRU order for the next run.
    const std::string path = PathOf(e->preview);
    PostToFile([path] {
      std::error_code ec;
      fs::last_write_time(PathFromUtf8(path), fs::file_time_type::clock::now(), ec);
    });
    return true;
  }
  if (base_.empty() || folder_.empty()) {
    *why = "no update server is configured";
    return false;
  }
  // Already queued: move it to the front (the card the pointer is on now).
  std::deque<std::string>& q = lanes_[kSmallLane].queue;
  if (auto it = std::find(q.begin(), q.end(), e->preview); it != q.end()) {
    q.erase(it);
    q.push_front(e->preview);
  } else {
    Enqueue(e->preview, true);
  }
  Pump();
  return true;
}

bool LiveBackgrounds::Download(const std::string& id, std::string* why) {
  CEF_REQUIRE_UI_THREAD();
  if (!initialized_) Init();
  RefreshBase();
  const newtab::LiveBackground* e = newtab::FindLive(catalog_, id);
  if (!e) {
    *why = "unknown live background";
    return false;
  }
  if (base_.empty() || folder_.empty()) {
    *why = "no update server is configured";
    return false;
  }
  // Re-asking resets the retry budget of a failed file.
  Enqueue(e->poster, true);
  Enqueue(e->file);
  Pump();
  return true;
}

int LiveBackgrounds::LaneOf(const std::string& file) const {
  const std::optional<newtab::LiveFile> known = newtab::FindLiveFile(catalog_, file);
  return known && known->small() ? kSmallLane : kVideoLane;
}

bool LiveBackgrounds::Enqueue(const std::string& file, bool first) {
  auto it = files_.find(file);
  if (it == files_.end()) return false;
  FileState& f = it->second;
  if (f.state != State::kNone && f.state != State::kFailed) return false;
  f.state = State::kQueued;
  f.error.clear();
  f.retries = 0;
  // Small files: the newest request first (the cards in view, the card under the pointer); videos in order.
  const int lane = LaneOf(file);
  if (lane == kSmallLane || first) {
    lanes_[lane].queue.push_front(file);
  } else {
    lanes_[lane].queue.push_back(file);
  }
  Notify(file, false);
  return true;
}

void LiveBackgrounds::Pump() {
  if (!scanned_ || base_.empty()) return;
  for (int lane = 0; lane < 2; ++lane) {
    Lane& l = lanes_[lane];
    while (!l.fetch && !l.queue.empty()) {
      const std::string file = l.queue.front();
      l.queue.pop_front();
      auto it = files_.find(file);
      if (it == files_.end() || it->second.state != State::kQueued) continue;
      StartFetch(lane, file);
    }
  }
}

void LiveBackgrounds::StartFetch(int lane, const std::string& file) {
  const std::optional<newtab::LiveFile> known = newtab::FindLiveFile(catalog_, file);
  const std::string url = newtab::LiveFileUrl(base_, file);
  FileState& f = files_[file];
  if (!known || url.empty()) {
    f.state = State::kFailed;
    f.error = "invalid address";
    Notify(file, false);
    return;
  }
  const std::string part = PathOf(file) + ".part";
  std::error_code ec;
  uint64_t have = 0;
  const fs::path part_path = PathFromUtf8(part);
  if (fs::is_regular_file(part_path, ec)) have = static_cast<uint64_t>(fs::file_size(part_path, ec));
  if (ec || have >= known->bytes()) have = 0;
  Lane& l = lanes_[lane];
  l.out = update::OpenFileUtf8(part, have > 0 ? "ab" : "wb");
  if (!l.out) {
    f.state = State::kFailed;
    f.error = "cannot write the cache folder";
    Notify(file, false);
    return;
  }
  l.active = file;
  l.resume_from = have;
  l.out_checked = false;
  f.state = State::kDownloading;
  f.received = have;
  if (!known->small()) {
    LOG(WARNING) << "livebg: downloading " << file << (have ? " from byte " + std::to_string(have) : std::string());
  }
  l.fetch = new Fetch(generation_, lane);
  l.fetch->Start(url, have);
  Notify(file, false);
}

void LiveBackgrounds::OnData(int lane, const void* data, size_t size, int status) {
  Lane& l = lanes_[lane];
  if (l.active.empty() || !l.out) return;
  FileState& f = files_[l.active];
  const uint64_t expected = newtab::FindLiveFile(catalog_, l.active)->bytes();
  if (status != 200 && status != 206) return;  // the error is reported when the request completes
  if (!l.out_checked) {
    l.out_checked = true;
    if (status == 200 && l.resume_from > 0) {
      // The server sent the whole file instead of the rest: start over.
      std::fclose(l.out);
      l.out = update::OpenFileUtf8(PathOf(l.active) + ".part", "wb");
      l.resume_from = 0;
      f.received = 0;
      if (!l.out) return;
    }
  }
  if (f.received + size > expected) {
    // Larger than the catalog says: not this file. Stop and throw it away.
    const std::string file = l.active;
    CancelLane(lane);
    std::error_code ec;
    fs::remove(PathFromUtf8(PathOf(file) + ".part"), ec);
    f.received = 0;
    Fail(file, "the file is larger than expected", false);
    return;
  }
  if (std::fwrite(data, 1, size, l.out) != size) {
    std::fclose(l.out);
    l.out = nullptr;  // reported when the request completes
    return;
  }
  f.received += size;
  Notify(l.active, true);
}

void LiveBackgrounds::OnFetchDone(int lane, int status, const std::string& error, bool network) {
  Lane& l = lanes_[lane];
  l.fetch = nullptr;
  const std::string file = l.active;
  l.active.clear();
  const bool written = l.out != nullptr && std::fclose(l.out) == 0;
  l.out = nullptr;
  if (file.empty()) return;
  FileState& f = files_[file];
  const std::optional<newtab::LiveFile> known = newtab::FindLiveFile(catalog_, file);
  if (!error.empty()) {
    // Network errors (also a connection lost mid-file, after a 200/206) and server errors are worth another try
    // (resuming from the .part); 4xx answers are not.
    const bool retry = network || status == 0 || status >= 500;
    Fail(file, error, retry);
    return;
  }
  if (!written) {
    Fail(file, "cannot write the cache folder", false);
    return;
  }
  if (f.received != known->bytes()) {
    Fail(file, "the download stopped early", true);
    return;
  }
  // Verify off the UI thread: size and SHA-256 must match the catalog, then the .part becomes the file.
  f.state = State::kVerifying;
  Notify(file, false);
  const std::string path = PathOf(file);
  const std::string sha = known->sha256();
  const uint64_t bytes = known->bytes();
  PostToFile([file, path, sha, bytes] {
    update::Sha256Digest digest{};
    uint64_t size = 0;
    const std::string part = path + ".part";
    bool ok = update::Sha256File(part, &digest, &size) && size == bytes && update::ToHex(digest) == sha;
    std::error_code ec;
    std::string error;
    if (ok) {
      fs::remove(PathFromUtf8(path), ec);
      fs::rename(PathFromUtf8(part), PathFromUtf8(path), ec);
      if (ec) {
        ok = false;
        error = "cannot write the cache folder";
      }
    } else {
      error = "the download did not match the expected file";
    }
    if (!ok) fs::remove(PathFromUtf8(part), ec);
    PostToUi([file, ok, error] { LiveBackgrounds::Get().OnVerified(file, ok, error); });
  });
  Pump();
}

void LiveBackgrounds::OnVerified(const std::string& file, bool ok, const std::string& error) {
  FileState& f = files_[file];
  if (f.state != State::kVerifying) return;  // removed meanwhile
  if (ok) {
    f.state = State::kReady;
    f.error.clear();
    {
      std::lock_guard<std::mutex> hold(ready_lock_);
      ready_paths_[file] = PathOf(file);
    }
    const std::optional<newtab::LiveFile> known = newtab::FindLiveFile(catalog_, file);
    if (known && !known->small()) LOG(WARNING) << "livebg: " << file << " verified";
    Notify(file, false);
    if (known && known->kind == newtab::LiveFileKind::kPreview) EvictPreviews(file);
    // A video that a profile already shows (a synced choice): the clips it replaced can go.
    if (known && known->kind == newtab::LiveFileKind::kVideo) {
      fresh_[known->entry->id] = NowMs();
      ScheduleCleanup(known->entry->id, kCleanupDelayMs);
    }
  } else {
    LOG(ERROR) << "livebg: " << file << " refused: " << error;
    f.received = 0;
    Fail(file, error, false);
  }
}

void LiveBackgrounds::Fail(const std::string& file, const std::string& error, bool retry) {
  FileState& f = files_[file];
  if (retry && f.retries < kMaxRetries) {
    const int64_t delay = kRetryDelayMs[f.retries++];
    f.state = State::kQueued;
    LOG(WARNING) << "livebg: " << file << ": " << error << "; retrying in " << delay << " ms";
    const int generation = generation_;
    const int lane = LaneOf(file);
    PostToUiDelayed([file, generation, lane] {
      LiveBackgrounds& self = LiveBackgrounds::Get();
      if (generation != self.generation_) return;
      self.lanes_[lane].queue.push_back(file);
      self.Pump();
    },
                    delay);
    Notify(file, false);
    Pump();
    return;
  }
  f.state = State::kFailed;
  f.error = error;
  LOG(ERROR) << "livebg: " << file << " failed: " << error;
  Notify(file, false);
  Pump();
}

void LiveBackgrounds::Drop(const std::string& file) {
  for (int lane = 0; lane < 2; ++lane) {
    if (lanes_[lane].active == file) CancelLane(lane);
  }
  files_[file] = FileState{};
  preview_used_.erase(file);
  {
    std::lock_guard<std::mutex> hold(ready_lock_);
    ready_paths_.erase(file);
  }
  if (folder_.empty()) return;
  const std::string path = PathOf(file);
  PostToFile([path] {
    std::error_code ec;
    fs::remove(PathFromUtf8(path), ec);
    fs::remove(PathFromUtf8(path + ".part"), ec);
  });
}

bool LiveBackgrounds::Remove(const std::string& id, std::string* why) {
  CEF_REQUIRE_UI_THREAD();
  if (!initialized_) Init();
  const newtab::LiveBackground* e = newtab::FindLive(catalog_, id);
  if (!e) {
    *why = "unknown live background";
    return false;
  }
  Drop(e->file);
  Notify(e->file, false);
  Pump();
  return true;
}

void LiveBackgrounds::Applied(const std::string& id) {
  CEF_REQUIRE_UI_THREAD();
  if (!initialized_) Init();
  const newtab::LiveBackground* e = newtab::FindLive(catalog_, id);
  // Not on disk yet: the cleanup runs once it is (OnVerified).
  if (e && IsReady(e->file)) ScheduleCleanup(id, kCleanupDelayMs);
}

void LiveBackgrounds::ScheduleCleanup(const std::string& keep, int64_t delay_ms) {
  const int generation = generation_;
  PostToUiDelayed([keep, generation] {
    LiveBackgrounds& self = LiveBackgrounds::Get();
    if (generation != self.generation_) return;
    self.RunCleanup(keep);
  },
                  delay_ms);
}

void LiveBackgrounds::RunCleanup(const std::string& keep) {
  if (!scanned_ || folder_.empty()) return;
  if (cleaning_) {
    // One at a time: run again with the newest clip once this one is done.
    clean_again_ = true;
    clean_again_keep_ = keep;
    return;
  }
  // Every stored profile's newtab.db, read on a file thread (the loaded ones too: their own connection keeps
  // writing; this one only reads what is committed).
  std::vector<std::string> dbs;
  const std::string& root = ProfileHub::Get().initialized() ? ProfileHub::Get().root() : RunUserDataRoot();
  if (root.empty()) return;
  for (const profiles::Profile& p : ProfileHub::Get().store().profiles()) {
    if (p.dir.empty()) continue;
    dbs.push_back(update::Utf8Path(PathFromUtf8(root) / PathFromUtf8(p.dir) / "Veyra" / "newtab.db"));
  }
  if (dbs.empty()) return;
  cleaning_ = true;
  const int generation = generation_;
  PostToFile([dbs, keep, generation] {
    std::vector<std::string> backgrounds;
    bool ok = true;
    for (const std::string& path : dbs) {
      std::error_code ec;
      if (!fs::exists(PathFromUtf8(path), ec)) {
        if (ec) ok = false;
        continue;  // a profile that never showed a new tab page uses no clip
      }
      std::unique_ptr<db::Database> conn = db::Database::OpenReadOnly(path);
      if (!conn) {
        ok = false;  // unreadable: maybe it uses a clip; keep everything this time
        break;
      }
      const newtab::Config config = newtab::LoadConfig(*conn);
      for (const char* key : {"search.background", "minimal.background", "clock.background"}) {
        auto it = config.find(key);
        if (it != config.end()) {
          if (const std::string* s = std::get_if<std::string>(&it->second)) backgrounds.push_back(*s);
        }
      }
    }
    std::set<std::string> in_use = newtab::LiveIdsInUse(backgrounds);
    PostToUi([ok, keep, generation, in_use = std::move(in_use)] {
      LiveBackgrounds& self = LiveBackgrounds::Get();
      self.cleaning_ = false;
      if (generation == self.generation_ && ok && (keep.empty() || in_use.count(keep))) {
        std::set<std::string> downloaded, busy;
        for (const newtab::LiveBackground& e : self.catalog_) {
          const FileState* f = self.StateOf(e.file);
          if (!f) continue;
          if (f->state == State::kReady) downloaded.insert(e.id);
          if (f->state == State::kQueued || f->state == State::kDownloading || f->state == State::kVerifying) {
            busy.insert(e.id);
          }
        }
        std::set<std::string> hold = busy;
        if (!keep.empty()) hold.insert(keep);
        const int64_t now = NowMs();
        for (const auto& [id, at] : self.fresh_) {
          if (id != keep && now - at < kFreshMs) hold.insert(id);
        }
        for (const std::string& id : newtab::UnusedLiveVideos(self.catalog_, downloaded, in_use, hold)) {
          const newtab::LiveBackground* e = newtab::FindLive(self.catalog_, id);
          LOG(WARNING) << "livebg: " << e->file << " is no longer used: deleted";
          self.Drop(e->file);
          self.Notify(e->file, false);
        }
      }
      if (self.clean_again_) {
        self.clean_again_ = false;
        const std::string next = std::move(self.clean_again_keep_);
        self.RunCleanup(next);
      }
    });
  });
}

void LiveBackgrounds::EvictPreviews(const std::string& keep) {
  std::vector<newtab::PreviewUse> previews;
  for (const newtab::LiveBackground& e : catalog_) {
    if (e.preview.empty() || !IsReady(e.preview)) continue;
    auto used = preview_used_.find(e.preview);
    previews.push_back({e.preview, e.preview_bytes, used == preview_used_.end() ? 0 : used->second});
  }
  for (const std::string& name : newtab::PreviewsToEvict(std::move(previews), newtab::kLivePreviewCacheBytes, keep)) {
    Drop(name);
    Notify(name, false);
  }
}

std::string LiveBackgrounds::ServablePath(const std::string& file) {
  std::lock_guard<std::mutex> hold(ready_lock_);
  auto it = ready_paths_.find(file);
  return it == ready_paths_.end() ? std::string() : it->second;
}

void LiveBackgrounds::Notify(const std::string& file, bool progress) {
  if (progress) {
    const int64_t now = NowMs();
    int64_t& last = last_progress_[file];
    if (now - last < kProgressIntervalMs) return;
    last = now;
  }
  const std::optional<newtab::LiveFile> known = newtab::FindLiveFile(catalog_, file);
  if (!known) return;
  const std::string id = known->entry->id;
  // Copy: a listener may go away while being told.
  const std::set<Listener*> listeners = listeners_;
  for (Listener* l : listeners) {
    if (listeners_.count(l)) l->OnLiveChanged(id);
  }
}

}  // namespace veyra
