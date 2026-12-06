#include "app/features/translate/translation_models.h"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <functional>
#include <system_error>
#include <utility>

#include "app/core/settings.h"
#include "app/features/feature.h"
#include "app/features/translate/core/languages.h"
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

int64_t NowMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

void PostToFile(std::function<void()> task) {
  CefPostTask(TID_FILE_USER_VISIBLE, base::BindOnce([](std::function<void()> t) { t(); }, std::move(task)));
}

void PostToUiDelayed(std::function<void()> task, int64_t delay_ms) {
  CefPostDelayedTask(TID_UI, base::BindOnce([](std::function<void()> t) { t(); }, std::move(task)), delay_ms);
}

bool IsPart(const std::string& name) { return name.size() > 5 && name.compare(name.size() - 5, 5, ".part") == 0; }

std::vector<std::string> FilesOf(const translate::ModelPair& p) {
  std::vector<std::string> out;
  for (const translate::ModelFile& f : p.files) out.push_back(f.name);
  return out;
}

}  // namespace

class TranslationModels::Fetch : public CefURLRequestClient {
 public:
  explicit Fetch(int generation) : generation_(generation) {}

  void Start(const std::string& url, uint64_t from) {
    CefRefPtr<CefRequest> request = CefRequest::Create();
    request->SetURL(url);
    request->SetMethod("GET");
    if (from > 0) request->SetHeaderByName("Range", "bytes=" + std::to_string(from) + "-", true);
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
    TranslationModels& self = TranslationModels::Get();
    if (generation_ == self.generation_) self.OnFetchDone(status, error, network);
  }
  void OnUploadProgress(CefRefPtr<CefURLRequest>, int64_t, int64_t) override {}
  void OnDownloadProgress(CefRefPtr<CefURLRequest>, int64_t, int64_t) override {}
  void OnDownloadData(CefRefPtr<CefURLRequest> request, const void* data, size_t size) override {
    if (cancelled_) return;
    CefRefPtr<CefResponse> response = request->GetResponse();
    TranslationModels& self = TranslationModels::Get();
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
TranslationModels& TranslationModels::Get() {
  static TranslationModels* instance = new TranslationModels();  // Never destroyed.
  return *instance;
}

void TranslationModels::AddListener(Listener* listener) {
  CEF_REQUIRE_UI_THREAD();
  if (!initialized_) Init();
  listeners_.insert(listener);
}

void TranslationModels::RemoveListener(Listener* listener) {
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
  queue_.clear();
  for (auto& [name, f] : files_) {
    if (f.state == State::kQueued || f.state == State::kDownloading) f.state = State::kNone;
  }
}

const translate::ModelCatalog& TranslationModels::Catalog() {
  if (!initialized_) Init();
  return catalog_;
}

void TranslationModels::Init() {
  initialized_ = true;
  catalog_ = translate::BuiltInModelCatalog();
#if VEYRA_TEST_HOOKS
  CefRefPtr<CefCommandLine> cl = CefCommandLine::GetGlobalCommandLine();
  // Test builds: a catalog file (the end-to-end test's own files and hashes) and a loopback base URL.
  if (cl && cl->HasSwitch("veyra-translate-catalog-test")) {
    std::string text, error;
    if (update::ReadSmallFile(cl->GetSwitchValue("veyra-translate-catalog-test").ToString(), &text, 256 * 1024)) {
      if (auto parsed = translate::ParseModelCatalog(text, &error)) {
        catalog_ = std::move(*parsed);
      } else {
        LOG(ERROR) << "translate: test catalog rejected: " << error;
      }
    }
  }
  if (cl && cl->HasSwitch("veyra-translate-base-test")) {
    base_override_ = cl->GetSwitchValue("veyra-translate-base-test").ToString();
  }
#endif
  RefreshBase();
  const std::string& root = RunUserDataRoot();
  if (!root.empty()) folder_ = update::Utf8Path(PathFromUtf8(root) / "Veyra" / "translation");
  files_[catalog_.engine.name];
  for (const translate::ModelPair& p : catalog_.pairs) {
    for (const translate::ModelFile& f : p.files) files_[f.name];
  }
  if (folder_.empty()) return;
  const std::string folder = folder_;
  const translate::ModelCatalog catalog = catalog_;
  PostToFile([folder, catalog] {
    std::error_code ec;
    const fs::path dir = PathFromUtf8(folder);
    fs::create_directories(dir, ec);
    std::vector<translate::FoundFile> found;
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
      std::error_code e2;
      if (!it->is_regular_file(e2)) continue;
      found.push_back({update::Utf8Path(it->path().filename()), static_cast<uint64_t>(it->file_size(e2))});
    }
    std::set<std::string> stale;
    for (const std::string& name : translate::StaleModelFiles(catalog, found)) {
      std::error_code e3;
      fs::remove(dir / PathFromUtf8(name), e3);
      stale.insert(name);
      LOG(WARNING) << "translate: removed " << name << " from the model folder";
    }
    std::set<std::string> ready;
    std::map<std::string, uint64_t> parts;
    for (const translate::FoundFile& f : found) {
      if (stale.count(f.name)) continue;
      if (IsPart(f.name)) {
        parts[f.name.substr(0, f.name.size() - 5)] = f.size;
      } else {
        ready.insert(f.name);
      }
    }
    PostToUi([ready = std::move(ready), parts = std::move(parts)]() mutable {
      TranslationModels::Get().OnScanned(std::move(ready), std::move(parts));
    });
  });
}

void TranslationModels::OnScanned(std::set<std::string> ready, std::map<std::string, uint64_t> parts) {
  scanned_ = true;
  // A file of the right size that this run has not hashed yet is trusted as verified: it was renamed from its
  // .part only after its SHA-256 matched (the folder belongs to this install).
  for (const std::string& name : ready) {
    const translate::ModelFile* known = translate::FindModelFile(catalog_, name);
    if (!known) continue;
    FileState& f = files_[name];
    f.state = State::kReady;
    f.received = known->bytes;
    std::lock_guard<std::mutex> hold(ready_lock_);
    ready_paths_[name] = PathOf(name);
  }
  for (const auto& [name, size] : parts) {
    auto it = files_.find(name);
    if (it != files_.end() && it->second.state != State::kReady) it->second.received = size;
  }
  Notify(false);
  Pump();
}

void TranslationModels::RefreshBase() {
  base_ = base_override_.empty() ? UpdateClient::Get().FeedUrl() : base_override_;
  if (!base_.empty() && base_.back() != '/') base_ += '/';
  if (!update::IsValidFeedUrl(base_)) base_.clear();
}

std::string TranslationModels::PathOf(const std::string& file) const {
  return update::Utf8Path(PathFromUtf8(folder_) / PathFromUtf8(file));
}

const TranslationModels::FileState* TranslationModels::StateOf(const std::string& file) const {
  auto it = files_.find(file);
  return it == files_.end() ? nullptr : &it->second;
}

std::string TranslationModels::StateName(const std::vector<std::string>& files, uint64_t* received,
                                         std::string* error) const {
  bool all_ready = !files.empty(), downloading = false, verifying = false, queued = false, failed = false;
  uint64_t total = 0;
  for (const std::string& name : files) {
    const FileState* f = StateOf(name);
    const translate::ModelFile* known = translate::FindModelFile(catalog_, name);
    if (!f || !known) {
      all_ready = false;
      continue;
    }
    total += std::min<uint64_t>(f->received, known->bytes);
    all_ready = all_ready && f->state == State::kReady;
    downloading = downloading || f->state == State::kDownloading;
    verifying = verifying || f->state == State::kVerifying;
    queued = queued || f->state == State::kQueued;
    if (f->state == State::kFailed) {
      failed = true;
      if (error && error->empty()) *error = f->error;
    }
  }
  if (received) *received = total;
  if (all_ready) return "ready";
  if (downloading) return "downloading";
  if (verifying) return "verifying";
  if (queued) return "queued";
  if (failed) return "failed";
  return "none";
}

CefRefPtr<CefDictionaryValue> TranslationModels::List() {
  CEF_REQUIRE_UI_THREAD();
  if (!initialized_) Init();
  RefreshBase();
  CefRefPtr<CefDictionaryValue> out = CefDictionaryValue::Create();
  out->SetBool("available", !base_.empty() && !folder_.empty());
  CefRefPtr<CefDictionaryValue> engine = CefDictionaryValue::Create();
  uint64_t received = 0;
  std::string error;
  engine->SetString("state", StateName({catalog_.engine.name}, &received, &error));
  engine->SetDouble("bytes", static_cast<double>(catalog_.engine.bytes));
  engine->SetDouble("received", static_cast<double>(received));
  engine->SetString("version", catalog_.engine_version);
  out->SetDictionary("engine", engine);
  CefRefPtr<CefListValue> pairs = CefListValue::Create();
  for (const translate::ModelPair& p : catalog_.pairs) {
    CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
    d->SetString("id", p.id());
    d->SetString("from", p.from);
    d->SetString("to", p.to);
    d->SetString("version", p.version);
    d->SetString("quality", p.quality);
    d->SetDouble("bytes", static_cast<double>(p.bytes()));
    std::vector<std::string> files = FilesOf(p);
    received = 0;
    error.clear();
    const std::string own = StateName(files, &received, &error);
    files.push_back(catalog_.engine.name);
    uint64_t with_engine = 0;
    std::string state = StateName(files, &with_engine, &error);
    // A pair whose own files are on disk but whose engine is not is still "ready" for the list once the engine
    // is (the engine is shared); show the pair's own progress.
    if (own == "ready" && state != "ready") state = StateName({catalog_.engine.name}, nullptr, &error);
    d->SetString("state", state);
    d->SetDouble("received", static_cast<double>(received));
    if (state == "failed") d->SetString("error", error);
    pairs->SetDictionary(pairs->GetSize(), d);
  }
  out->SetList("pairs", pairs);
  return out;
}

bool TranslationModels::PairReady(const std::string& id) const {
  const translate::ModelPair* p = translate::FindPairById(catalog_, id);
  if (!p) return false;
  std::vector<std::string> files = FilesOf(*p);
  files.push_back(catalog_.engine.name);
  return StateName(files, nullptr, nullptr) == "ready";
}

bool TranslationModels::PairBusy(const std::string& id) const {
  const translate::ModelPair* p = translate::FindPairById(catalog_, id);
  if (!p) return false;
  std::vector<std::string> files = FilesOf(*p);
  files.push_back(catalog_.engine.name);
  for (const std::string& name : files) {
    const FileState* f = StateOf(name);
    if (f && (f->state == State::kQueued || f->state == State::kDownloading || f->state == State::kVerifying)) {
      return true;
    }
  }
  return false;
}

bool TranslationModels::Download(const std::string& id, std::string* why) {
  CEF_REQUIRE_UI_THREAD();
  if (!initialized_) Init();
  RefreshBase();
  const translate::ModelPair* p = translate::FindPairById(catalog_, id);
  if (!p) {
    *why = "unknown language pair";
    return false;
  }
  if (base_.empty() || folder_.empty()) {
    *why = "no update server is configured";
    return false;
  }
  // The engine first (small, needed by every pair), then the vocabularies and the model.
  bool queued = Enqueue(catalog_.engine.name);
  for (const translate::ModelFile& f : p->files) queued = Enqueue(f.name) || queued;
  if (queued) Notify(false);
  Pump();
  return true;
}

bool TranslationModels::Enqueue(const std::string& file) {
  auto it = files_.find(file);
  if (it == files_.end()) return false;
  FileState& f = it->second;
  if (f.state != State::kNone && f.state != State::kFailed) return false;
  f.state = State::kQueued;
  f.error.clear();
  f.retries = 0;
  queue_.push_back(file);
  return true;
}

void TranslationModels::Pump() {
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

void TranslationModels::StartFetch(const std::string& file) {
  const translate::ModelFile* known = translate::FindModelFile(catalog_, file);
  const std::string url = translate::ModelFileUrl(base_, file);
  FileState& f = files_[file];
  if (!known || url.empty()) {
    f.state = State::kFailed;
    f.error = "invalid address";
    Notify(false);
    return;
  }
  const std::string part = PathOf(file) + ".part";
  std::error_code ec;
  uint64_t have = 0;
  const fs::path part_path = PathFromUtf8(part);
  if (fs::is_regular_file(part_path, ec)) have = static_cast<uint64_t>(fs::file_size(part_path, ec));
  if (ec || have >= known->bytes) have = 0;
  out_ = update::OpenFileUtf8(part, have > 0 ? "ab" : "wb");
  if (!out_) {
    f.state = State::kFailed;
    f.error = "cannot write the model folder";
    Notify(false);
    return;
  }
  active_ = file;
  resume_from_ = have;
  out_checked_ = false;
  f.state = State::kDownloading;
  f.received = have;
  LOG(WARNING) << "translate: downloading " << file << (have ? " from byte " + std::to_string(have) : std::string());
  fetch_ = new Fetch(generation_);
  fetch_->Start(url, have);
  Notify(false);
}

void TranslationModels::OnData(const void* data, size_t size, int status) {
  if (active_.empty() || !out_) return;
  FileState& f = files_[active_];
  const uint64_t expected = translate::FindModelFile(catalog_, active_)->bytes;
  if (status != 200 && status != 206) return;
  if (!out_checked_) {
    out_checked_ = true;
    if (status == 200 && resume_from_ > 0) {
      std::fclose(out_);
      out_ = update::OpenFileUtf8(PathOf(active_) + ".part", "wb");
      resume_from_ = 0;
      f.received = 0;
      if (!out_) return;
    }
  }
  if (f.received + size > expected) {
    const std::string file = active_;
    fetch_->Cancel();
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
    out_ = nullptr;
    return;
  }
  f.received += size;
  Notify(true);
}

void TranslationModels::OnFetchDone(int status, const std::string& error, bool network) {
  fetch_ = nullptr;
  const std::string file = active_;
  active_.clear();
  const bool written = out_ != nullptr && std::fclose(out_) == 0;
  out_ = nullptr;
  if (file.empty()) return;
  FileState& f = files_[file];
  const translate::ModelFile* known = translate::FindModelFile(catalog_, file);
  if (!error.empty()) {
    Fail(file, error, network || status == 0 || status >= 500);
    return;
  }
  if (!written) {
    Fail(file, "cannot write the model folder", false);
    return;
  }
  if (!known || f.received != known->bytes) {
    Fail(file, "the download stopped early", true);
    return;
  }
  f.state = State::kVerifying;
  Notify(false);
  const std::string path = PathOf(file);
  const std::string sha = known->sha256;
  const uint64_t bytes = known->bytes;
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
        error = "cannot write the model folder";
      }
    } else {
      error = "the download did not match the expected file";
    }
    if (!ok) fs::remove(PathFromUtf8(part), ec);
    PostToUi([file, ok, error] { TranslationModels::Get().OnVerified(file, ok, error); });
  });
  Pump();
}

