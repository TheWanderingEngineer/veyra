// macOS side of engine_process.h (POSIX; posix_spawn with an explicit fd set).

#if !defined(_WIN32)

#include "app/features/vpn/engine_process.h"

#include <fcntl.h>
#include <signal.h>
#include <spawn.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#if defined(__APPLE__)
#include <mach-o/dyld.h>
#endif

#include <atomic>
#include <cerrno>
#include <climits>
#include <cstdlib>
#include <filesystem>
#include <mutex>
#include <thread>
#include <vector>

#include "include/base/cef_logging.h"

extern char** environ;

namespace veyra::vpn {

namespace {

void CloseFd(int& fd) {
  if (fd >= 0) close(fd);
  fd = -1;
}

class PosixEngineProcess : public EngineProcess {
 public:
  ~PosixEngineProcess() override {
    CloseInput();
    // Up to 1 s for the engine to leave after stdin closed, then SIGKILL.
    for (int i = 0; i < 20 && !exited_.load(); ++i) usleep(50 * 1000);
    if (!exited_.load()) Terminate();
    if (out_thread_.joinable()) out_thread_.join();
    if (err_thread_.joinable()) err_thread_.join();
  }

  bool Write(const std::string& data) override {
    std::lock_guard<std::mutex> lock(write_mutex_);
    if (stdin_fd_ < 0) return false;
    size_t done = 0;
    while (done < data.size()) {
      const ssize_t n = write(stdin_fd_, data.data() + done, data.size() - done);
      if (n < 0) {
        if (errno == EINTR) continue;
        return false;
      }
      done += static_cast<size_t>(n);
    }
    return true;
  }

  void CloseInput() override {
    std::lock_guard<std::mutex> lock(write_mutex_);
    CloseFd(stdin_fd_);
  }

  void Terminate() override {
    if (pid_ > 0 && !exited_.load()) kill(pid_, SIGKILL);
  }

  int pid() const override { return static_cast<int>(pid_); }

