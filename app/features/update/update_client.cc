#include "app/features/update/update_client.h"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <system_error>

#include "app/core/settings.h"
#include "app/core/veyra_window.h"
#include "app/platform/update_platform.h"
#include "app/services/update/install_state.h"
#include "app/services/update/mac_install.h"
#include "app/services/update/package.h"
#include "app/services/update/version.h"
#include "app/services/util/utf8_path.h"
#include "include/base/cef_callback.h"
#include "include/base/cef_logging.h"
#include "include/cef_command_line.h"
#include "include/cef_request_context.h"
#include "include/cef_task.h"
#include "include/cef_urlrequest.h"
#include "include/wrapper/cef_closure_task.h"
#include "include/wrapper/cef_helpers.h"
#include "veyra_build_config.h"

namespace veyra {
namespace {

namespace fs = std::filesystem;
using update::Utf8Path;

// The timer wakes up at least this often to re-evaluate the schedule (the
// machine may have slept; settings may change).
constexpr int64_t kMaxTimerDelay = 10 * update::kMinute;
constexpr int64_t kProgressInterval = 500;
constexpr char kStagedManifest[] = "staged-manifest";
// The feed folder and manifest platform of this build.
#if defined(__APPLE__)
constexpr std::string_view kPlatform = update::kPlatformMacArm64;
#else
constexpr std::string_view kPlatform = update::kPlatformWindowsX64;
#endif

int64_t WallNow() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(
             std::chrono::system_clock::now().time_since_epoch())
      .count();
}

// Seconds from a numeric test switch (0 = absent or invalid).
#if VEYRA_UPDATE_TEST_HOOKS
int64_t SwitchSeconds(CefRefPtr<CefCommandLine> cl, const char* name) {
  if (!cl->HasSwitch(name)) return 0;
  const std::string v = cl->GetSwitchValue(name).ToString();
  const long long n = std::atoll(v.c_str());
  return n > 0 && n < 7 * 24 * 3600 ? n : 0;
}
#endif

}  // namespace

// One HTTP GET (manifest or package).
class UpdateClient::Fetch : public CefURLRequestClient {
 public:
  enum class Kind { kManifest, kPackage };
  Fetch(Kind kind, int generation, int64_t limit)
      : kind_(kind), generation_(generation), limit_(limit) {}

  void Start(const std::string& url) {
    CefRefPtr<CefRequest> request = CefRequest::Create();
    request->SetURL(url);
    request->SetMethod("GET");
    // No cookies or stored credentials (no UR_FLAG_ALLOW_STORED_CREDENTIALS),
    // no HTTP cache, no redirects (the feed has none; a redirect would send
    // the request to a host nobody configured).
    request->SetFlags(UR_FLAG_DISABLE_CACHE | UR_FLAG_NO_RETRY_ON_5XX | UR_FLAG_STOP_ON_REDIRECT);
    request_ = CefURLRequest::Create(request, this, nullptr);
  }
  void Cancel() {
    cancelled_ = true;
    if (request_) request_->Cancel();
  }

  void OnRequestComplete(CefRefPtr<CefURLRequest> request) override {
    request_ = nullptr;  // Breaks the request <-> client reference cycle.
    if (cancelled_) return;
    CefRefPtr<CefResponse> response = request->GetResponse();
    const int status = response ? response->GetStatus() : 0;
    std::string error;
    if (too_large_) {
      error = kind_ == Kind::kManifest ? "manifest too large" : "package larger than announced";
    } else if (request->GetRequestStatus() != UR_SUCCESS) {
      error = "network error " + std::to_string(static_cast<int>(request->GetRequestError()));
    } else if (status != 200) {
      error = "server answered HTTP " + std::to_string(status);
    }
    UpdateClient& client = UpdateClient::Get();
    if (generation_ != client.generation_) return;
    if (kind_ == Kind::kManifest) {
      client.OnManifest(status, body_, error);
    } else {
      client.OnDownloadDone(status, error);
    }
  }
  void OnUploadProgress(CefRefPtr<CefURLRequest>, int64_t, int64_t) override {}
  void OnDownloadProgress(CefRefPtr<CefURLRequest>, int64_t, int64_t) override {}
  void OnDownloadData(CefRefPtr<CefURLRequest> request, const void* data,
                      size_t size) override {
    if (cancelled_ || too_large_) return;
    received_ += static_cast<int64_t>(size);
    if (received_ > limit_) {
      too_large_ = true;
      body_.clear();
      request->Cancel();
      return;
    }
    if (kind_ == Kind::kManifest) {
      body_.append(static_cast<const char*>(data), size);
    } else if (generation_ == UpdateClient::Get().generation_) {
      UpdateClient::Get().OnDownloadData(data, size, limit_);
    }
  }
  bool GetAuthCredentials(bool, const CefString&, int, const CefString&, const CefString&,
                          CefRefPtr<CefAuthCallback>) override {
    return false;  // Never authenticate: the feed needs no credentials (UPD-005).
  }

