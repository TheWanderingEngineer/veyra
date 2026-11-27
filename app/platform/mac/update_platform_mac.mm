// macOS platform pieces of the updater (UPD-001, UPD-003, UPD-004; ADR-0004,
// app/services/update/mac_install.h): where the running bundle lives and
// whether it may replace itself, detached process start for the updater
// helper (Contents/MacOS/veyra-updater), and the hand-off at start when an
// update waits. No named mutex or sandbox ACLs: the helper waits for every
// process of the bundle to exit instead.

#include "app/platform/update_platform.h"

#include <errno.h>
#include <fcntl.h>
#include <mach-o/dyld.h>
#include <pwd.h>
#include <signal.h>
#include <spawn.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mount.h>
#include <unistd.h>

#include <vector>

#include "app/platform/shell_integration.h"
#include "app/services/update/mac_fs_posix.h"
#include "app/services/update/mac_install.h"
#include "veyra_build_config.h"

extern char** environ;

namespace veyra::platform {
namespace {

std::string HomeDir() {
  if (const char* home = getenv("HOME"); home && *home == '/') return home;
  if (const passwd* pw = getpwuid(getuid()); pw && pw->pw_dir) return pw->pw_dir;
  return {};
}

std::string ParentOf(const std::string& path) {
  const size_t slash = path.rfind('/');
  return slash == std::string::npos || slash == 0 ? std::string("/") : path.substr(0, slash);
}

}  // namespace

bool UpdaterSupported() { return true; }

std::string ExecutablePath() {
  uint32_t size = 0;
  _NSGetExecutablePath(nullptr, &size);
  std::vector<char> buf(size + 1, '\0');
  if (_NSGetExecutablePath(buf.data(), &size) != 0) return {};
  // Resolve "..", links: the bundle path is compared and shown.
  char real[PATH_MAX] = {};
  if (realpath(buf.data(), real)) return std::string(real);
  return std::string(buf.data());
}

int CurrentProcessId() { return static_cast<int>(getpid()); }

bool LaunchDetached(const std::string& exe, const std::vector<std::string>& args,
                    const std::string& working_dir) {
  // Own session (survives Veyra's exit), no inherited descriptors (stdio from
  // /dev/null), default signal handling and an empty signal mask.
  posix_spawnattr_t attr;
  if (posix_spawnattr_init(&attr) != 0) return false;
  sigset_t none;
  sigemptyset(&none);
  sigset_t all;
  sigfillset(&all);
  posix_spawnattr_setsigmask(&attr, &none);
  posix_spawnattr_setsigdefault(&attr, &all);
  posix_spawnattr_setflags(&attr, POSIX_SPAWN_SETSID | POSIX_SPAWN_CLOEXEC_DEFAULT |
                                      POSIX_SPAWN_SETSIGMASK | POSIX_SPAWN_SETSIGDEF);
  posix_spawn_file_actions_t actions;
  posix_spawn_file_actions_init(&actions);
  posix_spawn_file_actions_addopen(&actions, 0, "/dev/null", O_RDONLY, 0);
  posix_spawn_file_actions_addopen(&actions, 1, "/dev/null", O_WRONLY, 0);
  posix_spawn_file_actions_addopen(&actions, 2, "/dev/null", O_WRONLY, 0);
  (void)working_dir;  // The helper changes to "/" itself.
  std::vector<char*> argv;
  argv.push_back(const_cast<char*>(exe.c_str()));
  for (const std::string& a : args) argv.push_back(const_cast<char*>(a.c_str()));
  argv.push_back(nullptr);
  pid_t pid = 0;
  const int rc = posix_spawn(&pid, exe.c_str(), &actions, &attr, argv.data(), environ);
  posix_spawn_file_actions_destroy(&actions);
  posix_spawnattr_destroy(&attr);
  return rc == 0;
}

void HoldNamedMutex(const std::string&) {}

bool IsNamedMutexHeld(const std::string&) { return false; }

bool GrantSandboxReadAccess(const std::string&) { return true; }

update::OffReason MacBundleLocation(const std::string& bundle, bool any_folder) {
  update::mac::LocationFacts f;
  f.bundle = bundle;
  f.home = HomeDir();
  f.any_folder = any_folder;
  if (!bundle.empty()) {
    struct statfs fs;
    f.read_only_volume = statfs(bundle.c_str(), &fs) == 0 && (fs.f_flags & MNT_RDONLY) != 0;
    f.parent_writable = access(ParentOf(bundle).c_str(), W_OK) == 0;
    f.bundle_writable = access(bundle.c_str(), W_OK) == 0;
  }
  return update::mac::ClassifyLocation(f);
}

bool MacHandOffToUpdater(int argc, char* argv[], const std::string& user_data_root,
                         bool any_folder) {
  const std::string relaunched = std::string("--") + update::mac::kRelaunchedSwitch;
  std::vector<std::string> forward;
  for (int i = 1; i < argc; ++i) {
    const std::string a = argv[i];
    if (a == relaunched) return false;  // Just started by the helper: never hand off again.
    if (a.rfind("-psn_", 0) == 0) continue;  // LaunchServices' process serial number.
    forward.push_back(a);
  }
  if (user_data_root.empty() || user_data_root.front() != '/') return false;
  const std::string exe = ExecutablePath();
  const std::string bundle = update::mac::BundleFromExecutable(exe);
  if (bundle.empty() || MacBundleLocation(bundle, any_folder) != update::OffReason::kNone) {
    return false;
  }
  // Another Veyra on this root gets our arguments (single instance) and must
  // not see its bundle replaced under it.
  if (IsUserDataRootInUse(user_data_root)) return false;
  update::mac::PosixFileSystem fs;
  const update::mac::Layout layout{bundle, user_data_root + "/" + update::mac::kUpdatesDir};
  const std::string running =
      update::RunningVersion(VEYRA_VERSION, exe, VEYRA_UPDATE_TEST_HOOKS != 0);
  if (!update::mac::UpdateWaiting(fs, layout, running)) return false;
  std::vector<std::string> args{"--apply",
                                "--relaunch",
                                "--pid=" + std::to_string(getpid()),
                                "--bundle=" + bundle,
                                "--updates=" + layout.updates,
                                "--running-version=" + running,
                                "--"};
  args.insert(args.end(), forward.begin(), forward.end());
  return LaunchDetached(update::mac::HelperExecutable(bundle), args, "/");
}

}  // namespace veyra::platform
