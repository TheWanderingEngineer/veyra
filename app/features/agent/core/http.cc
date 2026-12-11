#include "app/features/agent/core/http.h"

#include <cctype>

namespace veyra::agent::http {

namespace {

std::string Lower(std::string_view s) {
  std::string out(s);
  for (char& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return out;
}

std::string_view Trim(std::string_view s) {
  while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) s.remove_prefix(1);
  while (!s.empty() && (s.back() == ' ' || s.back() == '\t')) s.remove_suffix(1);
  return s;
}

bool IsTokenChar(char c) {
  if (std::isalnum(static_cast<unsigned char>(c))) return true;
  switch (c) {
    case '!': case '#': case '$': case '%': case '&': case '\'': case '*': case '+': case '-': case '.':
    case '^': case '_': case '`': case '|': case '~':
      return true;
    default:
      return false;
  }
}

const char* Reason(int status) {
  switch (status) {
    case 200: return "OK";
    case 202: return "Accepted";
    case 204: return "No Content";
    case 400: return "Bad Request";
    case 401: return "Unauthorized";
    case 403: return "Forbidden";
    case 404: return "Not Found";
    case 405: return "Method Not Allowed";
    case 408: return "Request Timeout";
    case 411: return "Length Required";
    case 413: return "Content Too Large";
    case 415: return "Unsupported Media Type";
    case 429: return "Too Many Requests";
    case 431: return "Request Header Fields Too Large";
    case 500: return "Internal Server Error";
    case 501: return "Not Implemented";
    case 503: return "Service Unavailable";
    case 505: return "HTTP Version Not Supported";
    default: return "Status";
  }
}

}  // namespace

std::optional<std::string> Request::Header(std::string_view name) const {
  for (const auto& [k, v] : headers) {
    if (k == name) return v;
  }
  return std::nullopt;
}

size_t Request::HeaderCount(std::string_view name) const {
  size_t n = 0;
  for (const auto& [k, v] : headers) n += k == name;
  return n;
}

std::string Response::Serialize(bool keep_alive) const {
  std::string out = "HTTP/1.1 " + std::to_string(status) + " " + Reason(status) + "\r\n";
  for (const auto& [k, v] : headers) out += k + ": " + v + "\r\n";
  out += "Content-Length: " + std::to_string(body.size()) + "\r\n";
  out += "Cache-Control: no-store\r\n";
  out += "X-Content-Type-Options: nosniff\r\n";
  out += keep_alive ? "Connection: keep-alive\r\n" : "Connection: close\r\n";
  out += "\r\n";
  out += body;
  return out;
}

Parser::State Parser::Feed(std::string_view bytes) {
  if (state_ != State::kNeedMore) return state_;
  buffer_.append(bytes.data(), bytes.size());
  if (!head_done_) {
    const size_t end = buffer_.find("\r\n\r\n");
    if (end == std::string::npos) {
      if (buffer_.size() > kMaxHeaderBytes) return Fail(431);
      return State::kNeedMore;
    }
    if (end + 4 > kMaxHeaderBytes) return Fail(431);
    if (ParseHead(end) == State::kError) return state_;
    head_done_ = true;
    body_start_ = end + 4;
  }
  if (buffer_.size() - body_start_ < content_length_) {
    if (buffer_.size() - body_start_ > kMaxBodyBytes) return Fail(413);
    return State::kNeedMore;
  }
  request_.body = buffer_.substr(body_start_, content_length_);
  consumed_ = body_start_ + content_length_;
  state_ = State::kDone;
  return state_;
}

Parser::State Parser::ParseHead(size_t head_end) {
  std::string_view head(buffer_.data(), head_end);
  size_t line_end = head.find("\r\n");
  std::string_view line = head.substr(0, line_end);
  // Request line: METHOD SP target SP HTTP/1.x
  const size_t sp1 = line.find(' ');
  const size_t sp2 = sp1 == std::string_view::npos ? sp1 : line.find(' ', sp1 + 1);
  if (sp1 == std::string_view::npos || sp2 == std::string_view::npos || line.find(' ', sp2 + 1) != line.npos) {
    return Fail(400);
  }
  request_.method = std::string(line.substr(0, sp1));
  request_.target = std::string(line.substr(sp1 + 1, sp2 - sp1 - 1));
  const std::string_view version = line.substr(sp2 + 1);
  if (request_.method.empty() || request_.target.empty() || request_.target[0] != '/') return Fail(400);
  for (char c : request_.method) {
    if (!IsTokenChar(c)) return Fail(400);
  }
  for (char c : request_.target) {
    if (static_cast<unsigned char>(c) <= 0x20 || c == 0x7f) return Fail(400);
  }
  if (version == "HTTP/1.1") {
    request_.keep_alive = true;
  } else if (version == "HTTP/1.0") {
    request_.keep_alive = false;
  } else {
    return Fail(505);
  }
  // Headers.
  std::optional<size_t> content_length;
  size_t pos = line_end == std::string_view::npos ? head.size() : line_end + 2;
  while (pos < head.size()) {
    size_t eol = head.find("\r\n", pos);
    if (eol == std::string_view::npos) eol = head.size();
    std::string_view h = head.substr(pos, eol - pos);
    pos = eol + 2;
    if (h.empty()) continue;
    if (h[0] == ' ' || h[0] == '\t') return Fail(400);  // Obsolete line folding.
    const size_t colon = h.find(':');
    if (colon == std::string_view::npos || colon == 0) return Fail(400);
    for (char c : h.substr(0, colon)) {
      if (!IsTokenChar(c)) return Fail(400);
    }
    std::string name = Lower(h.substr(0, colon));
    std::string_view value = Trim(h.substr(colon + 1));
    for (char c : value) {
      if ((static_cast<unsigned char>(c) < 0x20 && c != '\t') || c == 0x7f) return Fail(400);
    }
    if (request_.headers.size() >= 64) return Fail(431);
    if (name == "transfer-encoding") return Fail(501);  // No chunked bodies.
    if (name == "content-length") {
      if (value.empty() || value.size() > 9) return Fail(value.size() > 9 ? 413 : 400);
      size_t n = 0;
      for (char c : value) {
        if (c < '0' || c > '9') return Fail(400);
        n = n * 10 + static_cast<size_t>(c - '0');
      }
      if (content_length && *content_length != n) return Fail(400);
      content_length = n;
    }
    if (name == "connection") {
      const std::string v = Lower(value);
      if (v.find("close") != std::string::npos) request_.keep_alive = false;
      if (v.find("keep-alive") != std::string::npos && version == "HTTP/1.0") request_.keep_alive = true;
    }
    request_.headers.emplace_back(std::move(name), std::string(value));
  }
  if (content_length && *content_length > kMaxBodyBytes) return Fail(413);
  if (request_.method == "POST" && !content_length) return Fail(411);
  content_length_ = content_length.value_or(0);
  return State::kNeedMore;
}

bool IsAllowedHost(std::string_view host, int port) {
  const std::string h = Lower(host);
  const std::string p = ":" + std::to_string(port);
  return h == "127.0.0.1" + p || h == "localhost" + p;
}

std::string BearerToken(std::string_view authorization) {
  std::string_view v = Trim(authorization);
  if (v.size() < 8 || Lower(v.substr(0, 7)) != "bearer ") return {};
  std::string_view token = Trim(v.substr(7));
  if (token.empty() || token.size() > 256) return {};
  for (char c : token) {
    if (static_cast<unsigned char>(c) <= 0x20 || c == 0x7f) return {};
  }
  return std::string(token);
}

bool ConstantTimeEquals(std::string_view a, std::string_view b) {
  // Length is not secret (tokens have a fixed length); the contents are compared without early exit.
  if (a.size() != b.size()) return false;
  unsigned char diff = 0;
  for (size_t i = 0; i < a.size(); ++i) diff |= static_cast<unsigned char>(a[i] ^ b[i]);
  return diff == 0;
}

Response JsonResponse(int status, std::string body) {
  Response r;
  r.status = status;
  r.headers.emplace_back("Content-Type", "application/json");
  r.body = std::move(body);
  return r;
}

Response TextResponse(int status, std::string_view message) {
  Response r;
  r.status = status;
  r.headers.emplace_back("Content-Type", "text/plain; charset=utf-8");
  r.body = std::string(message) + "\n";
  return r;
}

Response Unauthorized() {
  Response r = TextResponse(401, "Missing or wrong token: Veyra -> Settings -> Claude & agents shows the setup.");
  r.headers.emplace_back("WWW-Authenticate", "Bearer realm=\"veyra\"");
  return r;
}

std::optional<Response> GateBeforeAuth(const Request& r, const GateConfig& config) {
  // DNS rebinding: only the loopback names, with our port.
  if (r.HeaderCount("host") != 1 || !IsAllowedHost(*r.Header("host"), config.port)) {
    return TextResponse(403, "Forbidden host");
  }
  // Web pages (CSRF / rebinding): every browser request that could reach us carries Origin on POST/DELETE;
  // MCP clients do not send one. Any Origin (also "null") is refused.
  if (r.HeaderCount("origin") > 0) return TextResponse(403, "Requests from web pages are not allowed");
  const std::string path = r.target.substr(0, r.target.find('?'));
  if (path != kPath) return TextResponse(404, "Not found: the MCP endpoint is /mcp");
  if (r.method != "POST" && r.method != "GET" && r.method != "DELETE") {
    Response resp = TextResponse(405, "Method not allowed");
    resp.headers.emplace_back("Allow", "POST, DELETE");
    return resp;
  }
  return std::nullopt;
}

std::optional<Response> GateAfterAuth(const Request& r) {
  if (r.method == "GET") {
    // No server-initiated SSE stream (MCP Streamable HTTP allows 405 here).
    Response resp = TextResponse(405, "This server does not offer a GET stream");
    resp.headers.emplace_back("Allow", "POST, DELETE");
    return resp;
  }
  if (r.method == "POST") {
    const std::string type = Lower(r.Header("content-type").value_or(""));
    if (type.rfind("application/json", 0) != 0) return TextResponse(415, "Content-Type must be application/json");
  }
  return std::nullopt;
}

}  // namespace veyra::agent::http