 private:
  const Kind kind_;
  const int generation_;
  const int64_t limit_;
  CefRefPtr<CefURLRequest> request_;
  std::string body_;
  int64_t received_ = 0;
  bool too_large_ = false;
  bool cancelled_ = false;
  IMPLEMENT_REFCOUNTING(Fetch);
};

// static
UpdateClient& UpdateClient::Get() {
  static UpdateClient* client = new UpdateClient();  // Never destroyed.
  return *client;
}

int64_t UpdateClient::Now() const { return WallNow(); }

void UpdateClient::Init() {
  initialized_ = true;
  CefRefPtr<CefCommandLine> cl = CefCommandLine::GetGlobalCommandLine();
  test_hooks_ = VEYRA_UPDATE_TEST_HOOKS != 0;
  supported_ = platform::UpdaterSupported();
  const std::string exe = platform::ExecutablePath();
  running_version_ = update::RunningVersion(VEYRA_VERSION, exe, test_hooks_);

  std::error_code ec;
  [[maybe_unused]] const fs::path exe_dir = veyra::PathFromUtf8(exe).parent_path();
#if defined(__APPLE__)
  // macOS (mac_install.h): Veyra.app in /Applications or ~/Applications,
  // writable, not translocated. install_root_ is the work folder
  // <user data root>/Updates (same layout as the Windows install root: app\,
  // pending, health\, update\, install.state). Build folders never update.
  bool any_folder = false;
#if VEYRA_UPDATE_TEST_HOOKS
  any_folder = test_hooks_ && cl->HasSwitch("veyra-update-test-any-folder");
#endif
  bundle_ = update::mac::BundleFromExecutable(exe);
  location_ = platform::MacBundleLocation(bundle_, any_folder);
  installed_ = supported_ && location_ == update::OffReason::kNone && !RunUserDataRoot().empty();
  if (installed_) install_root_ = RunUserDataRoot() + "/" + update::mac::kUpdatesDir;
  const fs::path root = veyra::PathFromUtf8(install_root_);
#else
  // Installed layout: <root>\app\<version>\veyra.exe next to <root>\install.state.
  // A build folder (out\...\app\Release) never matches (folder name and
  // install.state), so development builds stay update-free.
  const fs::path root = exe_dir.parent_path().parent_path();
  installed_ = supported_ && !exe.empty() &&
               Utf8Path(exe_dir.filename()) == running_version_ &&
               Utf8Path(exe_dir.parent_path().filename()) == update::kAppDir &&
               fs::is_regular_file(root / update::kInstallStateFile, ec);
  if (installed_) install_root_ = Utf8Path(root);
#endif

  static const char* const kEmbedded[] = VEYRA_UPDATE_PUBLIC_KEYS;
  keys_ = update::ParseTrustedKeys(kEmbedded);
#if VEYRA_UPDATE_TEST_HOOKS  // Compiled only into builds with update test hooks (audit F7).
  if (test_hooks_) {
    // Development builds only: the end-to-end test's key, generated at test
    // time. The define is OFF in release presets, so this cannot be used to
    // bypass verification there.
    const std::string key_file = cl->GetSwitchValue("veyra-update-test-key").ToString();
    std::string text;
    if (!key_file.empty() && update::ReadSmallFile(key_file, &text, 4096)) {
      for (const auto& k : update::ParsePublicKeyFile(text)) keys_.push_back(k);
    }
    if (const int64_t s = SwitchSeconds(cl, "veyra-update-first-check")) {
      schedule_.first_delay = s * 1000;
    }
    if (const int64_t s = SwitchSeconds(cl, "veyra-update-interval")) {
      schedule_.interval = s * 1000;
      schedule_.retry_base = std::min(schedule_.retry_base, s * 1000);
    }
    if (const int64_t s = SwitchSeconds(cl, "veyra-update-health-delay")) {
      health_delay_ms_ = s * 1000;
    }
    // A deliberately broken build for the crash-loop test (UPD-004).
    if (fs::exists(exe_dir / "veyra-test-crash-at-start", ec)) {
      LOG(ERROR) << "update: test crash at start (" << running_version_ << ")";
      std::_Exit(70);
    }
  }
#endif

  // <user data root>/Veyra/update.state (the global context's directory is
  // <root>/Default, as in veyra_app.cc).
  CefRefPtr<CefRequestContext> global = CefRequestContext::GetGlobalContext();
  const std::string cache = global ? global->GetCachePath().ToString() : std::string();
  if (!cache.empty()) {
    const fs::path dir = veyra::PathFromUtf8(cache).parent_path() / "Veyra";
    fs::create_directories(dir, ec);
    state_path_ = Utf8Path(dir / "update.state");
  }
  std::string text;
  if (!state_path_.empty() && update::ReadSmallFile(state_path_, &text, 64 * 1024)) {
    state_ = update::ParseClientState(text);
  } else {
    state_.feed_url = VEYRA_UPDATE_DEFAULT_FEED;  // First run: the build's default.
    if (!update::IsValidFeedUrl(state_.feed_url)) state_.feed_url.clear();
  }
  if (cl->HasSwitch("veyra-update-feed")) {
    const std::string url = cl->GetSwitchValue("veyra-update-feed").ToString();
    if (update::IsValidFeedUrl(url) && !url.empty()) {
      feed_override_ = url;
    } else {
      LOG(ERROR) << "update: ignoring invalid --veyra-update-feed";
    }
  }
  if (cl->HasSwitch("veyra-update-channel")) {
    if (auto c = update::ParseChannel(cl->GetSwitchValue("veyra-update-channel").ToString())) {
      state_.channel = *c;
    }
  }

  if (installed_) {
    platform::HoldNamedMutex(update::InstanceMutexName(install_root_));
    if (update::ReadSmallFile(Utf8Path(root / update::kInstallStateFile), &text)) {
      skipped_ = update::ParseInstallState(text).skipped;
    }
    LoadStaged();
  }
  const update::OffReason off = Off();
  LOG(WARNING) << "update: running " << running_version_
               << (installed_ ? " from an installed layout" : " from a build folder") << "; "
               << (off == update::OffReason::kNone
                       ? "updates on (" + std::string(update::ChannelName(state_.channel)) + ")"
                       : "updates off: " + update::OffMessage(off));
}

