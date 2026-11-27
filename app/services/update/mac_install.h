// macOS installs and how they update (UPD-001, UPD-003, UPD-004; ADR-0004
// decision 10 as built). No CEF dependency, portable C++: the decisions and
// the swap run against a FileSystem interface, unit tested on every platform
// with a fake one (tests/unit/update_mac_install_test.cc); the real one is
// mac_fs_posix.h (macOS only).
//
// macOS has no launcher: Veyra.app is replaced as a whole.
//   1. The browser's update client (app/features/update) checks
//      <feed>/macos-arm64/<channel>.json, downloads, verifies (same signed
//      manifest, size, SHA-256 and package signature as Windows) and unpacks
//      the new version into <Updates>/app/<v>/Veyra.app, writes the marker,
//      then <Updates>/pending. Settings and the menu show "Restart to update".
//   2. "Restart to update", or the next start of Veyra while an update waits
//      (main_mac.mm, before CEF starts), starts the helper
//      Veyra.app/Contents/MacOS/veyra-updater and quits.
//   3. The helper (app/platform/mac/updater/) waits until no process runs from
//      the bundle, then ApplyPending: the staged bundle is moved next to the
//      installed one and the two are exchanged in one atomic rename
//      (renamex_np RENAME_SWAP); the old bundle is kept as <Updates>/app/<old>/
//      (N-1, for rollback). It clears quarantine attributes, re-registers the
//      bundle with LaunchServices (only in /Applications or ~/Applications),
//      relaunches Veyra and watches the new version: it must report healthy
//      (<Updates>/health/<v>: 30 s of uptime or a clean quit, as on Windows).
//      After 3 launches that end without that, RollBack exchanges the old
//      bundle back and the version is never installed again (skipped).
//
// <Updates> = <user data root>/Updates (for the owner
// ~/Library/Application Support/Veyra/Updates). One writer per file, like
// the Windows install root:
//   install.state   helper only (InstallState: current, previous, trial,
//                   trial_launches, skipped)
//   pending         browser only: the staged version
//   app/<v>/        Veyra.app + .veyra-complete: staged (browser) or kept
//                   previous version (helper)
//   health/<v>      browser
//   update/         browser download staging (package .part, staged-manifest)
//   updater.log     helper events (local only)
//
// The installed bundle must be where the user can replace it: in
// /Applications or ~/Applications (a build folder never updates), not
// translocated or on a read-only volume (the .dmg), writable
// (ClassifyLocation). Builds are ad-hoc signed: nothing here depends on a
// stable code signature (the Keychain may ask again after an update; a
// Developer ID signature is an owner decision, KNOWN_GAPS).

#pragma once

#include <string>
#include <string_view>
#include <vector>

#include "app/services/update/install_state.h"
#include "app/services/update/update_policy.h"

