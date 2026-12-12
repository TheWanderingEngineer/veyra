// The VPN engine's process (VPN-007): veyra-vpn started with three pipes, no console window, nothing else
// inherited. Windows: STARTUPINFOEX with an explicit handle list, CREATE_NO_WINDOW, and a job object with
// KILL_ON_JOB_CLOSE, so the engine dies with the browser even if the browser crashes. macOS: posix_spawn with
// POSIX_SPAWN_CLOEXEC_DEFAULT; the engine exits on stdin EOF (the browser's end closes when the browser goes away).
//
// Threading: Launch / Write / CloseInput / Terminate from any thread (Write is serialized). |on_line| (one stdout line
// without the newline) and |on_exit| run on the process's own reader thread, never on the UI thread: post from them.
// stderr lines are logged at VLOG(1) (the engine never prints keys; docs/bridge/vpn_engine.md).

#pragma once

#include <functional>
#include <memory>
#include <string>

namespace veyra::vpn {

class EngineProcess {
 public:
  struct Callbacks {
    std::function<void(std::string line)> on_line;
    std::function<void(int exit_code)> on_exit;  // after stdout closed and the process ended
  };

  // Starts |path| (UTF-8). nullptr with |error| on failure.
  static std::unique_ptr<EngineProcess> Launch(const std::string& path, Callbacks callbacks, std::string* error);

  virtual ~EngineProcess() = default;  // Closes stdin, waits up to 1 s, then kills; joins the reader threads.
  virtual bool Write(const std::string& data) = 0;
  virtual void CloseInput() = 0;
  virtual void Terminate() = 0;  // Kills the process now (on_exit still follows).
  virtual int pid() const = 0;
};

// Where the engine binary is: next to veyra.exe on Windows, Veyra.app/Contents/MacOS (or Contents/Helpers) on macOS.
// "" if it is not there.
std::string FindEngineBinary();

// Is |path| a file we can start? (exists, regular file)
bool EngineBinaryExists(const std::string& path);

}  // namespace veyra::vpn