update::OffReason UpdateClient::Off() const {
  const std::string& feed = feed_override_.empty() ? state_.feed_url : feed_override_;
  return update::ComputeOffReason(supported_, installed_, !keys_.empty(), feed, location_);
}

void UpdateClient::AddListener(Listener* listener) {
  CEF_REQUIRE_UI_THREAD();
  if (!initialized_) Init();
  listeners_.insert(listener);
  if (active_) return;
  active_ = true;
  ++generation_;
  startup_ = WallNow();
  Tick(generation_);
  if (installed_ && !healthy_written_) {
    CefPostDelayedTask(TID_UI, base::BindOnce([](int gen) {
                         UpdateClient& c = UpdateClient::Get();
                         if (c.active_ && gen == c.generation_) c.MarkHealthy();
                       }, generation_),
                       health_delay_ms_);
  }
#if VEYRA_UPDATE_TEST_HOOKS
  CefRefPtr<CefCommandLine> cl = CefCommandLine::GetGlobalCommandLine();
  if (test_hooks_) {
    // End a test run cleanly after N seconds (session saved, as on Exit).
    if (const int64_t s = SwitchSeconds(cl, "veyra-update-test-exit-after")) {
      CefPostDelayedTask(TID_UI, base::BindOnce([]() {
                           LOG(WARNING) << "update: test exit";
                           VeyraWindow::CloseAll();
                         }),
                         s * 1000);
    }
  }
#endif
}

