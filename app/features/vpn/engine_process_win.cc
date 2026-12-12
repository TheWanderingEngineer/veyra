// Windows side of engine_process.h.

#if defined(_WIN32)

#include "app/features/vpn/engine_process.h"

#include <windows.h>

#include <atomic>
#include <filesystem>
#include <mutex>
#include <thread>
#include <vector>

#include "app/services/util/utf8_path.h"
#include "include/base/cef_logging.h"

namespace veyra::vpn {

namespace {

struct Handle {
  HANDLE h = nullptr;
  Handle() = default;
  explicit Handle(HANDLE v) : h(v) {}
  Handle(const Handle&) = delete;
  Handle& operator=(const Handle&) = delete;
  ~Handle() { Reset(); }
  void Reset(HANDLE v = nullptr) {
    if (h && h != INVALID_HANDLE_VALUE) CloseHandle(h);
    h = v;
  }
  HANDLE Release() {
    HANDLE v = h;
    h = nullptr;
    return v;
  }
};

class WinEngineProcess : public EngineProcess {
 public:
  ~WinEngineProcess() override {
    CloseInput();
    if (process_.h && WaitForSingleObject(process_.h, 1000) == WAIT_TIMEOUT) Terminate();
    if (out_thread_.joinable()) out_thread_.join();
    if (err_thread_.joinable()) err_thread_.join();
  }

  bool Write(const std::string& data) override {
    std::lock_guard<std::mutex> lock(write_mutex_);
    if (!stdin_.h) return false;
    size_t done = 0;
    while (done < data.size()) {
      DWORD n = 0;
      if (!WriteFile(stdin_.h, data.data() + done, static_cast<DWORD>(data.size() - done), &n, nullptr)) return false;
      done += n;
    }
    return true;
  }

  void CloseInput() override {
    std::lock_guard<std::mutex> lock(write_mutex_);
    stdin_.Reset();
  }

  void Terminate() override {
    if (process_.h) TerminateProcess(process_.h, 1);
  }

  int pid() const override { return static_cast<int>(pid_); }

