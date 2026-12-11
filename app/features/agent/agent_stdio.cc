// Sockets first: <winsock2.h> must come before anything that includes <windows.h>.
#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#else
#include <arpa/inet.h>
#include <signal.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
#endif

#include "app/features/agent/agent_stdio.h"

#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <optional>
#include <sstream>
#include <thread>

#include "app/features/agent/agent_token.h"
#include "app/features/agent/core/json_write.h"
#include "app/features/agent/core/mcp.h"
#include "app/platform/paths.h"
#include "app/services/crypto/crypto.h"
#include "app/services/util/utf8_path.h"

namespace veyra::agent {

namespace {

#if defined(_WIN32)
using Socket = SOCKET;
constexpr Socket kNoSocket = INVALID_SOCKET;
void CloseSocket(Socket s) { closesocket(s); }
#else
using Socket = int;
constexpr Socket kNoSocket = -1;
void CloseSocket(Socket s) { close(s); }
#endif

constexpr char kNotRunning[] =
    "Veyra is not running, or its Claude connector is off. Open Veyra and turn it on in Settings -> Claude & "
    "agents, then try again.";

std::string SwitchValue(const std::vector<std::string>& args, const std::string& name) {
  const std::string prefix = "--" + name + "=";
  for (const std::string& a : args) {
    if (a.rfind(prefix, 0) == 0) return a.substr(prefix.size());
  }
  return {};
}

// ---- stdio

std::mutex g_out_mutex;

// One message to the client. Always exactly one line (mcp::StdioLine): a raw line break inside a message would split
// it into lines the client cannot parse, and the client would wait for an answer that never comes.
void WriteLine(const std::string& line) {
  std::lock_guard<std::mutex> lock(g_out_mutex);
  const std::string data = mcp::StdioLine(line) + "\n";
#if defined(_WIN32)
  HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
  DWORD written = 0;
  size_t off = 0;
  while (off < data.size() &&
         WriteFile(out, data.data() + off, static_cast<DWORD>(data.size() - off), &written, nullptr) && written) {
    off += written;
  }
  FlushFileBuffers(out);
#else
  size_t off = 0;
  while (off < data.size()) {
    const ssize_t n = write(1, data.data() + off, data.size() - off);
    if (n <= 0) break;
    off += static_cast<size_t>(n);
  }
#endif
}

// A line for the client's log (MCP clients show the server's stderr, e.g. Claude's "MCP logs").
void LogLine(const std::string& message) {
  const std::string data = "veyra --mcp-stdio: " + message + "\n";
#if defined(_WIN32)
  DWORD written = 0;
  WriteFile(GetStdHandle(STD_ERROR_HANDLE), data.data(), static_cast<DWORD>(data.size()), &written, nullptr);
#else
  const ssize_t n = write(2, data.data(), data.size());
  (void)n;
#endif
}

// Reads stdin; false at end of input.
bool ReadChunk(std::string* out) {
  char buf[65536];
#if defined(_WIN32)
  DWORD n = 0;
  if (!ReadFile(GetStdHandle(STD_INPUT_HANDLE), buf, sizeof(buf), &n, nullptr) || n == 0) return false;
#else
  const ssize_t n = read(0, buf, sizeof(buf));
  if (n <= 0) return false;
#endif
  out->append(buf, static_cast<size_t>(n));
  return true;
}

// ---- The endpoint (port + token)

struct Target {
  int port = 0;
  std::string token;
};

std::optional<Target> FindTarget(const std::string& root, const std::string& profile) {
  namespace fs = std::filesystem;
  std::error_code ec;
  const fs::path base = PathFromUtf8(root);
  std::string best_dir;
  fs::file_time_type best_time{};
  int best_port = 0;
  for (const fs::directory_entry& e : fs::directory_iterator(base, ec)) {
    if (!e.is_directory(ec)) continue;
    const std::u8string name8 = e.path().filename().u8string();
    const std::string name(name8.begin(), name8.end());
    if (!profile.empty() && name != profile) continue;
    const fs::path file = e.path() / "Veyra" / "agent-endpoint.json";
    std::ifstream in(file, std::ios::binary);
    if (!in) continue;
    std::stringstream ss;
    ss << in.rdbuf();
    std::optional<json::Value> v = json::Parse(ss.str());
    const json::Value* port = v ? v->Find("port") : nullptr;
    if (!port || !port->integer || *port->integer < 1024 || *port->integer > 65535) continue;
    const fs::file_time_type t = fs::last_write_time(file, ec);
    if (best_dir.empty() || t > best_time) {
      best_dir = name;
      best_time = t;
      best_port = static_cast<int>(*port->integer);
    }
  }
  if (best_dir.empty()) return std::nullopt;
  Target target;
  target.port = best_port;
  target.token = ReadToken(best_dir);
  if (target.token.empty()) return std::nullopt;
  return target;
}

// ---- One HTTP exchange (Connection: close)

struct HttpResult {
  bool connected = false;
  bool timed_out = false;  // connected, but no complete answer in time
  int status = 0;
  std::string session_id;
  std::string body;
};

// |method| / |name|: the Mcp-Method / Mcp-Name headers of a modern (2026-07-28) request ("" for none).
// |timeout_s|: how long to wait for the answer. Tool calls may wait for the user's answer to an approval card
// (2 minutes; Veyra itself gives up after 3), everything else answers at once.
HttpResult Post(const Target& t, const std::string& body, const std::string& session_id,
                const std::string& protocol, const std::string& method = {}, const std::string& mcp_name = {},
                int timeout_s = 15) {
  HttpResult r;
  Socket s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
  if (s == kNoSocket) return r;
  sockaddr_in addr = {};
  addr.sin_family = AF_INET;
  addr.sin_port = htons(static_cast<uint16_t>(t.port));
  addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  if (connect(s, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
    CloseSocket(s);
    return r;
  }
  r.connected = true;
#if defined(_WIN32)
  DWORD timeout = static_cast<DWORD>(timeout_s) * 1000;
  setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeout), sizeof(timeout));
#else
  timeval timeout = {timeout_s, 0};
  setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
#endif
  std::string req = "POST /mcp HTTP/1.1\r\nHost: 127.0.0.1:" + std::to_string(t.port) +
                    "\r\nContent-Type: application/json\r\nAccept: application/json, text/event-stream\r\n"
                    "Authorization: Bearer " +
                    t.token + "\r\nContent-Length: " + std::to_string(body.size()) + "\r\nConnection: close\r\n";
  if (!session_id.empty()) req += "Mcp-Session-Id: " + session_id + "\r\n";
  if (!protocol.empty()) req += "MCP-Protocol-Version: " + protocol + "\r\n";
  if (!method.empty()) req += "Mcp-Method: " + method + "\r\n";
  if (!mcp_name.empty()) req += "Mcp-Name: " + mcp_name + "\r\n";
  req += "\r\n" + body;
  size_t off = 0;
  while (off < req.size()) {
    const int n = static_cast<int>(send(s, req.data() + off, static_cast<int>(req.size() - off), 0));
    if (n <= 0) break;
    off += static_cast<size_t>(n);
  }
  crypto::Wipe(req);
  std::string resp;
  char buf[65536];
  for (;;) {
    const int n = static_cast<int>(recv(s, buf, sizeof(buf), 0));
    if (n < 0) r.timed_out = true;  // SO_RCVTIMEO (or a reset): no complete answer
    if (n <= 0) break;
    resp.append(buf, static_cast<size_t>(n));
    if (resp.size() > 64 * 1024 * 1024) break;
  }
  CloseSocket(s);
  const size_t head_end = resp.find("\r\n\r\n");
  if (head_end == std::string::npos || resp.rfind("HTTP/1.", 0) != 0) {
    r.timed_out = true;
    return r;
  }
  r.status = std::atoi(resp.c_str() + 9);
  std::istringstream head(resp.substr(0, head_end));
  std::string line;
  while (std::getline(head, line)) {
    if (!line.empty() && line.back() == '\r') line.pop_back();
    const size_t colon = line.find(':');
    if (colon == std::string::npos) continue;
    std::string name = line.substr(0, colon);
    for (char& c : name) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    std::string value = line.substr(colon + 1);
    while (!value.empty() && value.front() == ' ') value.erase(0, 1);
    if (name == "mcp-session-id") r.session_id = value;
  }
  r.body = resp.substr(head_end + 4);
  while (!r.body.empty() && (r.body.back() == '\n' || r.body.back() == '\r')) r.body.pop_back();
  return r;
}

// ---- The relay

// Seconds to wait for Veyra's answer: tool calls may wait for the user's answer to an approval card.
int TimeoutFor(const std::string& method) { return method == "tools/call" ? 200 : 15; }

std::string NoAnswer(const std::string& method) {
  return "Veyra did not answer " + (method.empty() ? std::string("the request") : method) + " within " +
         std::to_string(TimeoutFor(method)) + " s. It may be busy or stuck: try again, or restart Veyra.";
}

struct Shim {
  std::string root;
  std::string profile;
  std::mutex mutex;  // guards the fields below
  std::string session_id;
  std::string protocol;
  std::string init_body;  // the client's initialize request, replayed after Veyra restarts
  std::atomic<int> running{0};
  // initialize failed (Veyra not running, connector off, key refused): the shim exits, so the client reports the
  // server as failed at once instead of keeping a session that can never work.
  std::atomic<bool> fatal{false};