void UpdateClient::RemoveListener(Listener* listener) {
  CEF_REQUIRE_UI_THREAD();
  listeners_.erase(listener);
  if (listeners_.empty() && active_) Stop();
}

void UpdateClient::Stop() {
  active_ = false;
  ++generation_;  // Pending timers and fetch results become no-ops.
  if (fetch_) {
    fetch_->Cancel();
    fetch_ = nullptr;
  }
  if (part_file_) {
    std::fclose(part_file_);
    part_file_ = nullptr;
    std::error_code ec;
    fs::remove(veyra::PathFromUtf8(part_path_), ec);
  }
  if (phase_ == Phase::kChecking || phase_ == Phase::kDownloading) {
    phase_ = ready_ ? Phase::kReady : Phase::kIdle;
  }
  // Every profile shut down normally: this version starts and exits fine.
  MarkHealthy();
}

void UpdateClient::Tick(int generation) {
  if (!active_ || generation != generation_) return;
  int64_t delay = kMaxTimerDelay;
  if (Off() == update::OffReason::kNone && phase_ != Phase::kChecking &&
      phase_ != Phase::kDownloading && phase_ != Phase::kVerifying) {
    const int64_t next = update::NextCheckDelay(state_, schedule_, WallNow(), startup_);
    if (next == 0) {
      StartCheck();
    } else if (next > 0) {
      delay = std::min(delay, next);
    }
  }
  CefPostDelayedTask(TID_UI, base::BindOnce([](int gen) { UpdateClient::Get().Tick(gen); },
                                            generation),
                     delay);
}

bool UpdateClient::CheckNow(std::string* why) {
  CEF_REQUIRE_UI_THREAD();
  if (!initialized_) Init();
  const update::OffReason off = Off();
  if (off != update::OffReason::kNone) {
    *why = update::OffMessage(off);
    return false;
  }
  if (phase_ == Phase::kChecking || phase_ == Phase::kDownloading ||
      phase_ == Phase::kVerifying) {
    *why = "An update check is already running";
    return false;
  }
  StartCheck();
  return true;
}

void UpdateClient::StartCheck() {
  const std::string feed = feed_override_.empty() ? state_.feed_url : feed_override_;
  const std::string url =
      update::ManifestUrl(feed, kPlatform, state_.channel);
  phase_ = Phase::kChecking;
  state_.last_attempt = WallNow();
  LOG(WARNING) << "update: checking " << url;
  fetch_ = new Fetch(Fetch::Kind::kManifest, generation_,
                     static_cast<int64_t>(update::kMaxManifestBytes));
  fetch_->Start(url);
  Notify();
}

void UpdateClient::OnManifest(int status, const std::string& body, const std::string& error) {
  fetch_ = nullptr;
  if (!error.empty()) {
    Fail(error);
    return;
  }
  const update::ManifestResult r =
      update::VerifyManifest(body, keys_, kPlatform, state_.channel);
  if (!r.manifest) {
    LOG(ERROR) << "update: manifest rejected: " << r.error;
    Fail(r.error);
    return;
  }
  const update::Manifest& m = *r.manifest;
  const auto running = update::ParseVersion(running_version_);
  const update::Offer offer = update::EvaluateOffer(
      m.version, running.value_or(update::Version{}), skipped_, ready_ ? ready_->version : "");
  LOG(WARNING) << "update: feed offers " << m.version.ToString() << " ("
               << update::ChannelName(m.channel) << (m.critical ? ", critical" : "") << ")";
  switch (offer) {
    case update::Offer::kUpToDate:
      available_.reset();
      Succeed();
      return;
    case update::Offer::kSkipped:
      LOG(WARNING) << "update: " << m.version.ToString() << " was rolled back before; skipped";
      available_.reset();
      Succeed();
      return;
    case update::Offer::kAlreadyStaged:
      Succeed();
      return;
    case update::Offer::kInstall:
      break;
  }
  available_ = Release{m.version.ToString(), m.critical, m.notes, m.published};
  signed_manifest_ = body;
  StartDownload(m);
}

