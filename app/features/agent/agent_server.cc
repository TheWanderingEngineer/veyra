// Sockets first: <winsock2.h> must come before anything that includes <windows.h>.
#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
#endif

#include "app/features/agent/agent_server.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <map>
#include <memory>
#include <mutex>
#include <thread>
#include <utility>

#include "include/base/cef_callback.h"
#include "include/base/cef_logging.h"
#include "include/cef_task.h"
#include "include/wrapper/cef_closure_task.h"
#include "include/wrapper/cef_helpers.h"

namespace veyra::agent {

namespace {

#if defined(_WIN32)
using Socket = SOCKET;
constexpr Socket kNoSocket = INVALID_SOCKET;
void CloseSocket(Socket s) { closesocket(s); }
bool InitSockets() {
  static const bool ok = [] {
    WSADATA data;
    return WSAStartup(MAKEWORD(2, 2), &data) == 0;
  }();
  return ok;
}
int LastSocketError() { return WSAGetLastError(); }
bool IsAddrInUse(int e) { return e == WSAEADDRINUSE || e == WSAEACCES; }
#else
using Socket = int;
constexpr Socket kNoSocket = -1;
void CloseSocket(Socket s) { close(s); }
bool InitSockets() { return true; }
int LastSocketError() { return errno; }
bool IsAddrInUse(int e) { return e == EADDRINUSE || e == EACCES; }
#endif

// Waits until |s| is readable or |timeout_ms| passed. True if readable.
bool WaitReadable(Socket s, int timeout_ms) {
#if defined(_WIN32)
  WSAPOLLFD p = {};
  p.fd = s;
  p.events = POLLRDNORM;
  return WSAPoll(&p, 1, timeout_ms) > 0;
#else
  pollfd p = {};
  p.fd = s;
  p.events = POLLIN;
  return poll(&p, 1, timeout_ms) > 0;
#endif
}

bool SendAll(Socket s, const std::string& data) {
  size_t sent = 0;
  while (sent < data.size()) {
    const int chunk = static_cast<int>(std::min<size_t>(data.size() - sent, 1 << 20));
#if defined(_WIN32)
    const int n = send(s, data.data() + sent, chunk, 0);
#else
    const ssize_t n = send(s, data.data() + sent, static_cast<size_t>(chunk), MSG_NOSIGNAL);
#endif
    if (n <= 0) return false;
    sent += static_cast<size_t>(n);
  }
  return true;
}

void SetSendTimeout(Socket s, int ms) {
#if defined(_WIN32)
  DWORD t = static_cast<DWORD>(ms);
  setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&t), sizeof(t));
#else
  timeval t = {ms / 1000, (ms % 1000) * 1000};
  setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &t, sizeof(t));
  int one = 1;
  setsockopt(s, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one));
#endif
}

// How long a connection may idle between requests, and how long a request may take to arrive.
constexpr int kIdleMs = 30000;
constexpr int kRequestMs = 10000;
// How long the accept loop sleeps between looks at its stop flag while nobody connects. PERF-014 (at most one
// wakeup per second from Veyra code at idle): the loop ran every 500 ms (2 wakeups/s for as long as the connector is
// on, i.e. all day). A new connection still wakes it at once; turning the connector off closes the socket right away
// (the port is free at once), so this only bounds how long the idle thread lingers before it ends.
constexpr int kAcceptWaitMs = 10000;

}  // namespace

struct AgentServer::Impl {
  struct Endpoint {
    int port = 0;
    std::string token;
  };
  struct Listener {
    Socket socket = kNoSocket;
    std::shared_ptr<std::atomic<bool>> stop = std::make_shared<std::atomic<bool>>(false);
  };

  std::mutex mutex;                    // guards |endpoints| and |connections|
  std::map<int, Endpoint> endpoints;   // endpoint id -> port + token
  int connections = 0;
  std::map<int, Handler> handlers;     // UI thread only
  std::map<int, Listener> listeners;   // port -> listener; UI thread only

  // The endpoint whose token matches on |port| (0: none). Connection threads.
  int Match(int port, const std::string& token) {
    std::lock_guard<std::mutex> lock(mutex);
    int found = 0;
    for (const auto& [id, e] : endpoints) {
      // Every candidate is compared (no early exit on a match).
      if (e.port == port && http::ConstantTimeEquals(e.token, token)) found = id;
    }
    return found;
  }

