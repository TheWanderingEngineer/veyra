// Process-wide update client (UPD-001, UPD-002, UPD-005, UPD-006, ARC-007;
// ADR-0004, docs/bridge/update.md). One instance serves every profile: each
// profile's `update` feature registers as a listener and forwards
// update.changed to its windows.
//
// What it does, only when running from an installed layout with a signing
// key and a configured feed (otherwise: nothing, no network at all). macOS
// (since 0.2.3, app/services/update/mac_install.h): the same steps with
// <feed>/macos-arm64/, the work folder <user data root>/Updates instead of
// the install root, and the updater helper inside Veyra.app instead of the
// launcher; the bundle must sit in /Applications or ~/Applications.
//   - checks <feed>/windows-x64/<channel>.json a few minutes after start and
//     every 6 h (quiet failure, backoff), through Chromium's network stack
//     (CefURLRequest, global context, no cookies or stored credentials, no
//     HTTP cache, redirects refused);
//   - verifies the manifest signature (Ed25519) before parsing it, downloads
//     a newer package into <install root>\update\, checks size, SHA-256 and
//     the package signature, unpacks it into app\<version>\ on a file thread
//     and writes <install root>\pending: the launcher applies it at the next
//     start ("Restart to update" relaunches through the launcher);
//   - marks the running version healthy after 30 s of uptime or a clean exit
//     (<install root>\health\<version>), which ends the launcher's crash-loop
//     probation (UPD-004);
//   - holds the install's instance mutex so the launcher never switches
//     versions under a running browser.
// Settings and status live in <user data root>/Veyra/update.state.
// UI thread only.

#pragma once

#include <cstdint>
#include <cstdio>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "app/services/update/crypto.h"
#include "app/services/update/manifest.h"
#include "app/services/update/sha256.h"
#include "app/services/update/update_policy.h"
#include "include/cef_values.h"

namespace veyra {

class UpdateClient {
 public:
  class Listener {
   public:
    virtual ~Listener() = default;
    virtual void OnUpdateStatusChanged(CefRefPtr<CefDictionaryValue> status) = 0;
  };

  static UpdateClient& Get();

  // First call reads the configuration and starts timers (idempotent).
  void AddListener(Listener* listener);
  // The last listener leaving means every profile shut down (app quit):
  // in-flight requests are cancelled and the clean exit counts as healthy.
  void RemoveListener(Listener* listener);

  CefRefPtr<CefDictionaryValue> Status() const;
  // Each returns false with a user-visible reason in |why| when refused.
  bool CheckNow(std::string* why);
  bool Restart(std::string* why);
  bool SetFeedUrl(const std::string& url, std::string* why);
  void SetChannel(update::Channel channel);
  void SetAutoCheck(bool enabled);
  // The feed URL in use ("" = none): --veyra-update-feed or the saved one. The new tab page's live backgrounds
  // are downloaded from the same server (app/features/newtab/live_backgrounds.h).
  std::string FeedUrl();
  // "Check for updates automatically" (Settings → Updates). The certificate data
  // fetcher (app/features/certdata) follows it too.
  bool AutoCheck();

 private:
  enum class Phase { kIdle, kChecking, kDownloading, kVerifying, kReady, kError };
  class Fetch;
  struct Release {
    std::string version;
    bool critical = false;
    std::string notes;
    std::string published;
  };

  UpdateClient() = default;
  void Init();
  void Stop();
  update::OffReason Off() const;
  void Tick(int generation);
  void StartCheck();
  void OnManifest(int status, const std::string& body, const std::string& error);
  void StartDownload(const update::Manifest& manifest);
  void OnDownloadData(const void* data, size_t size, int64_t total);
  void OnDownloadDone(int status, const std::string& error);
  void OnUnpacked(bool ok, const std::string& error);
  void Fail(const std::string& error);
  void Succeed();
  void LoadStaged();
  void MarkHealthy();
  void Save();
  void Notify(bool progress_only = false);
  int64_t Now() const;

  bool initialized_ = false;
  bool active_ = false;  // Timers running (between first listener and quit).
  int generation_ = 0;
  std::set<Listener*> listeners_;

  // Configuration.
  bool supported_ = false;
  bool installed_ = false;
  bool test_hooks_ = false;
  std::string install_root_;  // Windows: the install root; macOS: <user data root>/Updates.
  std::string bundle_;        // macOS: the running Veyra.app.
  // Why this copy cannot update itself when !installed_ (macOS may say more
  // than "not installed": translocated, folder not writable).
  update::OffReason location_ = update::OffReason::kNotInstalled;
  std::string state_path_;
  std::string running_version_;
  std::vector<update::PublicKey> keys_;
  std::string feed_override_;  // --veyra-update-feed (read-only in settings)
  update::Schedule schedule_;
  int64_t health_delay_ms_ = 30 * 1000;
  int64_t startup_ = 0;
  std::vector<std::string> skipped_;

  // State.
  update::ClientState state_;
  Phase phase_ = Phase::kIdle;
  std::optional<Release> available_;
  std::optional<Release> ready_;
  std::optional<update::Manifest> downloading_;
  std::string signed_manifest_;  // Bytes of the manifest being installed.
  CefRefPtr<Fetch> fetch_;
  std::string part_path_;
  FILE* part_file_ = nullptr;
  update::Sha256 hash_;
  int64_t received_ = 0;
  int64_t last_progress_notify_ = 0;
  bool healthy_written_ = false;
};

}  // namespace veyra