void UpdateClient::StartDownload(const update::Manifest& m) {
  std::error_code ec;
  const fs::path staging = veyra::PathFromUtf8(install_root_) / update::kStagingDir;
  fs::create_directories(staging, ec);
  part_path_ = Utf8Path(staging / (m.package.file + ".part"));
  part_file_ = update::OpenFileUtf8(part_path_, "wb");
  if (!part_file_) {
    Fail("cannot write the download folder");
    return;
  }
  downloading_ = m;
  hash_.Reset();
  received_ = 0;
  phase_ = Phase::kDownloading;
  const std::string feed = feed_override_.empty() ? state_.feed_url : feed_override_;
  const std::string url = update::PackageUrl(
      update::ManifestUrl(feed, kPlatform, state_.channel), m.package.file);
  LOG(WARNING) << "update: downloading " << m.version.ToString() << " (" << m.package.size
               << " bytes)";
  fetch_ = new Fetch(Fetch::Kind::kPackage, generation_, m.package.size);
  fetch_->Start(url);
  Notify();
}

void UpdateClient::OnDownloadData(const void* data, size_t size, int64_t total) {
  if (!part_file_) return;
  hash_.Update(data, size);
  received_ += static_cast<int64_t>(size);
  if (std::fwrite(data, 1, size, part_file_) != size) {
    std::fclose(part_file_);
    part_file_ = nullptr;  // Reported in OnDownloadDone.
  }
  const int64_t now = WallNow();
  if (now - last_progress_notify_ >= kProgressInterval) {
    last_progress_notify_ = now;
    Notify(/*progress_only=*/true);
  }
}

void UpdateClient::OnDownloadDone(int status, const std::string& error) {
  fetch_ = nullptr;
  const bool written = part_file_ != nullptr && std::fclose(part_file_) == 0;
  part_file_ = nullptr;
  std::error_code ec;
  const update::Manifest m = *downloading_;
  auto discard = [&](const std::string& why) {
    fs::remove(veyra::PathFromUtf8(part_path_), ec);
    LOG(ERROR) << "update: package rejected: " << why;
    Fail(why);
  };
  if (!error.empty()) return discard(error);
  if (!written) return discard("cannot write the downloaded package");
  // UPD-002: size, hash and signature must all match what the signed
  // manifest promised; anything else is thrown away.
  if (received_ != m.package.size) return discard("package size does not match the manifest");
  if (update::ToHex(hash_.Final()) != m.package.sha256) {
    return discard("package hash does not match the manifest");
  }
  if (!update::VerifyPackageSignature(keys_, m.platform, m.version.ToString(), m.package.size,
                                      m.package.sha256, m.package.signature)) {
    return discard("package signature is invalid");
  }
  phase_ = Phase::kVerifying;
  Notify();
  // Unpack on a file thread; the result comes back to the UI thread.
  const std::string root = install_root_;
  const std::string zip = part_path_;
  const std::string version = m.version.ToString();
  const std::string manifest = signed_manifest_;
  const int generation = generation_;
  CefPostTask(TID_FILE_BACKGROUND, base::BindOnce(
      [](std::string root, std::string zip, std::string version, std::string manifest,
         int generation) {
        std::error_code ec;
        const fs::path app = veyra::PathFromUtf8(root) / update::kAppDir;
        const fs::path dest = app / version;
        fs::path partial = dest;
        partial += ".partial";
        std::string error;
        if (!update::IsCompleteVersionDir(Utf8Path(dest), version)) {
          fs::remove_all(partial, ec);
          fs::remove_all(dest, ec);
          const update::UnpackResult r = update::UnpackPackage(zip, Utf8Path(partial));
          if (!r.ok) {
            error = "cannot unpack the update: " + r.error;
          } else if (!update::WriteCompleteMarker(Utf8Path(partial), version)) {
            error = "cannot finish unpacking the update";
          } else {
            platform::GrantSandboxReadAccess(Utf8Path(partial));
            fs::rename(partial, dest, ec);
            if (ec) error = "cannot finish unpacking the update: " + ec.message();
          }
          if (!error.empty()) fs::remove_all(partial, ec);
        }
        // The staged manifest (notes, critical flag) survives a restart of
        // this version; the pending file is written last: it is what makes
        // the launcher switch.
        if (error.empty() &&
            (!update::WriteFileAtomically(Utf8Path(veyra::PathFromUtf8(root) / update::kStagingDir /
                                                   kStagedManifest),
                                          manifest) ||
             !update::WriteFileAtomically(Utf8Path(veyra::PathFromUtf8(root) / update::kPendingFile),
                                          update::SerializePending(version)))) {
          error = "cannot mark the update as ready";
        }
        fs::remove(veyra::PathFromUtf8(zip), ec);
        CefPostTask(TID_UI, base::BindOnce(
                                [](int generation, bool ok, std::string error) {
                                  UpdateClient& c = UpdateClient::Get();
                                  if (generation != c.generation_) return;
                                  c.OnUnpacked(ok, error);
                                },
                                generation, error.empty(), error));
      },
      root, zip, version, manifest, generation));
}

