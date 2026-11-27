#include "app/features/vault/vault_service.h"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <system_error>

#include "app/core/profile_hub.h"
#include "app/features/sync/cef_env.h"
#include "app/features/sync/sync_service.h"
#include "app/features/vault/core/local_file_io.h"
#include "app/features/vault/core/name_rules.h"
#include "app/features/vault/sync_link.h"
#include "app/services/util/utf8_path.h"
#include "include/base/cef_logging.h"
#include "include/cef_stream.h"
#include "include/wrapper/cef_helpers.h"

namespace veyra::vault {

namespace {

constexpr int64_t kDragMaxAgeMs = 2 * 60 * 1000;
constexpr size_t kMaxDragContents = 64u << 20;  // a file dragged out of a web page, kept in memory until the drop

int64_t NowMs() {
  using namespace std::chrono;
  return duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
}

// Collects the bytes CefDragData::GetFileContents writes.
class MemoryWriter : public CefWriteHandler {
 public:
  size_t Write(const void* ptr, size_t size, size_t n) override {
    const size_t bytes = size * n;
    if (data_.size() + bytes > kMaxDragContents) {
      too_large_ = true;
      return 0;
    }
    const auto* p = static_cast<const uint8_t*>(ptr);
    data_.insert(data_.end(), p, p + bytes);
    return n;
  }
  int Seek(int64_t, int) override { return -1; }
  int64_t Tell() override { return static_cast<int64_t>(data_.size()); }
  int Flush() override { return 0; }
  bool MayBlock() override { return false; }
  Bytes data_;
  bool too_large_ = false;
  IMPLEMENT_REFCOUNTING(MemoryWriter);
};

}  // namespace

// static
VaultService& VaultService::Get() {
  static VaultService* service = new VaultService();  // never destroyed (like SyncService)
  return *service;
}

VaultService::VaultService() = default;
VaultService::~VaultService() = default;

void VaultService::AddListener(VaultEngine::Observer* listener) {
  CEF_REQUIRE_UI_THREAD();
  listeners_.insert(listener);
  if (!hooked_) {
    hooked_ = true;
    sync::SyncService::Get().SetEngineLifecycle([this](sync::Engine* e) { OnSyncEngine(e); },
                                                [this] { OnSyncEngineGoing(); });
  }
}

void VaultService::RemoveListener(VaultEngine::Observer* listener) {
  CEF_REQUIRE_UI_THREAD();
  listeners_.erase(listener);
}

void VaultService::OnSyncEngine(sync::Engine* engine) {
  if (engine_) return;
  const std::string root = ProfileHub::Get().root();
  std::string dir;
  if (!root.empty()) {
    std::error_code ec;
    const std::filesystem::path p = PathFromUtf8(root) / "Veyra" / "vault";
    std::filesystem::create_directories(p, ec);
    dir = PathToUtf8(p);
  } else {
    LOG(ERROR) << "vault: no user data root; the Vault index is in memory only";
  }
  env_ = std::make_unique<sync::CefEnv>();
  transport_ = std::make_unique<sync::CefTransport>();
  files_ = std::make_unique<LocalFileIo>();
  link_ = std::make_unique<SyncLink>(engine);
  EngineConfig config;
  config.dir = dir;
  engine_ = std::make_unique<VaultEngine>(env_.get(), transport_.get(), link_.get(), files_.get(), config);
  engine_->AddObserver(this);
  link_->SetRotationHook(engine_->rotation_hook());
  engine_->Start();
}

void VaultService::OnSyncEngineGoing() {
  // The app quits: finish the Vault's writes before the sync engine (its account) goes.
  if (!engine_) return;
  link_->SetRotationHook(nullptr);
  engine_->RemoveObserver(this);
  engine_->Shutdown();
  engine_.reset();
  link_->Detach();
  link_.reset();
  transport_.reset();
  drags_.clear();
}

void VaultService::RecordDrag(int window_id, int browser_id, bool sidebar, CefRefPtr<CefDragData> data) {
  if (!data) return;
  Drag d;
  d.at_ms = NowMs();
  d.window_id = window_id;
  d.browser_id = browser_id;
  d.sidebar = sidebar;
  if (data->IsFile()) {
    std::vector<CefString> paths;
    data->GetFilePaths(paths);
    for (const CefString& p : paths) {
      const std::string path = p.ToString();
      if (path.empty()) continue;
      d.input.paths.push_back(path);
      d.names.push_back(PathToUtf8(PathFromUtf8(path).filename()));
    }
    // A file dragged out of a web page has contents but no path.
    if (d.input.paths.empty() && !data->GetFileName().empty()) {
      CefRefPtr<MemoryWriter> writer = new MemoryWriter();
      data->GetFileContents(CefStreamWriter::CreateForHandler(writer));
      if (!writer->too_large_ && !writer->data_.empty()) {
        VaultEngine::NativeInput::Blob blob;
        blob.name = RepairName(data->GetFileName().ToString(), "Dropped file");
        blob.mime = GuessMime(blob.name, writer->data_.data(), writer->data_.size());
        blob.data = std::move(writer->data_);
        d.names.push_back(blob.name);
        d.input.blobs.push_back(std::move(blob));
      }
    }
  }
  if (data->IsLink()) {
    d.input.link_url = data->GetLinkURL().ToString();
    d.input.link_title = data->GetLinkTitle().ToString();
  }
  if (data->IsFragment()) {
    d.input.text = data->GetFragmentText().ToString();
    d.input.origin_url = data->GetFragmentBaseURL().ToString();
  }
  drags_.erase(std::remove_if(drags_.begin(), drags_.end(),
                              [&](const Drag& x) {
                                return (x.window_id == window_id && x.browser_id == browser_id && x.sidebar == sidebar) ||
                                       NowMs() - x.at_ms > kDragMaxAgeMs;
                              }),
               drags_.end());
  drags_.push_back(std::move(d));
}

bool VaultService::TakeDrop(int window_id, int browser_id, bool sidebar, const DropExpectation& expected,
                            VaultEngine::NativeInput* out) {
  const int64_t now = NowMs();
  for (auto it = drags_.begin(); it != drags_.end(); ++it) {
    if (it->window_id != window_id || it->sidebar != sidebar || (!sidebar && it->browser_id != browser_id)) continue;
    if (now - it->at_ms > kDragMaxAgeMs) continue;
    const size_t have = it->input.paths.size() + it->input.blobs.size();
    if (have != expected.files.size()) continue;
    // Same names (the page sees the file names of the drag), in any order.
    std::vector<std::string> a = it->names, b;
    for (const DropExpectation::File& f : expected.files) b.push_back(f.name);
    std::sort(a.begin(), a.end());
    std::sort(b.begin(), b.end());
    bool names_ok = true;
    for (size_t i = 0; i < a.size() && i < b.size(); ++i) {
      // The page may get a repaired or NFC name; compare loosely (fold).
      names_ok = names_ok && Fold(a[i]).value_or(a[i]) == Fold(b[i]).value_or(b[i]);
    }
    if (!names_ok && !b.empty()) continue;
    *out = std::move(it->input);
    if (!expected.has_link) {
      out->link_url.clear();
      out->link_title.clear();
    }
    if (!expected.has_text) out->text.clear();
    drags_.erase(it);
    return true;
  }
  return false;
}

void VaultService::OnVaultStatus(const VaultStatus& status) {
  auto copy = listeners_;
  for (auto* l : copy) {
    if (listeners_.count(l)) l->OnVaultStatus(status);
  }
}

void VaultService::OnVaultChanged(uint64_t seq, const std::vector<std::string>& ids, bool remote) {
  auto copy = listeners_;
  for (auto* l : copy) {
    if (listeners_.count(l)) l->OnVaultChanged(seq, ids, remote);
  }
}

void VaultService::OnTransfers(const std::vector<TransferView>& changed, const std::vector<std::string>& removed) {
  auto copy = listeners_;
  for (auto* l : copy) {
    if (listeners_.count(l)) l->OnTransfers(changed, removed);
  }
}

void VaultService::OnNotice(const Notice& notice) {
  auto copy = listeners_;
  for (auto* l : copy) {
    if (listeners_.count(l)) l->OnNotice(notice);
  }
}

void VaultService::OnStashChanged(int count, int64_t next_expiry_ms, uint32_t ttl_seconds) {
  auto copy = listeners_;
  for (auto* l : copy) {
    if (listeners_.count(l)) l->OnStashChanged(count, next_expiry_ms, ttl_seconds);
  }
}

}  // namespace veyra::vault
