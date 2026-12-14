// Universal clipboard (SYNC-019; docs/bridge/clipshare.md): the one process-wide service. It watches the system
// clipboard while at least one profile's "clipboard_<sync id>" collection runs (clip_platform.h), hands copies made
// in Veyra (and, with the profile's "Also share copies from other apps" on, copies from other apps) to that
// profile's collection, and puts the newest item another device copied onto the system clipboard unless something
// newer was copied here (clip_rules.h DecideShare / DecideApply). A copy the clipboard command warning rates
// dangerous (SAFE-004, app/features/clipguard/core/command_check.h) is never shared. The system clipboard watch is
// shared with the clipboard command warning (clip_platform.h AddWatcher).
//
// Which profile: a copy goes to the collection of the profile whose window was active last (never from a private
// window). Items arrive from every profile's collection; there is one system clipboard, so the newest wins.
// Images are decoded and re-encoded on a file thread (CefImage), at most kMaxImageBytes.
//
// Test builds: --veyra-clipboard-test replaces the system clipboard with an in-memory one per instance (two test
// instances on one machine would otherwise share the real clipboard), driven by clipshare.testCopy /
// clipshare.testRead; --veyra-clipboard-lifetime-test=<ms> shortens the item lifetime (expiry e2e).
//
// UI thread only.

#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "app/features/clipshare/clip_platform.h"
#include "app/features/clipshare/core/clip_rules.h"
#include "app/features/clipshare/core/clip_sync_access.h"
#include "veyra_build_config.h"  // VEYRA_TEST_HOOKS

namespace veyra {
class FeatureHost;
}

namespace veyra::clipshare {

inline constexpr char kOtherAppsPref[] = "clipshare.otherApps";
inline constexpr char kHintShownPref[] = "clipshare.hintShown";

// What clipshare.status reports (e2e checks and the Settings row).
struct ServiceStatus {
  bool watching = false;
  bool syncing = false;  // the asking profile's collection runs
  std::string last_share;  // ShareDecisionName of the last local change ("" none)
  std::string last_apply;  // ApplyDecisionName of the last remote item
  int shared = 0;
  int applied = 0;
  std::string last_from;  // FromLabel of the last applied item
  int64_t last_applied_ms = 0;
  int64_t last_shared_ms = 0;
};

class ClipShareService : public ClipSyncAccess {
 public:
  static ClipShareService& Get();

  // The clipshare feature of a profile (|data_dir| = FeatureHost::DataDir()).
  void AddProfile(const std::string& data_dir, const std::string& profile_dir, FeatureHost* host);
  void RemoveProfile(const std::string& data_dir);
  ServiceStatus Status(const std::string& profile_dir) const;

  // ClipSyncAccess
  void CollectionStarted(const std::string& profile_dir, std::function<void(ClipItem)> publish) override;
  void CollectionStopped(const std::string& profile_dir) override;
  void RemoteItem(const std::string& profile_dir, const ClipItem& item) override;

#if VEYRA_TEST_HOOKS
  bool fake() const { return fake_ != nullptr; }
  // A simulated copy into the in-memory clipboard. |source|: "veyra" | "other" | "concealed"; |private_window| and
  // |excluded| simulate a copy in a private window / by the password manager. False without the fake clipboard.
  bool TestCopy(const std::string& source, const std::string& text, const std::vector<uint8_t>& png,
                bool private_window, bool excluded);
  // The in-memory clipboard: text, png, sequence number, number of writes by this service.
  struct FakeView {
    std::string text;
    std::vector<uint8_t> png;
    uint64_t seq = 0;
    int writes = 0;
  };
  FakeView TestRead() const;
#endif

 private:
  ClipShareService();
  ~ClipShareService() override;

  struct Profile {
    std::string profile_dir;
    FeatureHost* host = nullptr;
    std::function<void(ClipItem)> publish;  // set while the collection runs
  };
  Profile* FindByDir(const std::string& profile_dir);
  Profile* FindByDataDir(const std::string& data_dir);
  void UpdateWatching();
  void OnChange(const platform::Change& change, bool force_private = false, bool excluded = false);
  void Share(Profile& p, const platform::Content& content);
  void Publish(const std::string& profile_dir, ClipItem item);
  void Apply(const std::string& profile_dir, const ClipItem& item, std::vector<uint8_t> png);
  void ShowHint(const std::string& profile_dir, const ClipItem& item);

  // The clipboard backend: the system clipboard, or the in-memory one of test builds.
  void BackendStart();
  void BackendStop();
  platform::Content BackendRead();
  uint64_t BackendWriteText(const std::string& text);
  uint64_t BackendWriteImage(const std::vector<uint8_t>& png);

  std::map<std::string, Profile> profiles_;  // by data dir
  bool watching_ = false;
  int watcher_id_ = 0;  // platform::AddWatcher, while watching_ (not with the in-memory test clipboard)
  ApplyState apply_;
  std::string last_shared_text_;
  int64_t last_shared_text_ms_ = 0;
  ServiceStatus status_;
  std::shared_ptr<bool> alive_ = std::make_shared<bool>(true);

#if VEYRA_TEST_HOOKS
  struct Fake;
  std::unique_ptr<Fake> fake_;
#endif
};

}  // namespace veyra::clipshare