  std::string Listen(int port) {
    if (listeners.count(port)) return {};
    if (!InitSockets()) return "sockets are not available";
    Socket s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == kNoSocket) return "cannot create a socket";
#if defined(_WIN32)
    // No other program may bind the same address and port while Veyra listens (port hijacking).
    BOOL exclusive = TRUE;
    setsockopt(s, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, reinterpret_cast<const char*>(&exclusive), sizeof(exclusive));
#else
    int one = 1;
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    fcntl(s, F_SETFD, FD_CLOEXEC);
#endif
    sockaddr_in addr = {};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(static_cast<uint16_t>(port));
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);  // 127.0.0.1 only, never other interfaces.
    if (bind(s, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
      const int e = LastSocketError();
      CloseSocket(s);
      return IsAddrInUse(e) ? "port " + std::to_string(port) + " is in use by another program"
                            : "cannot listen on port " + std::to_string(port) + " (error " + std::to_string(e) + ")";
    }
    if (listen(s, 16) != 0) {
      CloseSocket(s);
      return "cannot listen on port " + std::to_string(port);
    }
    Listener l;
    l.socket = s;
    std::shared_ptr<std::atomic<bool>> stop = l.stop;
    listeners[port] = l;
    std::thread([this, s, port, stop]() { AcceptLoop(s, port, stop); }).detach();
    LOG(INFO) << "Agent connector listening on 127.0.0.1:" << port;
    return {};
  }

  void CloseListener(int port) {
    auto it = listeners.find(port);
    if (it == listeners.end()) return;
    // Closed now, so the port is free at once (re-enabling right away binds again); the accept loop sees
    // |stop| and ends without touching the socket again.
    it->second.stop->store(true);
    CloseSocket(it->second.socket);
    listeners.erase(it);
    LOG(INFO) << "Agent connector stopped listening on 127.0.0.1:" << port;
  }

  void AcceptLoop(Socket listen_socket, int port, std::shared_ptr<std::atomic<bool>> stop) {
    while (!stop->load()) {
      if (!WaitReadable(listen_socket, kAcceptWaitMs)) continue;
      if (stop->load()) break;
      sockaddr_in peer = {};
#if defined(_WIN32)
      int len = sizeof(peer);
#else
      socklen_t len = sizeof(peer);
#endif
      Socket c = accept(listen_socket, reinterpret_cast<sockaddr*>(&peer), &len);
      if (c == kNoSocket) continue;
      if (stop->load()) {
        CloseSocket(c);
        break;
      }
      // Loopback peers only (the bind already ensures it; checked again).
      if (peer.sin_family != AF_INET || (ntohl(peer.sin_addr.s_addr) >> 24) != 127) {
        CloseSocket(c);
        continue;
      }
      {
        std::lock_guard<std::mutex> lock(mutex);
        if (connections >= kMaxConnections) {
          CloseSocket(c);
          continue;
        }
        ++connections;
      }
      std::thread([this, c, port, stop]() {
        Serve(c, port, stop);
        CloseSocket(c);
        std::lock_guard<std::mutex> lock(mutex);
        --connections;
      }).detach();
    }
    // CloseListener closed |listen_socket| already.
  }

  void Serve(Socket s, int port, std::shared_ptr<std::atomic<bool>> stop) {
    SetSendTimeout(s, 30000);
    std::string pending;
    while (!stop->load()) {
      http::Parser parser;
      http::Parser::State state = http::Parser::State::kNeedMore;
      if (!pending.empty()) {
        state = parser.Feed(pending);
        pending.clear();
      }
      const auto started = std::chrono::steady_clock::now();
      bool first_byte = state != http::Parser::State::kNeedMore;
      while (state == http::Parser::State::kNeedMore) {
        const int budget = first_byte ? kRequestMs : kIdleMs;
        const auto waited = std::chrono::duration_cast<std::chrono::milliseconds>(
                                std::chrono::steady_clock::now() - started)
                                .count();
        if (waited >= budget || stop->load()) return;
        if (!WaitReadable(s, 500)) continue;
        char buf[16384];
        const int n = static_cast<int>(recv(s, buf, sizeof(buf), 0));
        if (n <= 0) return;  // Closed or failed.
        first_byte = true;
        state = parser.Feed(std::string_view(buf, static_cast<size_t>(n)));
      }
      if (state == http::Parser::State::kError) {
        SendAll(s, http::TextResponse(parser.error_status(), "Bad request").Serialize(false));
        return;
      }
      http::Request request = parser.request();
      pending = parser.leftover();
      int endpoint = 0;
      std::optional<http::Response> refused = http::Gate(request, http::GateConfig{port}, [&](const std::string& t) {
        endpoint = Match(port, t);
        return endpoint != 0;
      });
      http::Response response;
      if (refused) {
        response = std::move(*refused);
      } else {
        response = Dispatch(endpoint, std::move(request));
      }
      const bool keep_alive = parser.request().keep_alive && !refused;
      if (!SendAll(s, response.Serialize(keep_alive)) || !keep_alive) return;
    }
  }

  // Hands the request to the endpoint's handler on the UI thread and waits for its answer.
  http::Response Dispatch(int endpoint, http::Request request) {
    struct Wait {
      std::mutex m;
      std::condition_variable cv;
      bool done = false;
      http::Response response;
    };
    auto wait = std::make_shared<Wait>();
    Reply reply = [wait](http::Response r) {
      std::lock_guard<std::mutex> lock(wait->m);
      if (wait->done) return;
      wait->response = std::move(r);
      wait->done = true;
      wait->cv.notify_all();
    };
    const bool posted = CefPostTask(
        TID_UI, base::BindOnce(
                    [](Impl* self, int endpoint, http::Request request, Reply reply) {
                      auto it = self->handlers.find(endpoint);
                      if (it == self->handlers.end()) {
                        return reply(http::TextResponse(503, "The connector was turned off"));
                      }
                      it->second(std::move(request), reply);
                    },
                    this, endpoint, std::move(request), reply));
    if (!posted) return http::TextResponse(503, "Veyra is shutting down");
    std::unique_lock<std::mutex> lock(wait->m);
    if (!wait->cv.wait_for(lock, std::chrono::milliseconds(kReplyTimeoutMs), [&] { return wait->done; })) {
      wait->done = true;  // A late reply is dropped.
      return http::TextResponse(503, "Veyra did not answer in time");
    }
    return std::move(wait->response);
  }
};

