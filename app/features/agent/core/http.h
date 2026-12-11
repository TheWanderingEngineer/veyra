// The agent connector's HTTP layer (AGT-001/002; CEF-free, unit tested): a strict, bounded HTTP/1.1 request
// parser and the checks every request passes before anything else runs:
//   - the peer is loopback (the socket binds 127.0.0.1 only; checked again per connection)
//   - Host is 127.0.0.1:<port> or localhost:<port> (DNS rebinding: a page on evil.example resolving to
//     127.0.0.1 sends Host: evil.example)
//   - no Origin header, or "null" is refused too (any web page's fetch/XHR/form sends Origin on POST; MCP clients
//     do not): 403
//   - Authorization: Bearer <token>, compared in constant time: 401
//   - only /mcp: 404; POST (JSON-RPC), GET (405: no server-initiated stream), DELETE (end the session)
//   - Content-Type application/json for POST: 415 (blocks "simple" cross-site form posts as a second line)
//   - bodies up to 1 MiB with Content-Length (no chunked uploads): 413 / 411

#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace veyra::agent::http {

inline constexpr size_t kMaxHeaderBytes = 16 * 1024;
inline constexpr size_t kMaxBodyBytes = 1024 * 1024;
inline constexpr char kPath[] = "/mcp";

struct Request {
  std::string method;
  std::string target;  // path (+ query)
  std::vector<std::pair<std::string, std::string>> headers;  // names lowercased, values trimmed
  std::string body;
  bool keep_alive = true;

  // First value of a header (name lowercase), or nullopt.
  std::optional<std::string> Header(std::string_view name) const;
  size_t HeaderCount(std::string_view name) const;
};

struct Response {
  int status = 200;
  std::vector<std::pair<std::string, std::string>> headers;
  std::string body;
  // The wire bytes (status line, headers incl. Content-Length, Connection, body).
  std::string Serialize(bool keep_alive) const;
};

// Incremental parser for one request on a connection.
class Parser {
 public:
  enum class State { kNeedMore, kDone, kError };
  // Appends bytes; returns the state. On kDone, request() holds the request and leftover() any bytes of the next
  // one (pipelining). On kError, error_status() is the HTTP status to answer (400, 411, 413, 431, 501, 505).
  State Feed(std::string_view bytes);
  const Request& request() const { return request_; }
  std::string leftover() const { return buffer_.substr(consumed_); }
  int error_status() const { return error_status_; }

 private:
  State Fail(int status) {
    error_status_ = status;
    state_ = State::kError;
    return state_;
  }
  State ParseHead(size_t head_end);

  std::string buffer_;
  Request request_;
  State state_ = State::kNeedMore;
  bool head_done_ = false;
  size_t body_start_ = 0;
  size_t content_length_ = 0;
  size_t consumed_ = 0;
  int error_status_ = 0;
};

// Checks a parsed request against the gate above. Returns nullopt if it may proceed, else the response to send.
// |port|: the port the server listens on; |token_ok| decides a presented bearer token (constant-time compare).
struct GateConfig {
  int port = 0;
};
template <typename TokenOk>
std::optional<Response> Gate(const Request& r, const GateConfig& config, TokenOk token_ok);

bool IsAllowedHost(std::string_view host, int port);
// Extracts the token of "Bearer <token>" (scheme case-insensitive); empty if malformed.
std::string BearerToken(std::string_view authorization);
bool ConstantTimeEquals(std::string_view a, std::string_view b);

Response JsonResponse(int status, std::string body);
Response TextResponse(int status, std::string_view message);

// ---- Template implementation.

std::optional<Response> GateBeforeAuth(const Request& r, const GateConfig& config);
std::optional<Response> GateAfterAuth(const Request& r);
Response Unauthorized();

template <typename TokenOk>
std::optional<Response> Gate(const Request& r, const GateConfig& config, TokenOk token_ok) {
  if (std::optional<Response> early = GateBeforeAuth(r, config)) return early;
  if (r.HeaderCount("authorization") != 1) return Unauthorized();
  const std::string token = BearerToken(*r.Header("authorization"));
  if (token.empty() || !token_ok(token)) return Unauthorized();
  return GateAfterAuth(r);
}

}  // namespace veyra::agent::http