namespace veyra::update::mac {

inline constexpr char kUpdatesDir[] = "Updates";
inline constexpr char kBundleName[] = "Veyra.app";
inline constexpr char kHelperName[] = "veyra-updater";  // In Veyra.app/Contents/MacOS.
inline constexpr char kLogFile[] = "updater.log";
inline constexpr char kLockFile[] = "updater.lock";
// Added by the helper when it relaunches Veyra: that start never hands off
// to the helper again (no loop, whatever is left on disk).
inline constexpr char kRelaunchedSwitch[] = "veyra-update-relaunched";
// A launch of a trial version that ends without a health report counts as
// failed; this many failed launches roll it back (like kMaxTrialLaunches).
inline constexpr int kMaxFailedLaunches = 3;

// "<x>.app" for an executable "<x>.app/Contents/MacOS/<name>", else "".
std::string BundleFromExecutable(std::string_view exe);
std::string BundleExecutable(std::string_view bundle);  // <bundle>/Contents/MacOS/Veyra
std::string HelperExecutable(std::string_view bundle);  // <bundle>/Contents/MacOS/veyra-updater

// Facts about where the running bundle lives (gathered by the platform layer).
struct LocationFacts {
  std::string bundle;  // Absolute path of the running Veyra.app ("" = not a bundle).
  std::string home;    // The user's home folder.
  bool read_only_volume = false;  // statfs: MNT_RDONLY (a mounted .dmg).
  bool parent_writable = false;   // access(W_OK) on the folder holding the bundle.
  bool bundle_writable = false;   // access(W_OK) on the bundle itself.
  bool any_folder = false;        // Test builds only: any folder counts as installed.
};
// kNone when the bundle may replace itself; kTranslocated (App Translocation
// or a read-only volume), kNotInstalled (not in /Applications or
// ~/Applications, e.g. a build folder), kNotWritable.
OffReason ClassifyLocation(const LocationFacts& facts);

// What the swap needs from the file system. Paths are absolute UTF-8, '/'.
class FileSystem {
 public:
  virtual ~FileSystem() = default;
  virtual bool Exists(const std::string& path) = 0;  // Without following a final link.
  virtual bool ReadFile(const std::string& path, std::string* out) = 0;
  virtual bool WriteFile(const std::string& path, std::string_view content) = 0;  // Atomic.
  virtual bool RemoveFile(const std::string& path) = 0;  // True if gone afterwards.
  virtual bool MakeDirs(const std::string& path) = 0;
  virtual bool RemoveTree(const std::string& path) = 0;  // True if gone afterwards.
  virtual std::vector<std::string> List(const std::string& dir) = 0;  // Names.
  // 0 or an errno value (EXDEV: another volume).
  virtual int Rename(const std::string& from, const std::string& to) = 0;
  // Exchanges two existing paths atomically; 0 or an errno value.
  virtual int Swap(const std::string& a, const std::string& b) = 0;
  // Copies a folder tree (links as links, modes kept); |to| must not exist.
  virtual bool CopyTree(const std::string& from, const std::string& to) = 0;
  // Removes com.apple.quarantine from |path| and everything below it.
  virtual void ClearQuarantine(const std::string& path) = 0;
};

struct Layout {
  std::string bundle;   // The installed Veyra.app.
  std::string updates;  // <user data root>/Updates.

  std::string StatePath() const;
  std::string PendingPath() const;
  std::string VersionDir(std::string_view version) const;     // updates/app/<v>
  std::string VersionBundle(std::string_view version) const;  // updates/app/<v>/Veyra.app
  std::string HealthPath(std::string_view version) const;
  std::string LogPath() const;
  std::string LockPath() const;
  // A hidden name next to the bundle (same volume): <parent>/.<name>.<tag>.
  std::string Beside(std::string_view tag) const;
};

// app/<v> holds a complete Veyra.app of |version| (marker + executable).
bool IsCompleteVersion(FileSystem& fs, const Layout& layout, std::string_view version);

InstallState LoadState(FileSystem& fs, const Layout& layout);
bool SaveState(FileSystem& fs, const Layout& layout, const InstallState& state);

struct Outcome {
  bool ok = false;       // false: |error| says what failed (nothing changed).
  bool changed = false;  // The installed bundle was exchanged.
  std::string version;   // Version now installed when |changed|.
  std::vector<std::string> log;
  std::string error;
};

// Browser, before CEF starts: an update waits to be applied (pending names
// a complete, newer, not rolled back version).
bool UpdateWaiting(FileSystem& fs, const Layout& layout, std::string_view running_version);

// Helper, once no process runs from the bundle: installs the pending
// version in place of the bundle (which runs |running_version|), keeps the
// old one as the previous version and starts its probation. Consumes the
// pending file in every case, so a failure never repeats in a loop.
Outcome ApplyPending(FileSystem& fs, const Layout& layout, std::string_view running_version);

// Helper: the trial version failed; puts the previous version back and
// marks the failed one skipped.
Outcome RollBack(FileSystem& fs, const Layout& layout);

// Helper: the trial version reported healthy. Ends probation and removes
// old version folders (not newer than the installed one) other than the
// previous one and a pending one.
void EndTrial(FileSystem& fs, const Layout& layout, std::vector<std::string>* log);

}  // namespace veyra::update::mac