void UpdateClient::OnUnpacked(bool ok, const std::string& error) {
  if (!ok) {
    LOG(ERROR) << "update: " << error;
    Fail(error);
    return;
  }
  ready_ = available_;
  available_.reset();
  downloading_.reset();
  LOG(WARNING) << "update: staged " << ready_->version << "; applies on restart";
  Succeed();
#if VEYRA_UPDATE_TEST_HOOKS
  if (test_hooks_ && CefCommandLine::GetGlobalCommandLine()->HasSwitch("veyra-update-test-restart")) {
    std::string why;
    if (!Restart(&why)) LOG(ERROR) << "update: test restart failed: " << why;
  }
#endif
}

void UpdateClient::Succeed() {
  state_.last_check = WallNow();
  state_.failures = 0;
  state_.last_error.clear();
  phase_ = ready_ ? Phase::kReady : Phase::kIdle;
  Save();
  Notify();
}

void UpdateClient::Fail(const std::string& error) {
  // Quiet failure (UPD-005): status only, retried with backoff.
  ++state_.failures;
  state_.last_error = error;
  downloading_.reset();
  phase_ = ready_ ? Phase::kReady : Phase::kError;
  LOG(WARNING) << "update: check failed (" << state_.failures << " in a row): " << error;
  Save();
  Notify();
}

void UpdateClient::LoadStaged() {
  std::string pending;
  if (!update::ReadSmallFile(Utf8Path(veyra::PathFromUtf8(install_root_) / update::kPendingFile), &pending,
                             1024)) {
    return;
  }
  const auto version = update::ParsePending(pending);
  const auto running = update::ParseVersion(running_version_);
  const auto staged = version ? update::ParseVersion(*version) : std::nullopt;
  if (!staged || !running || !(*staged > *running)) return;
  std::string manifest;
  update::ReadSmallFile(Utf8Path(veyra::PathFromUtf8(install_root_) / update::kStagingDir / kStagedManifest),
                        &manifest, update::kMaxManifestBytes);
  Release r;
  r.version = *version;
  for (update::Channel c : {update::Channel::kStable, update::Channel::kDev}) {
    const update::ManifestResult m =
        update::VerifyManifest(manifest, keys_, kPlatform, c);
    if (m.manifest && m.manifest->version.ToString() == *version) {
      r.critical = m.manifest->critical;
      r.notes = m.manifest->notes;
      r.published = m.manifest->published;
    }
  }
  ready_ = r;
  phase_ = Phase::kReady;
}

