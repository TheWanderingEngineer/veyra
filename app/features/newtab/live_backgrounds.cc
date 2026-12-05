#include "app/features/newtab/live_backgrounds.h"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <functional>
#include <system_error>
#include <utility>

#include "app/core/settings.h"
#include "app/features/feature.h"
#include "app/features/update/update_client.h"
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

}  // namespace

// One HTTP GET of a catalog file (optionally resuming at an offset).
class LiveBackgrounds::Fetch : public CefURLRequestClient {
 public:
  explicit Fetch(int generation) : generation_(generation) {}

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
    if (generation_ == self.generation_) self.OnFetchDone(status, error, network);
  }
  void OnUploadProgress(CefRefPtr<CefURLRequest>, int64_t, int64_t) override {}
  void OnDownloadProgress(CefRefPtr<CefURLRequest>, int64_t, int64_t) override {}
  void OnDownloadData(CefRefPtr<CefURLRequest> request, const void* data, size_t size) override {
    if (cancelled_) return;
    CefRefPtr<CefResponse> response = request->GetResponse();
    LiveBackgrounds& self = LiveBackgrounds::Get();
    if (generation_ == self.generation_) self.OnData(data, size, response ? response->GetStatus() : 0);
  }
  bool GetAuthCredentials(bool, const CefString&, int, const CefString&, const CefString&,
                          CefRefPtr<CefAuthCallback>) override {
    return false;
  }

 private:
  const int generation_;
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
  // Every profile shut down (quit): stop the transfer; its .part stays for the next run to resume.
  ++generation_;
  if (fetch_) fetch_->Cancel();
  fetch_ = nullptr;
  if (out_) std::fclose(out_);
  out_ = nullptr;
  active_.clear();
  // Nothing is left waiting: the next page that needs a file asks again (and resumes its .part).
  queue_.clear();
  for (auto& [name, f] : files_) {
    if (f.state == State::kQueued || f.state == State::kDownloading) f.state = State::kNone;
  }
}

void LiveBackgrounds::Init() {
  initialized_ = true;
  catalog_ = newtab::BuiltInLiveCatalog();
#if VEYRA_TEST_HOOKS
  CefRefPtr<CefCommandLine> cl = CefCommandLine::GetGlobalCommandLine();
  // Test builds: a catalog file (the end-to-end test's own clips and hashes) and a loopback base URL.
  if (cl && cl->HasSwitch("veyra-livebg-catalog-test")) {
    std::string text, error;
    if (update::ReadSmallFile(cl->GetSwitchValue("veyra-livebg-catalog-test").ToString(), &text, 256 * 1024)) {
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
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
      std::error_code e2;
      if (!it->is_regular_file(e2)) continue;
      found.push_back({update::Utf8Path(it->path().filename()), static_cast<uint64_t>(it->file_size(e2))});
    }
    std::set<std::string> stale;
    for (const std::string& name : newtab::StaleLiveFiles(catalog, found)) {
      std::error_code e3;
      fs::remove(dir / PathFromUtf8(name), e3);
      stale.insert(name);
      LOG(WARNING) << "livebg: removed " << name << " from the cache";
    }
    std::set<std::string> ready;
    std::map<std::string, uint64_t> parts;
    for (const newtab::CacheFile& f : found) {
      if (stale.count(f.name)) continue;
      if (f.name.size() > 5 && f.name.compare(f.name.size() - 5, 5, ".part") == 0) {
        parts[f.name.substr(0, f.name.size() - 5)] = f.size;
      } else {
        ready.insert(f.name);
      }
    }
    PostToUi([ready = std::move(ready), parts = std::move(parts)]() mutable {
      LiveBackgrounds::Get().OnScanned(std::move(ready), std::move(parts));
    });
  });
}

