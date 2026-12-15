// veyra-updater: the macOS updater helper (UPD-001, UPD-003, UPD-004;
// app/services/update/mac_install.h). A small CEF-free program inside
// Veyra.app/Contents/MacOS, started detached by Veyra ("Restart to update",
// or a start of Veyra while an update waits) right before Veyra quits:
//
//   veyra-updater --apply --bundle=<Veyra.app> --updates=<user data>/Updates
//       --pid=<Veyra's pid> --running-version=<v> [--relaunch]
//       [--health-timeout=<s>] [-- <Veyra's arguments>]
//
//   1. waits until that Veyra exited and no process runs from the bundle any
//      more (its helper processes; the connector's "--mcp-stdio" relays do not
//      count); if one still runs after a minute (another Veyra of the same
//      bundle), it leaves the update for later and, with --relaunch, opens
//      Veyra again as it is;
//   2. ApplyPending: swaps the staged bundle in, keeps the old one;
//   3. re-registers the bundle with LaunchServices (only in /Applications or
//      ~/Applications, so test copies never show up in Launchpad), then
//      relaunches Veyra (open -n -a <bundle> --args <arguments>
//      --veyra-update-relaunched) and watches it: a health report
//      (<Updates>/health/<v>) ends the probation; a launch that ends without
//      one is retried, and after 3 such launches RollBack puts the previous
//      version back (skipped from then on) and starts it.
// Events go to <Updates>/updater.log. Exit code 0 unless the arguments are
// wrong (2) or another helper runs (0, nothing done).

#include <errno.h>
#include <fcntl.h>
#include <libproc.h>
#include <signal.h>
#include <spawn.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/sysctl.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

#include "app/services/update/mac_fs_posix.h"
#include "app/services/update/mac_install.h"
#include "app/services/update/version.h"

extern char** environ;