void TranslationModels::OnVerified(const std::string& file, bool ok, const std::string& error) {
  FileState& f = files_[file];
  if (f.state != State::kVerifying) return;  // removed meanwhile
  if (ok) {
    f.state = State::kReady;
    f.error.clear();
    {
      std::lock_guard<std::mutex> hold(ready_lock_);
      ready_paths_[file] = PathOf(file);
    }
    LOG(WARNING) << "translate: " << file << " verified";
    Notify(false);
  } else {
    LOG(ERROR) << "translate: " << file << " refused: " << error;
    f.received = 0;
    Fail(file, error, false);
  }
}

void TranslationModels::Fail(const std::string& file, const std::string& error, bool retry) {
  FileState& f = files_[file];
  if (retry && f.retries < kMaxRetries) {
    const int64_t delay = kRetryDelayMs[f.retries++];
    f.state = State::kQueued;
    LOG(WARNING) << "translate: " << file << ": " << error << "; retrying in " << delay << " ms";
    const int generation = generation_;
    PostToUiDelayed(
        [file, generation] {
          TranslationModels& self = TranslationModels::Get();
          if (generation != self.generation_) return;
          self.queue_.push_back(file);
          self.Pump();
        },
        delay);
    Notify(false);
    Pump();
    return;
  }
  f.state = State::kFailed;
  f.error = error;
  LOG(ERROR) << "translate: " << file << " failed: " << error;
  Notify(false);
  Pump();
}