  std::optional<Target> TargetNow() { return FindTarget(root, profile); }

  void Error(const std::string& id_json, int code, const std::string& message) {
    LogLine(message);
    WriteLine("{\"jsonrpc\":\"2.0\",\"id\":" + id_json + ",\"error\":{\"code\":" + std::to_string(code) +
              ",\"message\":" + json::Quote(message) + "}}");
  }

  // A new session from the saved initialize request (Veyra restarted, Stop, token regenerated).
  bool Reinitialize(const Target& t) {
    std::string init;
    {
      std::lock_guard<std::mutex> lock(mutex);
      init = init_body;
    }
    if (init.empty()) return false;
    HttpResult r = Post(t, init, {}, {});
    if (r.status != 200 || r.session_id.empty()) return false;
    {
      std::lock_guard<std::mutex> lock(mutex);
      session_id = r.session_id;
    }
    Post(t, R"({"jsonrpc":"2.0","method":"notifications/initialized"})", r.session_id, protocol);
    return true;
  }

  void Handle(const std::string& line) {
    std::optional<json::Value> msg = json::Parse(line);
    std::string id_json = "null";
    bool is_request = false;
    std::string method;
    std::string modern_version;  // _meta protocolVersion of a modern (stateless) request
    std::string tool_name;
    if (msg && msg->is_object()) {
      if (const json::Value* id = msg->Find("id")) id_json = json::Write(*id);
      if (const json::Value* m = msg->Find("method"); m && m->is_string()) {
        method = m->string;
        is_request = msg->Find("id") != nullptr;
      }
      if (const json::Value* params = msg->Find("params"); params && params->is_object()) {
        if (const json::Value* n = params->Find("name"); n && n->is_string()) tool_name = n->string;
        if (const json::Value* meta = params->Find("_meta"); meta && meta->is_object()) {
          if (const json::Value* v = meta->Find("io.modelcontextprotocol/protocolVersion"); v && v->is_string()) {
            modern_version = v->string;
          }
        }
      }
    }
    // Header values must be plain visible ASCII; anything else is sent base64 (the spec's sentinel form).
    auto header_safe = [](const std::string& v) {
      for (char c : v) {
        if (static_cast<unsigned char>(c) < 0x21 || static_cast<unsigned char>(c) > 0x7e) return false;
      }
      return !v.empty();
    };
    if (!modern_version.empty()) {
      // Modern: stateless, the headers mirror the body; no session.
      if (!header_safe(modern_version) || !header_safe(method)) {
        if (is_request) Error(id_json, -32600, "invalid method or protocol version");
        return;
      }
      std::optional<Target> t = TargetNow();
      if (!t) {
        if (is_request) Error(id_json, -32000, kNotRunning);
        return;
      }
      const std::string name = method == "tools/call" ? (header_safe(tool_name) ? tool_name : std::string()) : "";
      HttpResult r = Post(*t, line, {}, modern_version, method, name, TimeoutFor(method));
      if (!r.connected) {
        if (is_request) Error(id_json, -32000, kNotRunning);
      } else if (r.timed_out) {
        if (is_request) Error(id_json, -32000, NoAnswer(method));
      } else if (r.status != 202 && is_request) {
        if (!r.body.empty() && r.body.front() == '{') {
          WriteLine(r.body);
        } else {
          Error(id_json, -32000, "Veyra answered HTTP " + std::to_string(r.status) + ": " + r.body.substr(0, 200));
        }
      }
      return;
    }
    if (method == "initialize") {
      std::lock_guard<std::mutex> lock(mutex);
      init_body = line;
      session_id.clear();
    }
    for (int attempt = 0; attempt < 2; ++attempt) {
      std::optional<Target> t = TargetNow();
      if (!t) {
        if (method == "initialize") fatal = true;
        if (is_request) Error(id_json, -32000, kNotRunning);
        return;
      }
      std::string sid, proto;
      {
        std::lock_guard<std::mutex> lock(mutex);
        sid = method == "initialize" ? std::string() : session_id;
        proto = method == "initialize" ? std::string() : protocol;
      }
      HttpResult r = Post(*t, line, sid, proto, {}, {}, TimeoutFor(method));
      if (!r.connected) {
        if (method == "initialize") fatal = true;
        if (is_request) Error(id_json, -32000, kNotRunning);
        return;
      }
      if (r.timed_out) {
        if (method == "initialize") fatal = true;
        if (is_request) Error(id_json, -32000, NoAnswer(method));
        return;
      }
      if (method == "initialize" && r.status == 200) {
        std::optional<json::Value> v = json::Parse(r.body);
        const json::Value* result = v ? v->Find("result") : nullptr;
        const json::Value* pv = result ? result->Find("protocolVersion") : nullptr;
        std::lock_guard<std::mutex> lock(mutex);
        session_id = r.session_id;
        if (pv && pv->is_string()) protocol = pv->string;
      }
      if ((r.status == 404 || r.status == 401) && method != "initialize" && attempt == 0 && Reinitialize(*t)) {
        continue;  // The session ended on Veyra's side: retried once with a new one.
      }
      if (r.status == 202) return;
      if (r.status == 401) {
        if (method == "initialize") fatal = true;
        if (is_request) Error(id_json, -32001, "Veyra refused the connector token. Turn the connector off and on.");
        return;
      }
      if (!r.body.empty() && r.body.front() == '{') {
        if (is_request) WriteLine(r.body);
        return;
      }
      if (method == "initialize") fatal = true;
      if (is_request) {
        Error(id_json, -32000, "Veyra answered HTTP " + std::to_string(r.status) + ": " + r.body.substr(0, 200));
      }
      return;
    }
  }
};

}  // namespace