AgentServer::AgentServer() : impl_(new Impl()) {}

// static
AgentServer& AgentServer::Get() {
  static AgentServer* server = new AgentServer();  // Never destroyed: detached threads may still use it.
  return *server;
}

std::string AgentServer::Register(int endpoint_id, int port, const std::string& token, Handler handler) {
  CEF_REQUIRE_UI_THREAD();
  {
    // Same endpoint, same port: a new token or handler only (the socket stays open).
    std::lock_guard<std::mutex> lock(impl_->mutex);
    auto it = impl_->endpoints.find(endpoint_id);
    if (it != impl_->endpoints.end() && it->second.port == port && token.size() >= 32) {
      it->second.token = token;
      impl_->handlers[endpoint_id] = std::move(handler);
      return {};
    }
  }
  Unregister(endpoint_id);
  if (port < 1024 || port > 65535) return "invalid port";
  if (token.size() < 32) return "invalid token";
  const std::string error = impl_->Listen(port);
  if (!error.empty()) return error;
  {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    impl_->endpoints[endpoint_id] = Impl::Endpoint{port, token};
  }
  impl_->handlers[endpoint_id] = std::move(handler);
  return {};
}

void AgentServer::Unregister(int endpoint_id) {
  CEF_REQUIRE_UI_THREAD();
  int port = 0;
  bool port_still_used = false;
  {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    auto it = impl_->endpoints.find(endpoint_id);
    if (it == impl_->endpoints.end()) return;
    port = it->second.port;
    impl_->endpoints.erase(it);
    for (const auto& [id, e] : impl_->endpoints) port_still_used = port_still_used || e.port == port;
  }
  impl_->handlers.erase(endpoint_id);
  if (!port_still_used) impl_->CloseListener(port);
}

}  // namespace veyra::agent