void TranslationModels::Cancel(const std::string& file) {
  if (active_ != file) return;
  if (fetch_) fetch_->Cancel();
  fetch_ = nullptr;
  if (out_) std::fclose(out_);
  out_ = nullptr;
  active_.clear();
}

void TranslationModels::DropFile(const std::string& file) {
  Cancel(file);
  files_[file] = FileState{};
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

bool TranslationModels::Remove(const std::string& id, std::string* why) {
  CEF_REQUIRE_UI_THREAD();
  if (!initialized_) Init();
  const translate::ModelPair* p = translate::FindPairById(catalog_, id);
  if (!p) {
    *why = "unknown language pair";
    return false;
  }
  for (const translate::ModelFile& f : p->files) DropFile(f.name);
  // The engine goes with the last pair.
  bool other = false;
  for (const translate::ModelPair& q : catalog_.pairs) {
    if (q.id() == id) continue;
    for (const translate::ModelFile& f : q.files) {
      const FileState* s = StateOf(f.name);
      other = other || (s && s->state != State::kNone);
    }
  }
  if (!other) DropFile(catalog_.engine.name);
  Notify(false);
  Pump();
  return true;
}

std::string TranslationModels::ServablePath(const std::string& file) {
  std::lock_guard<std::mutex> hold(ready_lock_);
  auto it = ready_paths_.find(file);
  return it == ready_paths_.end() ? std::string() : it->second;
}

void TranslationModels::Notify(bool progress) {
  if (progress) {
    const int64_t now = NowMs();
    if (now - last_progress_ < kProgressIntervalMs) return;
    last_progress_ = now;
  }
  const std::set<Listener*> listeners = listeners_;
  for (Listener* l : listeners) {
    if (listeners_.count(l)) l->OnModelsChanged();
  }
}

}  // namespace veyra
