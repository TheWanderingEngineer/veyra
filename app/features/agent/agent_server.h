// The agent connector's HTTP listener (AGT-001), process-wide: one listening socket per port, bound to
// 127.0.0.1 only, shared by the profiles that enabled the connector on that port (each has its own token; the
// token picks the profile). Connections run on their own threads (at most kMaxConnections); every request goes
// through the gate (core/http.h: loopback peer, Host, no Origin, bearer token, path, method, size) on that
// thread, then to the profile's handler on the UI thread; the thread waits for the reply (up to kReplyTimeoutMs).

#pragma once

#include <functional>
#include <string>

#include "app/features/agent/core/http.h"

namespace veyra::agent {

class AgentServer {
 public:
  // Waits this long for the UI thread's answer (approval cards wait up to 120 s inside).
  static constexpr int kReplyTimeoutMs = 180000;
  static constexpr int kMaxConnections = 16;

  static AgentServer& Get();

  using Reply = std::function<void(http::Response)>;          // any thread, at most once
  using Handler = std::function<void(http::Request, Reply)>;  // runs on the UI thread

  // UI thread. Serves |token| on 127.0.0.1:|port| with |handler|. Returns "" or why it could not listen
  // ("port 47615 is in use by another program").
  std::string Register(int endpoint_id, int port, const std::string& token, Handler handler);
  // UI thread. Stops serving the endpoint (closes the port when it was the last one there).
  void Unregister(int endpoint_id);

  struct Impl;

 private:
  AgentServer();
  Impl* impl_;
};

}  // namespace veyra::agent