void UpdateClient::MarkHealthy() {
  if (!installed_ || healthy_written_) return;
  healthy_written_ = true;
  std::error_code ec;
  const fs::path dir = veyra::PathFromUtf8(install_root_) / update::kHealthDir;
  fs::create_directories(dir, ec);
  if (update::WriteFileAtomically(Utf8Path(dir / running_version_), "ok\n")) {
    LOG(WARNING) << "update: " << running_version_ << " marked healthy";
  }
}

bool UpdateClient::Restart(std::string* why) {
  CEF_REQUIRE_UI_THREAD();
  if (!ready_ || !installed_) {
    *why = "No update is ready";
    return false;
  }
  // Windows: the launcher waits for this process to exit, applies the update
  // and starts the new version with the same user data directory. macOS:
  // the updater helper does the same with the whole Veyra.app
  // (mac_install.h) and watches the new version until it reports healthy.
  CefRefPtr<CefCommandLine> cl = CefCommandLine::GetGlobalCommandLine();
  const std::string pid = std::to_string(platform::CurrentProcessId());
#if defined(__APPLE__)
  std::vector<std::string> args{"--apply",
                                "--relaunch",
                                "--pid=" + pid,
                                "--bundle=" + bundle_,
                                "--updates=" + install_root_,
                                "--running-version=" + running_version_,
                                "--health-timeout=" +
                                    std::to_string(health_delay_ms_ / 1000 + 120),
                                "--"};
  const std::string launcher = update::mac::HelperExecutable(bundle_);
#else
  std::vector<std::string> args{"--veyra-relaunch-after=" + pid};
  const std::string launcher = Utf8Path(veyra::PathFromUtf8(install_root_) / "veyra.exe");
#endif
  CefCommandLine::SwitchMap switches;
  cl->GetSwitches(switches);
  for (const auto& [name_cef, value_cef] : switches) {
    const std::string name = name_cef.ToString();
    bool keep = name == "veyra-user-data-dir";
#if VEYRA_UPDATE_TEST_HOOKS
    keep = keep || (test_hooks_ && (name.rfind("veyra-update-", 0) == 0 ||
                                    name == "veyra-launcher-quiet"));
    if (name == "veyra-update-test-restart") keep = false;
#endif
#if VEYRA_TEST_HOOKS && defined(__APPLE__)
    // A relaunched test copy keeps its test keystore (never the login keychain).
    keep = keep || name == "veyra-test-file-keystore" ||
           name == "use-mock-keychain";  // veyra-allow-forbidden-switch: test builds only, forwarded to the relaunched test copy
#endif
    if (!keep) continue;
    const std::string value = value_cef.ToString();
    args.push_back("--" + name + (value.empty() ? "" : "=" + value));
  }
  if (!platform::LaunchDetached(launcher, args, install_root_)) {
#if defined(__APPLE__)
    *why = "Cannot start the Veyra updater";
#else
    *why = "Cannot start the Veyra launcher";
#endif
    return false;
  }
  LOG(WARNING) << "update: restarting into " << ready_->version;
  // Close every window through the normal path (unload handlers, session
  // saved), exactly as the main menu's Exit does.
  CefPostTask(TID_UI, base::BindOnce(&VeyraWindow::CloseAll));
  return true;
}

std::string UpdateClient::FeedUrl() {
  CEF_REQUIRE_UI_THREAD();
  if (!initialized_) Init();
  return feed_override_.empty() ? state_.feed_url : feed_override_;
}

bool UpdateClient::AutoCheck() {
  CEF_REQUIRE_UI_THREAD();
  if (!initialized_) Init();
  return state_.auto_check;
}

