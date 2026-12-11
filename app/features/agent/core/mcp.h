// The MCP protocol layer of the agent connector (AGT-001; CEF-free, unit tested): JSON-RPC 2.0 over MCP
// "Streamable HTTP", dual-era:
//   - modern (2026-07-28, stateless): every request carries _meta io.modelcontextprotocol/protocolVersion and
//     the MCP-Protocol-Version / Mcp-Method / Mcp-Name headers (checked against the body: -32020 HeaderMismatch);
//     server/discover, tools/list, tools/call; results carry resultType and _meta serverInfo; unknown methods
//     are HTTP 404 + -32601; unsupported versions -32022 with the supported list.
//   - legacy (2025-11-25 / 2025-06-18 / 2025-03-26): initialize handshake, Mcp-Session-Id sessions, ping,
//     tools/list, tools/call, DELETE ends a session.
// Requests are answered with application/json (no SSE streams); notifications get 202.
//
// The transport (agent_server.cc) has already checked host, origin and token (core/http.h) before a body gets
// here; this layer checks everything inside the body.

#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>

#include "app/features/agent/core/json_write.h"

namespace veyra::agent::mcp {

inline constexpr char kModernVersion[] = "2026-07-28";
inline constexpr char kLatestLegacyVersion[] = "2025-11-25";
bool IsModernVersion(std::string_view version);
bool IsLegacyVersion(std::string_view version);
inline bool IsSupportedVersion(std::string_view v) { return IsModernVersion(v) || IsLegacyVersion(v); }
// "=?base64?...?=" header values decoded (Mcp-Name); other values unchanged. nullopt if the encoding is bad.
std::optional<std::string> DecodeHeaderValue(std::string_view value);

// JSON-RPC error codes.
inline constexpr int kParseError = -32700;
inline constexpr int kInvalidRequest = -32600;
inline constexpr int kMethodNotFound = -32601;
inline constexpr int kInvalidParams = -32602;
inline constexpr int kInternalError = -32603;
inline constexpr int kHeaderMismatch = -32020;
inline constexpr int kUnsupportedVersion = -32022;

struct Message {
  enum class Kind { kRequest, kNotification, kResponse, kInvalid };
  Kind kind = Kind::kInvalid;
  std::string id_json;  // The request id as JSON text ("1", "\"abc\""); "null" when unknown.
  std::string method;
  json::Value params;  // Object (empty object when absent).
  std::string error;   // kInvalid: why.
};
Message ParseMessage(const json::Value& v);

std::string ResultJson(const std::string& id_json, const std::string& result_json);
std::string ErrorJson(const std::string& id_json, int code, const std::string& message);

struct Session {
  std::string id;
  std::string client_name;     // clientInfo.name (cut to 64 bytes)
  std::string client_title;    // clientInfo.title, if any
  std::string client_version;
  std::string protocol;
  bool initialized = false;    // notifications/initialized arrived
  bool modern = false;         // a stateless 2026-07-28 client (tracked by its clientInfo for the UI only)
  int64_t created_ms = 0;
  int64_t last_ms = 0;
};

// What the protocol layer needs from Veyra.
class Backend {
 public:
  virtual ~Backend() = default;
  struct CallOutcome {
    bool rpc_error = false;
    int code = 0;
    std::string message;
    std::string result_json;  // CallToolResult object
  };
  virtual std::string ToolsListJson() = 0;  // the "tools" array
  virtual void CallTool(const Session& session, const std::string& name, const json::Value& args,
                        std::function<void(CallOutcome)> done) = 0;
  virtual std::string NewSessionId() = 0;
  virtual std::string ServerVersion() = 0;
  virtual std::string Instructions() = 0;
  virtual void OnSessionStarted(const Session& session) {}
  virtual void OnSessionEnded(const Session& session) {}
};

class Server {
 public:
  explicit Server(Backend* backend) : backend_(backend) {}

  struct Post {
    std::string body;
    std::optional<std::string> session_id;        // Mcp-Session-Id header
    std::optional<std::string> protocol_version;  // MCP-Protocol-Version header
    std::optional<std::string> method;            // Mcp-Method header
    std::optional<std::string> name;              // Mcp-Name header
  };
  struct Reply {
    int status = 200;
    std::string body;               // JSON, or empty for 202
    std::string session_id_header;  // set on initialize
  };
  // |done| runs exactly once (synchronously, or later for tools/call).
  void HandlePost(const Post& post, int64_t now_ms, std::function<void(Reply)> done);
  // DELETE with Mcp-Session-Id: ends the session. 200, or 404 if unknown, 400 if absent.
  int HandleDelete(const std::optional<std::string>& session_id);

  // Ends every session (Stop, disabled): clients must initialize again.
  void EndAll();
  const std::map<std::string, Session>& sessions() const { return sessions_; }

  static constexpr size_t kMaxSessions = 16;

 private:
  void HandleModern(const Message& m, const Post& post, int64_t now_ms, std::function<void(Reply)> done);
  Session& Track(Session s);
  std::string ServerInfoMeta() const;

  Backend* backend_;
  std::map<std::string, Session> sessions_;
};

// One message of the stdio transport: newline-delimited JSON, so a message must not contain a raw line break.
// Raw CR / LF in valid JSON can only be whitespace between tokens (inside strings they are escaped), so they become
// spaces. The stdio shim (agent_stdio.cc) writes every reply through this.
std::string StdioLine(std::string_view json);

}  // namespace veyra::agent::mcp