void LiveBackgrounds::OnScanned(std::set<std::string> ready, std::map<std::string, uint64_t> parts) {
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
  for (const newtab::LiveBackground& e : catalog_) Notify(e.file, false);
  Pump();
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

CefRefPtr<CefDictionaryValue> LiveBackgrounds::ItemOf(const newtab::LiveBackground& e) const {
  CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
  d->SetString("id", e.id);
  d->SetString("name", e.name);
  d->SetString("category", e.category);
  d->SetInt("bytes", static_cast<int>(e.bytes));
  d->SetInt("width", e.width);
  d->SetInt("height", e.height);
  d->SetString("tone", e.tone);
  const FileState* poster = StateOf(e.poster);
  const FileState* video = StateOf(e.file);
  const bool poster_ready = poster && poster->state == State::kReady;
  const bool video_ready = video && video->state == State::kReady;
  if (poster_ready) {
    d->SetString("poster", std::string(kOrigin) + e.poster);
  } else {
    d->SetNull("poster");
  }
  d->SetString("posterState", StateName(static_cast<int>(poster ? poster->state : State::kNone)));
  if (video_ready) {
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
  CefRefPtr<CefListValue> items = CefListValue::Create();
  for (size_t i = 0; i < catalog_.size(); ++i) items->SetDictionary(i, ItemOf(catalog_[i]));
  CefRefPtr<CefDictionaryValue> out = CefDictionaryValue::Create();
  out->SetBool("available", available);
  out->SetList("items", items);
  return out;
}

CefRefPtr<CefDictionaryValue> LiveBackgrounds::Item(const std::string& id) {
  const newtab::LiveBackground* e = newtab::FindLive(catalog_, id);
  return e ? ItemOf(*e) : nullptr;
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
  Enqueue(e->poster);
  Enqueue(e->file);
  Pump();
  return true;
}

bool LiveBackgrounds::Enqueue(const std::string& file) {
  auto it = files_.find(file);
  if (it == files_.end()) return false;
  FileState& f = it->second;
  if (f.state != State::kNone && f.state != State::kFailed) return false;
  f.state = State::kQueued;
  f.error.clear();
  f.retries = 0;
  // Posters first: they are small and the page shows them while the video loads.
  const bool poster = newtab::FindLiveFile(catalog_, file)->poster;
  if (poster) {
    queue_.push_front(file);
  } else {
    queue_.push_back(file);
  }
  Notify(file, false);
  return true;
}

void LiveBackgrounds::Pump() {
  if (!scanned_ || fetch_ || base_.empty()) return;
  while (!queue_.empty()) {
    const std::string file = queue_.front();
    queue_.pop_front();
    auto it = files_.find(file);
    if (it == files_.end() || it->second.state != State::kQueued) continue;
    StartFetch(file);
    return;
  }
}

void LiveBackgrounds::StartFetch(const std::string& file) {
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
  out_ = update::OpenFileUtf8(part, have > 0 ? "ab" : "wb");
  if (!out_) {
    f.state = State::kFailed;
    f.error = "cannot write the cache folder";
    Notify(file, false);
    return;
  }
  active_ = file;
  resume_from_ = have;
  out_checked_ = false;
  f.state = State::kDownloading;
  f.received = have;
  LOG(WARNING) << "livebg: downloading " << file << (have ? " from byte " + std::to_string(have) : std::string());
  fetch_ = new Fetch(generation_);
  fetch_->Start(url, have);
  Notify(file, false);
}

void LiveBackgrounds::OnData(const void* data, size_t size, int status) {
  if (active_.empty() || !out_) return;
  FileState& f = files_[active_];
  const uint64_t expected = newtab::FindLiveFile(catalog_, active_)->bytes();
  if (status != 200 && status != 206) return;  // the error is reported when the request completes
  if (!out_checked_) {
    out_checked_ = true;
    if (status == 200 && resume_from_ > 0) {
      // The server sent the whole file instead of the rest: start over.
      std::fclose(out_);
      out_ = update::OpenFileUtf8(PathOf(active_) + ".part", "wb");
      resume_from_ = 0;
      f.received = 0;
      if (!out_) return;
    }
  }
  if (f.received + size > expected) {
    // Larger than the catalog says: not this file. Stop and throw it away.
    const std::string file = active_;
    fetch_->Cancel();  // OnRequestComplete then does nothing
    fetch_ = nullptr;
    std::fclose(out_);
    out_ = nullptr;
    active_.clear();
    std::error_code ec;
    fs::remove(PathFromUtf8(PathOf(file) + ".part"), ec);
    f.received = 0;
    Fail(file, "the file is larger than expected", false);
    return;
  }
  if (std::fwrite(data, 1, size, out_) != size) {
    std::fclose(out_);
    out_ = nullptr;  // reported when the request completes
    return;
  }
  f.received += size;
  Notify(active_, true);
}

void LiveBackgrounds::OnFetchDone(int status, const std::string& error, bool network) {
  fetch_ = nullptr;
  const std::string file = active_;
  active_.clear();
  const bool written = out_ != nullptr && std::fclose(out_) == 0;
  out_ = nullptr;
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
    LOG(WARNING) << "livebg: " << file << " verified";
    Notify(file, false);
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
    PostToUiDelayed([file, generation] {
      LiveBackgrounds& self = LiveBackgrounds::Get();
      if (generation != self.generation_) return;
      self.queue_.push_back(file);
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

bool LiveBackgrounds::Remove(const std::string& id, std::string* why) {
  CEF_REQUIRE_UI_THREAD();
  if (!initialized_) Init();
  const newtab::LiveBackground* e = newtab::FindLive(catalog_, id);
  if (!e) {
    *why = "unknown live background";
    return false;
  }
  const std::string file = e->file;
  if (active_ == file) {
    if (fetch_) fetch_->Cancel();
    fetch_ = nullptr;
    if (out_) std::fclose(out_);
    out_ = nullptr;
    active_.clear();
  }
  FileState& f = files_[file];
  f = FileState{};
  {
    std::lock_guard<std::mutex> hold(ready_lock_);
    ready_paths_.erase(file);
  }
  const std::string path = PathOf(file);
  if (!folder_.empty()) {
    PostToFile([path] {
      std::error_code ec;
      fs::remove(PathFromUtf8(path), ec);
      fs::remove(PathFromUtf8(path + ".part"), ec);
    });
  }
  Notify(file, false);
  Pump();
  return true;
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