namespace {

using namespace veyra::update;
using namespace veyra::update::mac;

constexpr int kExitWaitSeconds = 60;     // For Veyra to quit (session saved, windows closed).
constexpr int kBundleIdleSeconds = 30;   // Then for its helper processes.
constexpr int kAppearSeconds = 30;       // For the relaunched Veyra to show up.
constexpr int kDefaultHealthTimeout = 150;  // 30 s health delay + margin.
constexpr long kMaxLogBytes = 256 * 1024;

std::string g_log_path;

void Log(const std::string& line) {
  if (g_log_path.empty()) return;
  struct stat st;
  if (stat(g_log_path.c_str(), &st) == 0 && st.st_size > kMaxLogBytes) {
    rename(g_log_path.c_str(), (g_log_path + ".1").c_str());
  }
  FILE* f = std::fopen(g_log_path.c_str(), "a");
  if (!f) return;
  char stamp[32];
  const time_t now = time(nullptr);
  struct tm tm;
  localtime_r(&now, &tm);
  strftime(stamp, sizeof(stamp), "%Y-%m-%d %H:%M:%S", &tm);
  std::fprintf(f, "%s [%d] %s\n", stamp, static_cast<int>(getpid()), line.c_str());
  std::fclose(f);
}

void LogAll(const std::vector<std::string>& lines) {
  for (const std::string& l : lines) Log(l);
}

void Sleep(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }

bool ProcessAlive(pid_t pid) { return pid > 0 && (kill(pid, 0) == 0 || errno == EPERM); }

// True for the MCP connector's stdio relay, "Veyra --mcp-stdio" (AGT-001,
// app/features/agent/agent_stdio.cc). An MCP client such as the Claude app
// starts it from the bundle and keeps it for as long as it runs, often days.
// It loads nothing from the bundle after its start (no CEF, no window), so
// the bundle may be swapped under it: it keeps its own copy and talks to
// whichever Veyra runs. Seen 2026-12-15: two relays kept the owner's Mac on
// 0.3.6 for two days, and every click on Veyra ended in "still runs".
// False when the arguments cannot be read (then the process counts).
bool IsStdioRelay(pid_t pid) {
  int argmax = 0;
  size_t size = sizeof(argmax);
  int mib_max[2] = {CTL_KERN, KERN_ARGMAX};
  if (sysctl(mib_max, 2, &argmax, &size, nullptr, 0) != 0 || argmax <= 0) return false;
  std::vector<char> buf(static_cast<size_t>(argmax));
  size = buf.size();
  int mib[3] = {CTL_KERN, KERN_PROCARGS2, static_cast<int>(pid)};
  if (sysctl(mib, 3, buf.data(), &size, nullptr, 0) != 0 || size < sizeof(int)) return false;
  int argc = 0;
  std::memcpy(&argc, buf.data(), sizeof(int));
  size_t pos = sizeof(int);
  while (pos < size && buf[pos] != '\0') ++pos;  // The executable path,
  while (pos < size && buf[pos] == '\0') ++pos;  // and its padding.
  for (int i = 0; i < argc && pos < size; ++i) {
    const size_t len = strnlen(&buf[pos], size - pos);
    if (std::string(&buf[pos], len) == "--mcp-stdio") return true;
    pos += len + 1;
  }
  return false;
}

// Processes whose executable is |path| (exact) or inside |prefix|/, the
// connector's stdio relays left out (IsStdioRelay).
std::vector<pid_t> FindProcesses(const std::string& path, const std::string& prefix) {
  std::vector<pid_t> found;
  const int n = proc_listallpids(nullptr, 0);
  if (n <= 0) return found;
  std::vector<pid_t> pids(static_cast<size_t>(n) + 64);
  const int count =
      proc_listallpids(pids.data(), static_cast<int>(pids.size() * sizeof(pid_t)));
  char buf[PROC_PIDPATHINFO_MAXSIZE];
  for (int i = 0; i < count; ++i) {
    if (pids[i] <= 0 || pids[i] == getpid()) continue;
    if (proc_pidpath(pids[i], buf, sizeof(buf)) <= 0) continue;
    const std::string p(buf);
    if (((!path.empty() && p == path) || (!prefix.empty() && p.rfind(prefix + "/", 0) == 0)) &&
        !IsStdioRelay(pids[i])) {
      found.push_back(pids[i]);
    }
  }
  return found;
}

// Runs |exe| with |args| and waits; the exit code, or -1.
int Run(const std::string& exe, const std::vector<std::string>& args) {
  std::vector<char*> argv;
  argv.push_back(const_cast<char*>(exe.c_str()));
  for (const std::string& a : args) argv.push_back(const_cast<char*>(a.c_str()));
  argv.push_back(nullptr);
  posix_spawn_file_actions_t actions;
  posix_spawn_file_actions_init(&actions);
  posix_spawn_file_actions_addopen(&actions, 0, "/dev/null", O_RDONLY, 0);
  posix_spawn_file_actions_addopen(&actions, 1, "/dev/null", O_WRONLY, 0);
  posix_spawn_file_actions_addopen(&actions, 2, "/dev/null", O_WRONLY, 0);
  pid_t pid = 0;
  const int rc = posix_spawn(&pid, exe.c_str(), &actions, nullptr, argv.data(), environ);
  posix_spawn_file_actions_destroy(&actions);
  if (rc != 0) return -1;
  int status = 0;
  while (waitpid(pid, &status, 0) < 0) {
    if (errno != EINTR) return -1;
  }
  return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

bool InApplications(const std::string& bundle) {
  const size_t slash = bundle.rfind('/');
  const std::string parent = slash == std::string::npos ? std::string() : bundle.substr(0, slash);
  const char* home = getenv("HOME");
  auto inside = [&](const std::string& dir) {
    return parent == dir || parent.rfind(dir + "/", 0) == 0;
  };
  return inside("/Applications") || (home && *home == '/' && inside(std::string(home) + "/Applications"));
}

void Register(const std::string& bundle) {
  if (!InApplications(bundle)) return;  // Test copies stay out of LaunchServices.
  static const char kLsregister[] =
      "/System/Library/Frameworks/CoreServices.framework/Frameworks/LaunchServices.framework/"
      "Support/lsregister";
  const int rc = Run(kLsregister, {"-f", "-R", "-trusted", bundle});
  Log("lsregister " + std::string(rc == 0 ? "done" : "failed (" + std::to_string(rc) + ")"));
}

// Starts Veyra from |bundle| through LaunchServices; its pid, or 0.
pid_t Launch(const std::string& bundle, const std::vector<std::string>& veyra_args) {
  const std::string exe = BundleExecutable(bundle);
  // A failed launch before this one may still be on its way out.
  for (int i = 0; i < 40 && !FindProcesses(exe, "").empty(); ++i) Sleep(250);
  const std::vector<pid_t> before = FindProcesses(exe, "");
  std::vector<std::string> args{"-n", "-a", bundle, "--args"};
  args.insert(args.end(), veyra_args.begin(), veyra_args.end());
  args.push_back(std::string("--") + kRelaunchedSwitch);
  const int rc = Run("/usr/bin/open", args);
  if (rc != 0) {
    Log("open failed (" + std::to_string(rc) + ")");
    return 0;
  }
  for (int i = 0; i < kAppearSeconds * 4; ++i) {
    for (pid_t p : FindProcesses(exe, "")) {
      if (std::find(before.begin(), before.end(), p) == before.end()) return p;
    }
    Sleep(250);
  }
  Log("Veyra did not start from " + bundle);
  return 0;
}

enum class Watch { kHealthy, kEnded, kTimedOut };

Watch WatchLaunch(FileSystem& fs, const Layout& l, const std::string& version, pid_t pid,
                  int timeout_s) {
  const auto start = std::chrono::steady_clock::now();
  for (;;) {
    if (fs.Exists(l.HealthPath(version))) return Watch::kHealthy;
    if (pid == 0 || !ProcessAlive(pid)) {
      // A clean quit writes the health mark on the way out.
      Sleep(500);
      return fs.Exists(l.HealthPath(version)) ? Watch::kHealthy : Watch::kEnded;
    }
    if (std::chrono::steady_clock::now() - start > std::chrono::seconds(timeout_s)) {
      return Watch::kTimedOut;
    }
    Sleep(500);
  }
}

std::string Arg(const std::vector<std::string>& args, const std::string& name) {
  const std::string prefix = "--" + name + "=";
  for (const std::string& a : args) {
    if (a == "--") break;
    if (a.rfind(prefix, 0) == 0) return a.substr(prefix.size());
  }
  return {};
}

bool Flag(const std::vector<std::string>& args, const std::string& name) {
  for (const std::string& a : args) {
    if (a == "--") break;
    if (a == "--" + name) return true;
  }
  return false;
}

int Main(const std::vector<std::string>& args) {
  const std::string bundle = Arg(args, "bundle");
  const std::string updates = Arg(args, "updates");
  const std::string running = Arg(args, "running-version");
  const pid_t pid = static_cast<pid_t>(std::atol(Arg(args, "pid").c_str()));
  const bool apply = Flag(args, "apply");
  const bool relaunch = Flag(args, "relaunch");
  int health_timeout = std::atoi(Arg(args, "health-timeout").c_str());
  if (health_timeout <= 0 || health_timeout > 3600) health_timeout = kDefaultHealthTimeout;
  std::vector<std::string> veyra_args;
  for (size_t i = 0; i < args.size(); ++i) {
    if (args[i] == "--") {
      veyra_args.assign(args.begin() + static_cast<long>(i) + 1, args.end());
      break;
    }
  }
  if (!apply || bundle.empty() || bundle.front() != '/' || bundle.size() < 5 ||
      bundle.substr(bundle.size() - 4) != ".app" || updates.empty() || updates.front() != '/' ||
      !IsVersion(running)) {
    std::fprintf(stderr,
                 "usage: veyra-updater --apply --bundle=<Veyra.app> --updates=<dir> --pid=<n> "
                 "--running-version=<v> [--relaunch] [--health-timeout=<s>] [-- <args>]\n");
    return 2;
  }
  if (chdir("/") != 0) return 2;
  PosixFileSystem fs;
  const Layout l{bundle, updates};
  fs.MakeDirs(updates);
  g_log_path = l.LogPath();

  // One helper at a time.
  const int lock = open(l.LockPath().c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0600);
  if (lock < 0 || flock(lock, LOCK_EX | LOCK_NB) != 0) {
    Log("another updater runs; nothing done");
    return 0;
  }
  Log("updater started for " + bundle + " (running " + running + ")");

  // 1. Veyra and its helper processes must be gone.
  for (int i = 0; i < kExitWaitSeconds * 4 && ProcessAlive(pid); ++i) Sleep(250);
  bool idle = !ProcessAlive(pid);
  for (int i = 0; idle && i < kBundleIdleSeconds * 4; ++i) {
    if (FindProcesses("", bundle).empty()) break;
    Sleep(250);
    if (i + 1 == kBundleIdleSeconds * 4) idle = false;
  }
  if (!idle) {
    Log("Veyra still runs from " + bundle + "; update left for its next start");
    // A start of Veyra handed off to us and quit: open it again, unchanged,
    // so the click that started it is not lost (it no longer hands off).
    if (relaunch && !ProcessAlive(pid) && Launch(bundle, veyra_args) != 0) {
      Log("opened Veyra again without the update");
    }
    return 0;
  }

  // 2. Install.
  const Outcome applied = ApplyPending(fs, l, running);
  LogAll(applied.log);
  if (!applied.ok) Log("update failed: " + applied.error);
  if (!applied.changed) {
    if (relaunch) Launch(bundle, veyra_args);
    return 0;
  }
  Register(bundle);
  if (!relaunch) return 0;

  // 3. Probation of the new version.
  const std::string version = applied.version;
  for (int attempt = 1; attempt <= kMaxFailedLaunches; ++attempt) {
    InstallState s = LoadState(fs, l);
    s.trial_launches = attempt;
    SaveState(fs, l, s);
    const pid_t child = Launch(bundle, veyra_args);
    switch (WatchLaunch(fs, l, version, child, health_timeout)) {
      case Watch::kHealthy: {
        std::vector<std::string> log;
        EndTrial(fs, l, &log);
        LogAll(log);
        return 0;
      }
      case Watch::kTimedOut:
        Log(version + " runs but has not reported healthy yet; probation stays open");
        return 0;
      case Watch::kEnded:
        Log("launch " + std::to_string(attempt) + " of " + version + " ended without a healthy start");
        break;
    }
  }
  const Outcome back = RollBack(fs, l);
  LogAll(back.log);
  if (!back.ok) {
    Log("rollback failed: " + back.error);
    return 0;
  }
  Register(bundle);
  Launch(bundle, veyra_args);
  return 0;
}

}  // namespace

int main(int argc, char** argv) {
  signal(SIGHUP, SIG_IGN);  // The terminal or session that started Veyra may go away.
  return Main(std::vector<std::string>(argv + 1, argv + argc));
}
