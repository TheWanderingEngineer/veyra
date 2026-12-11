#include "app/features/agent/core/mcp.h"

#include <utility>

namespace veyra::agent::mcp {

namespace {

std::string Cut(std::string s, size_t max) {
  json::TruncateUtf8(&s, max);
  return s;
}

std::string StringMember(const json::Value& obj, std::string_view key) {
  const json::Value* v = obj.Find(key);
  return v && v->is_string() ? v->string : std::string();
}

}  // namespace

bool IsModernVersion(std::string_view version) { return version == kModernVersion; }

bool IsLegacyVersion(std::string_view version) {
  return version == "2025-11-25" || version == "2025-06-18" || version == "2025-03-26";
}

std::optional<std::string> DecodeHeaderValue(std::string_view value) {
  constexpr std::string_view kPrefix = "=?base64?", kSuffix = "?=";
  if (value.size() < kPrefix.size() + kSuffix.size() || value.substr(0, kPrefix.size()) != kPrefix ||
      value.substr(value.size() - kSuffix.size()) != kSuffix) {
    return std::string(value);
  }
  std::string_view b64 = value.substr(kPrefix.size(), value.size() - kPrefix.size() - kSuffix.size());
  auto index = [](char c) -> int {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
  };
  std::string out;
  unsigned buffer = 0;
  int bits = 0;
  size_t pad = 0;
  for (char c : b64) {
    if (c == '=') {
      ++pad;
      continue;
    }
    if (pad) return std::nullopt;  // Data after padding.
    const int v = index(c);
    if (v < 0) return std::nullopt;
    buffer = (buffer << 6) | static_cast<unsigned>(v);
    bits += 6;
    if (bits >= 8) {
      bits -= 8;
      out.push_back(static_cast<char>((buffer >> bits) & 0xFF));
    }
  }
  if (pad > 2) return std::nullopt;
  return out;
}

Message ParseMessage(const json::Value& v) {
  Message m;
  m.params.type = json::Value::Type::kObject;
  if (!v.is_object()) {
    m.error = "a JSON-RPC message must be an object";
    return m;
  }
  const json::Value* jsonrpc = v.Find("jsonrpc");
  const json::Value* id = v.Find("id");
  const json::Value* method = v.Find("method");
  if (id) {
    if (id->is_string() || (id->type == json::Value::Type::kNumber && id->integer)) {
      m.id_json = json::Write(*id);
    } else {
      m.id_json = "null";
      m.error = "id must be a string or an integer";
      return m;
    }
  } else {
    m.id_json = "null";
  }
  if (!jsonrpc || !jsonrpc->is_string() || jsonrpc->string != "2.0") {
    m.error = "jsonrpc must be \"2.0\"";
    return m;
  }
  if (!method) {
    // A response from the client (to a server request; we never send any): accepted and ignored.
    if (id && (v.Find("result") || v.Find("error"))) {
      m.kind = Message::Kind::kResponse;
      return m;
    }
    m.error = "missing method";
    return m;
  }
  if (!method->is_string() || method->string.empty() || method->string.size() > 128) {
    m.error = "method must be a string";
    return m;
  }
  m.method = method->string;
  if (const json::Value* params = v.Find("params")) {
    if (!params->is_object()) {
      m.error = "params must be an object";
      return m;
    }
    m.params = *params;
  }
  m.kind = id ? Message::Kind::kRequest : Message::Kind::kNotification;
  return m;
}

std::string ResultJson(const std::string& id_json, const std::string& result_json) {
  return "{\"jsonrpc\":\"2.0\",\"id\":" + id_json + ",\"result\":" + result_json + "}";
}

std::string ErrorJson(const std::string& id_json, int code, const std::string& message) {
  return "{\"jsonrpc\":\"2.0\",\"id\":" + id_json + ",\"error\":{\"code\":" + std::to_string(code) +
         ",\"message\":" + json::Quote(message) + "}}";
}

void Server::HandlePost(const Post& post, int64_t now_ms, std::function<void(Reply)> done) {
  auto reply = [&](int status, std::string body) {
    Reply r;
    r.status = status;
    r.body = std::move(body);
    done(std::move(r));
  };
  std::string parse_error;
  std::optional<json::Value> v = json::Parse(post.body, &parse_error);
  if (!v) return reply(400, ErrorJson("null", kParseError, "Parse error: " + parse_error));
  if (v->type == json::Value::Type::kArray) {
    return reply(400, ErrorJson("null", kInvalidRequest, "Batches are not supported"));
  }
  Message m = ParseMessage(*v);
  if (m.kind == Message::Kind::kInvalid) return reply(400, ErrorJson(m.id_json, kInvalidRequest, m.error));

  // initialize: a new session.
  if (m.kind == Message::Kind::kRequest && m.method == "initialize") {
    const std::string requested = StringMember(m.params, "protocolVersion");
    Session s;
    s.id = backend_->NewSessionId();
    s.protocol = IsLegacyVersion(requested) ? requested : kLatestLegacyVersion;
    if (const json::Value* info = m.params.Find("clientInfo"); info && info->is_object()) {
      s.client_name = Cut(StringMember(*info, "name"), 64);
      s.client_title = Cut(StringMember(*info, "title"), 64);
      s.client_version = Cut(StringMember(*info, "version"), 32);
    }
    if (s.client_name.empty()) s.client_name = "MCP client";
    s.created_ms = s.last_ms = now_ms;
    Track(s);
    const std::string result =
        "{\"protocolVersion\":" + json::Quote(s.protocol) +
        ",\"capabilities\":{\"tools\":{\"listChanged\":false}},\"serverInfo\":{\"name\":\"veyra\",\"title\":"
        "\"Veyra\",\"version\":" +
        json::Quote(backend_->ServerVersion()) + "},\"instructions\":" + json::Quote(backend_->Instructions()) + "}";
    Reply r;
    r.status = 200;
    r.body = ResultJson(m.id_json, result);
    r.session_id_header = s.id;
    return done(std::move(r));
  }

  // Modern (stateless) requests: per-request metadata.
  const json::Value* meta = m.params.Find("_meta");
  const json::Value* meta_version =
      meta && meta->is_object() ? meta->Find("io.modelcontextprotocol/protocolVersion") : nullptr;
  if (meta_version || (post.protocol_version && !IsLegacyVersion(*post.protocol_version) && !post.session_id)) {
    return HandleModern(m, post, now_ms, std::move(done));
  }

  // Everything else belongs to a (legacy) session.
  if (!post.session_id) {
    return reply(400, ErrorJson(m.id_json, kInvalidRequest, "Missing Mcp-Session-Id: call initialize first"));
  }
  auto it = sessions_.find(*post.session_id);
  if (it == sessions_.end()) {
    return reply(404, ErrorJson(m.id_json, kInvalidRequest, "Unknown or ended session: initialize again"));
  }
  if (post.protocol_version && !IsLegacyVersion(*post.protocol_version)) {
    return reply(400, ErrorJson(m.id_json, kInvalidRequest, "Unsupported MCP-Protocol-Version"));
  }
  Session& session = it->second;
  session.last_ms = now_ms;

  if (m.kind == Message::Kind::kResponse) return reply(202, {});
  if (m.kind == Message::Kind::kNotification) {
    if (m.method == "notifications/initialized") session.initialized = true;
    // notifications/cancelled and others: nothing to do (calls finish or time out on their own).
    return reply(202, {});
  }

  if (m.method == "ping") return reply(200, ResultJson(m.id_json, "{}"));
  if (m.method == "tools/list") {
    return reply(200, ResultJson(m.id_json, "{\"tools\":" + backend_->ToolsListJson() + "}"));
  }
  if (m.method == "tools/call") {
    const json::Value* name = m.params.Find("name");
    if (!name || !name->is_string() || name->string.empty()) {
      return reply(200, ErrorJson(m.id_json, kInvalidParams, "tools/call needs params.name"));
    }
    json::Value args;
    args.type = json::Value::Type::kObject;
    if (const json::Value* a = m.params.Find("arguments")) {
      if (a->type != json::Value::Type::kNull && !a->is_object()) {
        return reply(200, ErrorJson(m.id_json, kInvalidParams, "params.arguments must be an object"));
      }
      if (a->is_object()) args = *a;
    }
    const std::string id_json = m.id_json;
    backend_->CallTool(session, name->string, args, [id_json, done](Backend::CallOutcome o) {
      Reply r;
      r.status = 200;
      r.body = o.rpc_error ? ErrorJson(id_json, o.code, o.message) : ResultJson(id_json, o.result_json);
      done(std::move(r));
    });
    return;
  }
  return reply(200, ErrorJson(m.id_json, kMethodNotFound, "Method not found: " + m.method));
}

Session& Server::Track(Session s) {
  // At most kMaxSessions: the one used least recently goes.
  while (sessions_.size() >= kMaxSessions) {
    auto oldest = sessions_.begin();
    for (auto it = sessions_.begin(); it != sessions_.end(); ++it) {
      if (it->second.last_ms < oldest->second.last_ms) oldest = it;
    }
    backend_->OnSessionEnded(oldest->second);
    sessions_.erase(oldest);
  }
  const std::string id = s.id;
  sessions_[id] = std::move(s);
  backend_->OnSessionStarted(sessions_[id]);
  return sessions_[id];
}

std::string Server::ServerInfoMeta() const {
  return "{\"io.modelcontextprotocol/serverInfo\":{\"name\":\"veyra\",\"title\":\"Veyra\",\"version\":" +
         json::Quote(backend_->ServerVersion()) + "}}";
}

void Server::HandleModern(const Message& m, const Post& post, int64_t now_ms, std::function<void(Reply)> done) {
  auto reply = [&](int status, std::string body) {
    Reply r;
    r.status = status;
    r.body = std::move(body);
    done(std::move(r));
  };
  const json::Value* meta = m.params.Find("_meta");
  const json::Value* meta_version =
      meta && meta->is_object() ? meta->Find("io.modelcontextprotocol/protocolVersion") : nullptr;
  if (m.kind != Message::Kind::kRequest) return reply(202, {});
  // Header checks (the headers mirror the body).
  if (!post.protocol_version) {
    return reply(400, ErrorJson(m.id_json, kHeaderMismatch, "Header mismatch: MCP-Protocol-Version is missing"));
  }
  if (meta_version && (!meta_version->is_string() || meta_version->string != *post.protocol_version)) {
    return reply(400, ErrorJson(m.id_json, kHeaderMismatch,
                                "Header mismatch: MCP-Protocol-Version does not match _meta protocolVersion"));
  }
  if (!IsModernVersion(*post.protocol_version)) {
    return reply(400, "{\"jsonrpc\":\"2.0\",\"id\":" + m.id_json + ",\"error\":{\"code\":" +
                          std::to_string(kUnsupportedVersion) +
                          ",\"message\":\"Unsupported protocol version\",\"data\":{\"supported\":[\"" +
                          std::string(kModernVersion) + "\",\"2025-11-25\",\"2025-06-18\",\"2025-03-26\"],"
                          "\"requested\":" + json::Quote(*post.protocol_version) + "}}}");
  }
  if (!post.method || *post.method != m.method) {
    return reply(400, ErrorJson(m.id_json, kHeaderMismatch, "Header mismatch: Mcp-Method must equal the method"));
  }
  const json::Value* name = m.params.Find("name");
  if (m.method == "tools/call") {
    const std::optional<std::string> header_name = post.name ? DecodeHeaderValue(*post.name) : std::nullopt;
    if (!header_name || !name || !name->is_string() || *header_name != name->string) {
      return reply(400, ErrorJson(m.id_json, kHeaderMismatch, "Header mismatch: Mcp-Name must equal params.name"));
    }
  }
  // The client, for the UI (stateless: tracked by its self-reported clientInfo name).
  Session client;
  if (const json::Value* info = meta && meta->is_object() ? meta->Find("io.modelcontextprotocol/clientInfo") : nullptr;
      info && info->is_object()) {
    client.client_name = Cut(StringMember(*info, "name"), 64);
    client.client_title = Cut(StringMember(*info, "title"), 64);
    client.client_version = Cut(StringMember(*info, "version"), 32);
  }
  if (client.client_name.empty()) client.client_name = "MCP client";
  client.id = "client:" + client.client_name;
  client.protocol = kModernVersion;
  client.modern = true;
  client.initialized = true;
  auto it = sessions_.find(client.id);
  if (it == sessions_.end()) {
    client.created_ms = client.last_ms = now_ms;
    Track(client);
    it = sessions_.find(client.id);
  }
  it->second.last_ms = now_ms;
  const Session& session = it->second;

  const std::string complete = "\"resultType\":\"complete\",\"_meta\":" + ServerInfoMeta();
  if (m.method == "server/discover") {
    return reply(200, ResultJson(m.id_json, "{" + complete + ",\"supportedVersions\":[\"" +
                                                std::string(kModernVersion) +
                                                "\",\"2025-11-25\",\"2025-06-18\",\"2025-03-26\"],"
                                                "\"capabilities\":{\"tools\":{}},\"instructions\":" +
                                                json::Quote(backend_->Instructions()) +
                                                ",\"ttlMs\":60000,\"cacheScope\":\"private\"}"));
  }
  if (m.method == "tools/list") {
    return reply(200, ResultJson(m.id_json, "{" + complete + ",\"tools\":" + backend_->ToolsListJson() +
                                                ",\"ttlMs\":60000,\"cacheScope\":\"private\"}"));
  }
  if (m.method == "tools/call") {
    json::Value args;
    args.type = json::Value::Type::kObject;
    if (const json::Value* a = m.params.Find("arguments")) {
      if (a->type != json::Value::Type::kNull && !a->is_object()) {
        return reply(200, ErrorJson(m.id_json, kInvalidParams, "params.arguments must be an object"));
      }
      if (a->is_object()) args = *a;
    }
    const std::string id_json = m.id_json;
    backend_->CallTool(session, name->string, args, [id_json, complete, done](Backend::CallOutcome o) {
      Reply r;
      r.status = 200;
      if (o.rpc_error) {
        r.body = ErrorJson(id_json, o.code, o.message);
      } else {
        // {"content":...} -> {"resultType":"complete","_meta":{...},"content":...}
        std::string result = o.result_json;
        if (result.size() >= 2 && result[0] == '{') result.insert(1, complete + ",");
        r.body = ResultJson(id_json, result);
      }
      done(std::move(r));
    });
    return;
  }
  // Unknown (also ping and initialize-era methods): HTTP 404 + Method not found.
  return reply(404, ErrorJson(m.id_json, kMethodNotFound, "Method not found: " + m.method));
}

int Server::HandleDelete(const std::optional<std::string>& session_id) {
  if (!session_id) return 400;
  auto it = sessions_.find(*session_id);
  if (it == sessions_.end()) return 404;
  backend_->OnSessionEnded(it->second);
  sessions_.erase(it);
  return 200;
}

void Server::EndAll() {
  std::map<std::string, Session> sessions;
  sessions.swap(sessions_);
  for (auto& [id, s] : sessions) backend_->OnSessionEnded(s);
}

std::string StdioLine(std::string_view json) {
  std::string out(json);
  for (char& c : out) {
    if (c == '\n' || c == '\r') c = ' ';
  }
  while (!out.empty() && out.back() == ' ') out.pop_back();
  return out;
}

}  // namespace veyra::agent::mcp
