#include "app/features/sync/sync_service.h"

#include <filesystem>
#include <system_error>

#include "app/core/profile_hub.h"
#include "app/features/feature.h"
#include "app/features/sync/cef_env.h"
#include "app/platform/network_status.h"
#include "app/services/crypto/crypto.h"
#include "app/services/util/utf8_path.h"
#include "include/base/cef_logging.h"
#include "include/cef_command_line.h"
#include "include/wrapper/cef_helpers.h"
#include "veyra_build_config.h"

namespace veyra::sync {

// static
SyncService& SyncService::Get() {
  static SyncService* service = new SyncService();  // Never destroyed (like UpdateClient).
  return *service;
}

SyncService::SyncService() = default;
SyncService::~SyncService() = default;

void SyncService::Init() {
  const std::string root = ProfileHub::Get().root();
  std::string db_path = ":memory:";
  if (!root.empty()) {
    // The keystore root (<root>/Keystore on Windows) is set by ProfileHub::Init.
    std::error_code ec;
    const std::filesystem::path dir = veyra::PathFromUtf8(root) / "Veyra";
    std::filesystem::create_directories(dir, ec);
    db_path = veyra::PathToUtf8(dir / "sync.db");
  } else {
    LOG(ERROR) << "sync: no user data root; sync state is in memory only";
  }
  if (!veyra::crypto::Init()) LOG(ERROR) << "sync: libsodium did not initialize";
  env_ = std::make_unique<CefEnv>();
  transport_ = std::make_unique<CefTransport>();
  EngineConfig config;
  config.db_path = db_path;
  config.default_server = VEYRA_SYNC_DEFAULT_SERVER;
  config.device_name = DefaultDeviceName();
  engine_ = std::make_unique<Engine>(env_.get(), transport_.get(), std::move(config));
  engine_->AddObserver(this);
  engine_->SetProfilesAdapter(CreateProfilesAdapter());
  engine_->AddAccountAdapter(CreateSendTabAdapter());
  engine_->Start();
  if (on_created_) on_created_(engine_.get());
  // Metered networks (SYNC-014): history and large first uploads wait (Settings -> Sync).
#if VEYRA_TEST_HOOKS
  // Tests: --veyra-test-metered=1|0 fixes the network's cost instead of asking the OS.
  CefRefPtr<CefCommandLine> cl = CefCommandLine::GetGlobalCommandLine();
  if (cl && cl->HasSwitch("veyra-test-metered")) {
    engine_->SetNetworkMetered(cl->GetSwitchValue("veyra-test-metered").ToString() == "1");
    return;
  }
#endif
  platform::StartMeteredMonitor([](bool metered) {
    if (Engine* e = SyncService::Get().engine()) e->SetNetworkMetered(metered);
  });
}

void SyncService::AddListener(Listener* listener, FeatureHost& host, const std::string& profile_dir) {
  CEF_REQUIRE_UI_THREAD();
  if (!engine_) Init();
  listeners_.insert(listener);
  engine_->AttachProfile(profile_dir, CreateProfileAdapters(host, profile_dir),
                         [profile_dir] { return SyncIdForProfileDir(profile_dir); });
}

void SyncService::RemoveListener(Listener* listener, const std::string& profile_dir) {
  CEF_REQUIRE_UI_THREAD();
  listeners_.erase(listener);
  if (!engine_) return;
  engine_->DetachProfile(profile_dir);
  if (listeners_.empty()) {
    // The last profile closed: the app quits. Stop everything and flush sync.db; a later profile
    // start (none in practice) creates a fresh engine.
    platform::StopMeteredMonitor();
    if (on_going_) on_going_();
    engine_->RemoveObserver(this);
    engine_->Shutdown();
    engine_.reset();
  }
}

void SyncService::SetEngineLifecycle(std::function<void(Engine*)> created, std::function<void()> going) {
  CEF_REQUIRE_UI_THREAD();
  on_created_ = std::move(created);
  on_going_ = std::move(going);
  if (engine_ && on_created_) on_created_(engine_.get());
}

void SyncService::OnSyncChanged() {
  // Status changes come in bursts (every collection of a sync); tell the windows at most every 150 ms.
  if (notify_scheduled_) return;
  notify_scheduled_ = true;
  env_->PostDelayed(150, [] {
    SyncService& s = SyncService::Get();
    s.notify_scheduled_ = false;
    auto copy = s.listeners_;
    for (Listener* l : copy) {
      if (s.listeners_.count(l)) l->OnSyncChanged();
    }
  });
}

void SyncService::OnDevicesChanged() {
  auto copy = listeners_;
  for (Listener* l : copy) {
    if (listeners_.count(l)) l->OnSyncDevicesChanged();
  }
}

}  // namespace veyra::sync