bool UpdateClient::SetFeedUrl(const std::string& url, std::string* why) {
  if (!initialized_) Init();
  if (!feed_override_.empty()) {
    *why = "The update server is set on the command line";
    return false;
  }
  if (!update::IsValidFeedUrl(url)) {
    *why = "Enter an http:// or https:// address without user name, query or fragment";
    return false;
  }
  if (url == state_.feed_url) return true;
  state_.feed_url = url;
  state_.failures = 0;
  state_.last_error.clear();
  state_.last_attempt = 0;  // A new server is checked after the usual short delay.
  available_.reset();
  if (phase_ == Phase::kError) phase_ = Phase::kIdle;
  Save();
  Notify();
  return true;
}

void UpdateClient::SetChannel(update::Channel channel) {
  if (!initialized_) Init();
  if (channel == state_.channel) return;
  state_.channel = channel;
  state_.last_attempt = 0;
  state_.failures = 0;
  available_.reset();
  Save();
  Notify();
}

void UpdateClient::SetAutoCheck(bool enabled) {
  if (!initialized_) Init();
  if (enabled == state_.auto_check) return;
  state_.auto_check = enabled;
  Save();
  Notify();
}

void UpdateClient::Save() {
  if (state_path_.empty()) return;
  if (!update::WriteFileAtomically(state_path_, update::SerializeClientState(state_))) {
    LOG(ERROR) << "update: cannot save update.state";  // No path (REL-007).
  }
}

void UpdateClient::Notify(bool progress_only) {
  (void)progress_only;
  CefRefPtr<CefDictionaryValue> status = Status();
  // Copy: a listener may go away while we iterate.
  const std::vector<Listener*> listeners(listeners_.begin(), listeners_.end());
  for (Listener* l : listeners) l->OnUpdateStatusChanged(status->Copy(false));
}

CefRefPtr<CefDictionaryValue> UpdateClient::Status() const {
  CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
  const update::OffReason off = Off();
  std::string state;
  std::string message;
  if (off != update::OffReason::kNone && !ready_) {
    state = "off";
    message = update::OffMessage(off);
  } else {
    switch (phase_) {
      case Phase::kIdle:
        state = "idle";
        message = state_.last_check > 0 ? "Veyra is up to date" : "Not checked yet";
        break;
      case Phase::kChecking:
        state = "checking";
        message = "Checking for updates";
        break;
      case Phase::kDownloading:
        state = "downloading";
        message = "Downloading version " + (available_ ? available_->version : std::string());
        break;
      case Phase::kVerifying:
        state = "verifying";
        message = "Verifying and preparing the update";
        break;
      case Phase::kReady:
        state = "ready";
        message = "Version " + ready_->version + " is ready: restart Veyra to update";
        break;
      case Phase::kError:
        state = "error";
        message = "The last update check failed; Veyra will try again later";
        break;
    }
  }
  d->SetString("state", state);
  d->SetString("off", std::string(update::OffReasonName(off)));
  d->SetString("message", message);
  d->SetString("version", running_version_);
  d->SetString("channel", std::string(update::ChannelName(state_.channel)));
  d->SetString("feedUrl", feed_override_.empty() ? state_.feed_url : feed_override_);
  d->SetBool("feedLocked", !feed_override_.empty());
  d->SetBool("autoCheck", state_.auto_check);
  d->SetDouble("lastCheck", static_cast<double>(state_.last_check));
  d->SetString("error", state_.last_error);
  double progress = 0;
  if (phase_ == Phase::kDownloading && downloading_ && downloading_->package.size > 0) {
    progress = std::min(1.0, static_cast<double>(received_) /
                                 static_cast<double>(downloading_->package.size));
  }
  d->SetDouble("progress", progress);
  auto release = [](const std::optional<Release>& r) {
    CefRefPtr<CefValue> v = CefValue::Create();
    if (!r) {
      v->SetNull();
      return v;
    }
    CefRefPtr<CefDictionaryValue> o = CefDictionaryValue::Create();
    o->SetString("version", r->version);
    o->SetBool("critical", r->critical);
    o->SetString("notes", r->notes);
    o->SetString("published", r->published);
    v->SetDictionary(o);
    return v;
  };
  d->SetValue("available", release(available_));
  d->SetValue("ready", release(ready_));
  d->SetBool("installed", installed_);
  return d;
}

}  // namespace veyra
