// One profile's MCP endpoint (AGT-001): the bridge between the process-wide HTTP listener (agent_server.h), the
// MCP protocol layer (core/mcp.h) and the profile's Connector. UI thread only.

#pragma once

#include <functional>
#include <memory>
#include <string>

#include "app/features/agent/agent_connector.h"
#include "app/features/agent/agent_server.h"
#include "app/features/agent/core/mcp.h"

namespace veyra::agent {

class Endpoint : public mcp::Backend {
 public:
  explicit Endpoint(std::shared_ptr<Connector> connector);
  ~Endpoint() override;

  // Starts serving on |port| with |token|. "" or the reason it failed.
  std::string Start(int port, const std::string& token);
  // Stops serving; every session ends.
  void Stop();
  bool running() const { return running_; }
  int port() const { return port_; }

  // Ends every session (clients must initialize again); the endpoint keeps listening.
  void EndSessions() { server_.EndAll(); }
  const mcp::Server& server() const { return server_; }

  // A session counts as active while a call runs or within kActiveMs of its last request.
  static constexpr int64_t kActiveMs = 60000;
  bool HasActiveSession(int64_t now_ms) const;

  // Called when sessions start or end (the feature updates the UI).
  std::function<void()> on_sessions_changed;

  // mcp::Backend
  std::string ToolsListJson() override;
  void CallTool(const mcp::Session& session, const std::string& name, const json::Value& args,
                std::function<void(CallOutcome)> done) override;
  std::string NewSessionId() override;
  std::string ServerVersion() override;
  std::string Instructions() override;
  void OnSessionStarted(const mcp::Session& session) override;
  void OnSessionEnded(const mcp::Session& session) override;

 private:
  void Handle(http::Request request, AgentServer::Reply reply);

  std::shared_ptr<Connector> connector_;
  mcp::Server server_{this};
  int id_;
  int port_ = 0;
  bool running_ = false;
  std::string tools_json_;  // cached tools/list
  std::shared_ptr<bool> alive_ = std::make_shared<bool>(true);
};

}  // namespace veyra::agent