  bool Start(const std::string& path, Callbacks callbacks, std::string* error) {
    callbacks_ = std::move(callbacks);
    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
    HANDLE in_read = nullptr, in_write = nullptr, out_read = nullptr, out_write = nullptr, err_read = nullptr,
           err_write = nullptr;
    if (!CreatePipe(&in_read, &in_write, &sa, 0) || !CreatePipe(&out_read, &out_write, &sa, 0) ||
        !CreatePipe(&err_read, &err_write, &sa, 0)) {
      *error = "cannot create pipes";
      for (HANDLE h : {in_read, in_write, out_read, out_write, err_read, err_write}) {
        if (h) CloseHandle(h);
      }
      return false;
    }
    Handle child_in(in_read), child_out(out_write), child_err(err_write);
    stdin_.Reset(in_write);
    Handle parent_out(out_read), parent_err(err_read);
    // The parent's ends are never inherited.
    SetHandleInformation(stdin_.h, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(parent_out.h, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(parent_err.h, HANDLE_FLAG_INHERIT, 0);

    // Only the three child ends are inherited (not every inheritable handle of the browser).
    HANDLE inherit[3] = {child_in.h, child_out.h, child_err.h};
    SIZE_T size = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
    std::vector<char> attr_buf(size);
    auto* attrs = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attr_buf.data());
    if (!InitializeProcThreadAttributeList(attrs, 1, 0, &size) ||
        !UpdateProcThreadAttribute(attrs, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, inherit, sizeof(inherit), nullptr,
                                   nullptr)) {
      *error = "cannot prepare the process attributes";
      return false;
    }
    STARTUPINFOEXW si{};
    si.StartupInfo.cb = sizeof(si);
    si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    si.StartupInfo.hStdInput = child_in.h;
    si.StartupInfo.hStdOutput = child_out.h;
    si.StartupInfo.hStdError = child_err.h;
    si.lpAttributeList = attrs;

    const std::wstring app = PathFromUtf8(path).wstring();
    std::wstring cmd = L"\"" + app + L"\"";
    std::vector<wchar_t> cmd_buf(cmd.begin(), cmd.end());
    cmd_buf.push_back(0);
    const std::wstring dir = PathFromUtf8(path).parent_path().wstring();
    PROCESS_INFORMATION pi{};
    const BOOL ok = CreateProcessW(app.c_str(), cmd_buf.data(), nullptr, nullptr, TRUE,
                                   CREATE_NO_WINDOW | CREATE_SUSPENDED | EXTENDED_STARTUPINFO_PRESENT |
                                       CREATE_UNICODE_ENVIRONMENT,
                                   nullptr, dir.c_str(), &si.StartupInfo, &pi);
    DeleteProcThreadAttributeList(attrs);
    if (!ok) {
      *error = "cannot start the engine (error " + std::to_string(GetLastError()) + ")";
      return false;
    }
    process_.Reset(pi.hProcess);
    Handle thread(pi.hThread);
    pid_ = pi.dwProcessId;
    // A job that kills the engine when the browser's handle closes (the browser quit or crashed).
    job_.Reset(CreateJobObjectW(nullptr, nullptr));
    if (job_.h) {
      JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
      limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
      SetInformationJobObject(job_.h, JobObjectExtendedLimitInformation, &limits, sizeof(limits));
      if (!AssignProcessToJobObject(job_.h, process_.h)) {
        LOG(WARNING) << "vpn: engine not in a job object (error " << GetLastError() << ")";
      }
    }
    ResumeThread(thread.h);
    // The child's ends must close here, or the reads below never see EOF.
    child_in.Reset();
    child_out.Reset();
    child_err.Reset();

    HANDLE out = parent_out.Release();
    HANDLE err = parent_err.Release();
    HANDLE proc = process_.h;
    out_thread_ = std::thread([this, out, proc] {
      std::string buf;
      char chunk[4096];
      DWORD n = 0;
      while (ReadFile(out, chunk, sizeof(chunk), &n, nullptr) && n > 0) {
        buf.append(chunk, n);
        size_t nl;
        while ((nl = buf.find('\n')) != std::string::npos) {
          std::string line = buf.substr(0, nl);
          buf.erase(0, nl + 1);
          if (callbacks_.on_line) callbacks_.on_line(std::move(line));
        }
        if (buf.size() > 64 * 1024) buf.clear();  // A line that never ends: drop it.
      }
      CloseHandle(out);
      WaitForSingleObject(proc, INFINITE);
      DWORD code = 0;
      GetExitCodeProcess(proc, &code);
      if (callbacks_.on_exit) callbacks_.on_exit(static_cast<int>(code));
    });
    err_thread_ = std::thread([err] {
      std::string buf;
      char chunk[2048];
      DWORD n = 0;
      while (ReadFile(err, chunk, sizeof(chunk), &n, nullptr) && n > 0) {
        buf.append(chunk, n);
        size_t nl;
        while ((nl = buf.find('\n')) != std::string::npos) {
          VLOG(1) << "vpn engine: " << buf.substr(0, nl < 300 ? nl : 300);
          buf.erase(0, nl + 1);
        }
        if (buf.size() > 16 * 1024) buf.clear();
      }
      CloseHandle(err);
    });
    return true;
  }

 private:
  Callbacks callbacks_;
  std::mutex write_mutex_;
  Handle stdin_;
  Handle process_;
  Handle job_;
  DWORD pid_ = 0;
  std::thread out_thread_;
  std::thread err_thread_;
};

}  // namespace

std::unique_ptr<EngineProcess> EngineProcess::Launch(const std::string& path, Callbacks callbacks,
                                                     std::string* error) {
  auto p = std::make_unique<WinEngineProcess>();
  if (!p->Start(path, std::move(callbacks), error)) return nullptr;
  return p;
}

std::string FindEngineBinary() {
  std::vector<wchar_t> buf(32768);
  const DWORD n = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
  if (n == 0 || n >= buf.size()) return {};
  const std::filesystem::path exe(std::wstring(buf.data(), n));
  const std::filesystem::path engine = exe.parent_path() / L"veyra-vpn.exe";
  const std::string utf8 = PathToUtf8(engine);
  return EngineBinaryExists(utf8) ? utf8 : std::string();
}

bool EngineBinaryExists(const std::string& path) {
  std::error_code ec;
  return !path.empty() && std::filesystem::is_regular_file(PathFromUtf8(path), ec);
}

}  // namespace veyra::vpn

#endif  // _WIN32