bool IsStdioShim(const std::vector<std::string>& args) {
  for (const std::string& a : args) {
    if (a == "--mcp-stdio") return true;
  }
  return false;
}

int RunStdioShim(const std::vector<std::string>& args) {
#if defined(_WIN32)
  WSADATA data;
  if (WSAStartup(MAKEWORD(2, 2), &data) != 0) return 1;
#endif
#if !defined(_WIN32)
  // A closed pipe or socket is an error code here, not a signal that kills the shim mid-answer.
  signal(SIGPIPE, SIG_IGN);
#endif
  auto shim = std::make_shared<Shim>();
  shim->root = SwitchValue(args, "veyra-user-data-dir");
  if (shim->root.empty()) shim->root = platform::UserDataRoot();
  {
    std::error_code ec;
    const std::filesystem::path abs = std::filesystem::absolute(PathFromUtf8(shim->root), ec);
    if (!ec) {
      const std::u8string s = abs.lexically_normal().u8string();
      shim->root.assign(s.begin(), s.end());
    }
  }
  shim->profile = SwitchValue(args, "veyra-profile");
  crypto::SetKeystoreRoot(shim->root);

  std::string buffer;
  while (ReadChunk(&buffer)) {
    size_t nl;
    while ((nl = buffer.find('\n')) != std::string::npos) {
      std::string line = buffer.substr(0, nl);
      buffer.erase(0, nl + 1);
      if (!line.empty() && line.back() == '\r') line.pop_back();
      if (line.empty()) continue;
      // initialize runs first and alone (it sets up the session the others use).
      if (line.find("\"initialize\"") != std::string::npos) {
        while (shim->running.load() > 0) std::this_thread::sleep_for(std::chrono::milliseconds(5));
        shim->Handle(line);
        if (shim->fatal.load()) {
          LogLine("exiting: the client can start this server again once Veyra's connector is on.");
          return 1;
        }
        continue;
      }
      while (shim->running.load() >= 8) std::this_thread::sleep_for(std::chrono::milliseconds(5));
      ++shim->running;
      std::thread([shim, line]() {
        shim->Handle(line);
        --shim->running;
      }).detach();
    }
    if (buffer.size() > 8 * 1024 * 1024) buffer.clear();  // A line that never ends.
  }
  // Let calls in flight answer before exiting.
  for (int i = 0; i < 2000 && shim->running.load() > 0; ++i) {
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  return 0;
}

}  // namespace veyra::agent