  bool Start(const std::string& path, Callbacks callbacks, std::string* error) {
    callbacks_ = std::move(callbacks);
    int in[2] = {-1, -1}, out[2] = {-1, -1}, err[2] = {-1, -1};
    if (pipe(in) != 0 || pipe(out) != 0 || pipe(err) != 0) {
      *error = "cannot create pipes";
      for (int* p : {in, out, err}) {
        CloseFd(p[0]);
        CloseFd(p[1]);
      }
      return false;
    }
    // The browser's ends are close-on-exec; writes to a gone engine fail with EPIPE instead of SIGPIPE.
    for (int fd : {in[1], out[0], err[0]}) fcntl(fd, F_SETFD, FD_CLOEXEC);
#if defined(F_SETNOSIGPIPE)
    fcntl(in[1], F_SETNOSIGPIPE, 1);
#endif
    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_adddup2(&actions, in[0], STDIN_FILENO);
    posix_spawn_file_actions_adddup2(&actions, out[1], STDOUT_FILENO);
    posix_spawn_file_actions_adddup2(&actions, err[1], STDERR_FILENO);
    posix_spawnattr_t attr;
    posix_spawnattr_init(&attr);
    short flags = POSIX_SPAWN_SETSIGMASK | POSIX_SPAWN_SETSIGDEF;
#if defined(POSIX_SPAWN_CLOEXEC_DEFAULT)
    flags |= POSIX_SPAWN_CLOEXEC_DEFAULT;  // Nothing but 0, 1 and 2 reaches the engine.
#endif
    posix_spawnattr_setflags(&attr, flags);
    sigset_t none;
    sigemptyset(&none);
    posix_spawnattr_setsigmask(&attr, &none);
    sigset_t defaults;
    sigemptyset(&defaults);
    sigaddset(&defaults, SIGPIPE);
    sigaddset(&defaults, SIGTERM);
    sigaddset(&defaults, SIGINT);
    sigaddset(&defaults, SIGHUP);
    posix_spawnattr_setsigdefault(&attr, &defaults);
    std::vector<char*> argv = {const_cast<char*>(path.c_str()), nullptr};
    pid_t pid = -1;
    const int rc = posix_spawn(&pid, path.c_str(), &actions, &attr, argv.data(), environ);
    posix_spawn_file_actions_destroy(&actions);
    posix_spawnattr_destroy(&attr);
    CloseFd(in[0]);
    CloseFd(out[1]);
    CloseFd(err[1]);
    if (rc != 0) {
      CloseFd(in[1]);
      CloseFd(out[0]);
      CloseFd(err[0]);
      *error = "cannot start the engine (error " + std::to_string(rc) + ")";
      return false;
    }
    pid_ = pid;
    stdin_fd_ = in[1];
    const int out_fd = out[0];
    const int err_fd = err[0];
    out_thread_ = std::thread([this, out_fd] {
      std::string buf;
      char chunk[4096];
      while (true) {
        const ssize_t n = read(out_fd, chunk, sizeof(chunk));
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) break;
        buf.append(chunk, static_cast<size_t>(n));
        size_t nl;
        while ((nl = buf.find('\n')) != std::string::npos) {
          std::string line = buf.substr(0, nl);
          buf.erase(0, nl + 1);
          if (callbacks_.on_line) callbacks_.on_line(std::move(line));
        }
        if (buf.size() > 64 * 1024) buf.clear();
      }
      close(out_fd);
      int status = 0;
      int code = -1;
      while (waitpid(pid_, &status, 0) < 0 && errno == EINTR) {
      }
      if (WIFEXITED(status)) code = WEXITSTATUS(status);
      else if (WIFSIGNALED(status)) code = 128 + WTERMSIG(status);
      exited_.store(true);
      if (callbacks_.on_exit) callbacks_.on_exit(code);
    });
    err_thread_ = std::thread([err_fd] {
      std::string buf;
      char chunk[2048];
      while (true) {
        const ssize_t n = read(err_fd, chunk, sizeof(chunk));
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) break;
        buf.append(chunk, static_cast<size_t>(n));
        size_t nl;
        while ((nl = buf.find('\n')) != std::string::npos) {
          VLOG(1) << "vpn engine: " << buf.substr(0, nl < 300 ? nl : 300);
          buf.erase(0, nl + 1);
        }
        if (buf.size() > 16 * 1024) buf.clear();
      }
      close(err_fd);
    });
    return true;
  }

 private:
  Callbacks callbacks_;
  std::mutex write_mutex_;
  int stdin_fd_ = -1;
  pid_t pid_ = -1;
  std::atomic<bool> exited_{false};
  std::thread out_thread_;
  std::thread err_thread_;
};

}  // namespace

std::unique_ptr<EngineProcess> EngineProcess::Launch(const std::string& path, Callbacks callbacks,
                                                     std::string* error) {
  auto p = std::make_unique<PosixEngineProcess>();
  if (!p->Start(path, std::move(callbacks), error)) return nullptr;
  return p;
}

std::string FindEngineBinary() {
#if defined(__APPLE__)
  uint32_t size = 0;
  _NSGetExecutablePath(nullptr, &size);
  std::vector<char> buf(size + 1, 0);
  if (_NSGetExecutablePath(buf.data(), &size) != 0) return {};
  char resolved[PATH_MAX];
  if (!realpath(buf.data(), resolved)) return {};
  const std::filesystem::path macos = std::filesystem::path(resolved).parent_path();  // Contents/MacOS
  for (const std::filesystem::path& candidate :
       {macos / "veyra-vpn", macos.parent_path() / "Helpers" / "veyra-vpn"}) {
    if (EngineBinaryExists(candidate.string())) return candidate.string();
  }
#endif
  return {};
}

bool EngineBinaryExists(const std::string& path) {
  struct stat st;
  return !path.empty() && stat(path.c_str(), &st) == 0 && S_ISREG(st.st_mode) && (st.st_mode & S_IXUSR);
}

}  // namespace veyra::vpn

#endif  // !_WIN32
