// Covers: AGT-001 (MCP over Streamable HTTP, dual-era: 2026-07-28 stateless + initialize-based sessions),
// AGT-002 (HTTP gate: loopback Host only, no Origin, bearer token in constant time, path, method, sizes).

#include <string>
#include <vector>

#include "app/features/agent/core/http.h"
#include "app/features/agent/core/mcp.h"
#include "tests/gtest/include/gtest/gtest.h"

namespace veyra::agent {
namespace {

// ---- HTTP parser

http::Parser::State ParseAll(http::Parser* p, const std::string& raw) { return p->Feed(raw); }

std::string Req(const std::string& method, const std::string& headers, const std::string& body = {}) {
  std::string r = method + " /mcp HTTP/1.1\r\n" + headers;
  if (method == "POST") r += "Content-Length: " + std::to_string(body.size()) + "\r\n";
  return r + "\r\n" + body;
}

constexpr char kGood[] =
    "Host: 127.0.0.1:47615\r\nAuthorization: Bearer secret-token-0123456789abcdef0123456789\r\n"
    "Content-Type: application/json\r\n";

TEST(AgentHttp, ParsesARequestInPieces) {
  http::Parser p;
  const std::string raw = Req("POST", kGood, "{\"a\":1}");
  EXPECT_EQ(p.Feed(raw.substr(0, 10)), http::Parser::State::kNeedMore);
  EXPECT_EQ(p.Feed(raw.substr(10)), http::Parser::State::kDone);
  EXPECT_EQ(p.request().method, "POST");
  EXPECT_EQ(p.request().target, "/mcp");
  EXPECT_EQ(p.request().body, "{\"a\":1}");
  EXPECT_EQ(p.request().Header("host"), "127.0.0.1:47615");
  EXPECT_TRUE(p.request().keep_alive);
}

TEST(AgentHttp, KeepsPipelinedBytes) {
  http::Parser p;
  const std::string one = Req("POST", kGood, "{}");
  EXPECT_EQ(p.Feed(one + "GET /x"), http::Parser::State::kDone);
  EXPECT_EQ(p.leftover(), "GET /x");
}

TEST(AgentHttp, RefusesMalformedAndOversized) {
  struct Case {
    std::string raw;
    int status;
  };
  const std::vector<Case> cases = {
      {"POST /mcp HTTP/1.1\r\nHost: a\r\n\r\n", 411},                          // no length
      {"POST /mcp HTTP/1.1\r\nTransfer-Encoding: chunked\r\n\r\n", 501},       // chunked
      {"POST /mcp HTTP/1.1\r\nContent-Length: 2000000\r\n\r\n", 413},          // > 1 MiB
      {"POST /mcp HTTP/1.1\r\nContent-Length: 1\r\nContent-Length: 2\r\n\r\n", 400},
      {"POST /mcp HTTP/2\r\n\r\n", 505},
      {"POST  /mcp HTTP/1.1\r\n\r\n", 400},
      {"POST mcp HTTP/1.1\r\n\r\n", 400},
      {"GET /mcp HTTP/1.1\r\n folded\r\n\r\n", 400},
      {"GET /mcp HTTP/1.1\r\nBad Header: x\r\n\r\n", 400},
      {"GET /mcp HTTP/1.1\r\nX: a\x01b\r\n\r\n", 400},
      {"GET /mcp HTTP/1.1\r\nX: " + std::string(20000, 'a') + "\r\n\r\n", 431},
  };
  for (const Case& c : cases) {
    http::Parser p;
    EXPECT_EQ(ParseAll(&p, c.raw), http::Parser::State::kError) << c.raw.substr(0, 60);
    EXPECT_EQ(p.error_status(), c.status) << c.raw.substr(0, 60);
  }
  http::Parser endless;
  EXPECT_EQ(endless.Feed(std::string(20000, 'a')), http::Parser::State::kError);
  EXPECT_EQ(endless.error_status(), 431);
}

std::optional<http::Response> GateOf(const std::string& raw, const std::string& token = "secret-token-0123456789abcdef0123456789") {
  http::Parser p;
  EXPECT_EQ(p.Feed(raw), http::Parser::State::kDone) << raw.substr(0, 80);
  return http::Gate(p.request(), http::GateConfig{47615},
                    [&](const std::string& t) { return http::ConstantTimeEquals(t, token); });
}

TEST(AgentHttp, GateLetsAGoodRequestThrough) {
  EXPECT_FALSE(GateOf(Req("POST", kGood, "{}")));
  EXPECT_FALSE(GateOf(Req("POST",
                          "Host: localhost:47615\r\nauthorization: bearer secret-token-0123456789abcdef0123456789\r\n"
                          "Content-Type: application/json; charset=utf-8\r\n",
                          "{}")));
  EXPECT_FALSE(GateOf(Req("DELETE", "Host: 127.0.0.1:47615\r\nAuthorization: Bearer "
                                    "secret-token-0123456789abcdef0123456789\r\n")));
}

int StatusOf(const std::optional<http::Response>& r) { return r ? r->status : 0; }

TEST(AgentHttp, GateRefusesWebPagesAndRebinding) {
  // DNS rebinding: a page on another name.
  EXPECT_EQ(StatusOf(GateOf(Req("POST",
                                "Host: evil.example:47615\r\nAuthorization: Bearer "
                                "secret-token-0123456789abcdef0123456789\r\nContent-Type: application/json\r\n",
                                "{}"))),
            403);
  EXPECT_EQ(StatusOf(GateOf(Req("POST",
                                "Host: 127.0.0.1:80\r\nAuthorization: Bearer "
                                "secret-token-0123456789abcdef0123456789\r\nContent-Type: application/json\r\n",
                                "{}"))),
            403);
  // Two Host headers.
  EXPECT_EQ(StatusOf(GateOf(Req("POST", std::string("Host: 127.0.0.1:47615\r\n") + kGood, "{}"))), 403);
  // Any Origin, even "null" (sandboxed iframes, file pages).
  for (const char* origin : {"https://evil.example", "null", "http://127.0.0.1:47615"}) {
    EXPECT_EQ(StatusOf(GateOf(Req("POST", std::string(kGood) + "Origin: " + origin + "\r\n", "{}"))), 403) << origin;
  }
  // A "simple" cross-site form post (text/plain) is refused even with a token.
  EXPECT_EQ(StatusOf(GateOf(Req("POST",
                                "Host: 127.0.0.1:47615\r\nAuthorization: Bearer "
                                "secret-token-0123456789abcdef0123456789\r\nContent-Type: text/plain\r\n",
                                "{}"))),
            415);
}

TEST(AgentHttp, GateNeedsTheToken) {
  EXPECT_EQ(StatusOf(GateOf(Req("POST", "Host: 127.0.0.1:47615\r\nContent-Type: application/json\r\n", "{}"))), 401);
  EXPECT_EQ(StatusOf(GateOf(Req("POST", kGood, "{}"), "other-token-0123456789abcdef0123456789xx")), 401);
  EXPECT_EQ(StatusOf(GateOf(Req("POST",
                                "Host: 127.0.0.1:47615\r\nAuthorization: Basic abc\r\nContent-Type: "
                                "application/json\r\n",
                                "{}"))),
            401);
  const std::optional<http::Response> r =
      GateOf(Req("POST", "Host: 127.0.0.1:47615\r\nContent-Type: application/json\r\n", "{}"));
  ASSERT_TRUE(r);
  bool www = false;
  for (const auto& [k, v] : r->headers) www = www || k == "WWW-Authenticate";
  EXPECT_TRUE(www);
}

TEST(AgentHttp, GatePathAndMethod) {
  http::Parser p;
  ASSERT_EQ(p.Feed("POST /other HTTP/1.1\r\nHost: 127.0.0.1:47615\r\nContent-Length: 0\r\n\r\n"),
            http::Parser::State::kDone);
  EXPECT_EQ(StatusOf(http::Gate(p.request(), {47615}, [](const std::string&) { return true; })), 404);
  EXPECT_EQ(StatusOf(GateOf("OPTIONS /mcp HTTP/1.1\r\nHost: 127.0.0.1:47615\r\n\r\n")), 405);
  EXPECT_EQ(StatusOf(GateOf(Req("GET", "Host: 127.0.0.1:47615\r\nAuthorization: Bearer "
                                       "secret-token-0123456789abcdef0123456789\r\n"))),
            405);
}

TEST(AgentHttp, BearerAndCompare) {
  EXPECT_EQ(http::BearerToken("Bearer abc"), "abc");
  EXPECT_EQ(http::BearerToken("bearer   abc  "), "abc");
  EXPECT_EQ(http::BearerToken("Bearer "), "");
  EXPECT_EQ(http::BearerToken("Basic abc"), "");
  EXPECT_EQ(http::BearerToken("Bearer a b"), "");
  EXPECT_TRUE(http::ConstantTimeEquals("abc", "abc"));
  EXPECT_FALSE(http::ConstantTimeEquals("abc", "abd"));
  EXPECT_FALSE(http::ConstantTimeEquals("abc", "abcd"));
  EXPECT_TRUE(http::IsAllowedHost("LOCALHOST:5", 5));
  EXPECT_FALSE(http::IsAllowedHost("127.0.0.1", 5));
  EXPECT_FALSE(http::IsAllowedHost("[::1]:5", 5));
}

TEST(AgentHttp, ResponseSerializes) {
  http::Response r = http::JsonResponse(200, "{}");
  const std::string s = r.Serialize(true);
  EXPECT_EQ(s.rfind("HTTP/1.1 200 OK\r\n", 0), 0u);
  EXPECT_NE(s.find("Content-Length: 2\r\n"), std::string::npos);
  EXPECT_NE(s.find("Connection: keep-alive\r\n"), std::string::npos);
  EXPECT_EQ(s.substr(s.size() - 6), "\r\n\r\n{}");
}

// ---- MCP

class FakeBackend : public mcp::Backend {
 public:
  std::string ToolsListJson() override { return R"([{"name":"t","inputSchema":{"type":"object"}}])"; }
  void CallTool(const mcp::Session& session, const std::string& name, const json::Value& args,
                std::function<void(CallOutcome)> done) override {
    calls.push_back(name + ":" + json::Write(args) + ":" + session.client_name);
    CallOutcome o;
    if (name == "missing") {
      o.rpc_error = true;
      o.code = mcp::kInvalidParams;
      o.message = "Unknown tool";
    } else {
      o.result_json = R"({"content":[{"type":"text","text":"ok"}]})";
    }
    done(o);
  }
  std::string NewSessionId() override { return "s" + std::to_string(++n); }
  std::string ServerVersion() override { return "9.9.9"; }
  std::string Instructions() override { return "hi"; }
  void OnSessionStarted(const mcp::Session&) override { ++started; }
  void OnSessionEnded(const mcp::Session&) override { ++ended; }
  std::vector<std::string> calls;
  int n = 0, started = 0, ended = 0;
};

struct Got {
  int status = 0;
  std::string body;
  std::string session;
};

Got PostTo(mcp::Server& s, const std::string& body, std::optional<std::string> session = std::nullopt,
           std::optional<std::string> version = std::nullopt, std::optional<std::string> method = std::nullopt,
           std::optional<std::string> name = std::nullopt) {
  Got g;
  mcp::Server::Post p;
  p.body = body;
  p.session_id = session;
  p.protocol_version = version;
  p.method = method;
  p.name = name;
  bool called = false;
  s.HandlePost(p, 1000, [&](mcp::Server::Reply r) {
    called = true;
    g.status = r.status;
    g.body = r.body;
    g.session = r.session_id_header;
  });
  EXPECT_TRUE(called);
  return g;
}

TEST(AgentMcp, LegacyHandshakeSessionAndCalls) {
  FakeBackend b;
  mcp::Server s(&b);
  Got init = PostTo(s, R"({"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-06-18",)"
                       R"("capabilities":{},"clientInfo":{"name":"claude-code","version":"2.1"}}})");
  EXPECT_EQ(init.status, 200);
  EXPECT_EQ(init.session, "s1");
  EXPECT_NE(init.body.find(R"("protocolVersion":"2025-06-18")"), std::string::npos) << init.body;
  EXPECT_NE(init.body.find(R"("tools":{"listChanged":false})"), std::string::npos);
  EXPECT_NE(init.body.find(R"("instructions":"hi")"), std::string::npos);
  // An unknown version gets the latest legacy one.
  Got init2 = PostTo(s, R"({"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"1999-01-01"}})");
  EXPECT_NE(init2.body.find(R"("protocolVersion":"2025-11-25")"), std::string::npos);

  EXPECT_EQ(PostTo(s, R"({"jsonrpc":"2.0","method":"notifications/initialized"})", "s1").status, 202);
  EXPECT_TRUE(s.sessions().at("s1").initialized);
  Got list = PostTo(s, R"({"jsonrpc":"2.0","id":2,"method":"tools/list"})", "s1", "2025-06-18");
  EXPECT_EQ(list.body, R"({"jsonrpc":"2.0","id":2,"result":{"tools":[{"name":"t","inputSchema":{"type":"object"}}]}})");
  Got call = PostTo(s, R"({"jsonrpc":"2.0","id":"c","method":"tools/call","params":{"name":"t","arguments":{"a":1}}})",
                    "s1");
  EXPECT_EQ(call.body, R"({"jsonrpc":"2.0","id":"c","result":{"content":[{"type":"text","text":"ok"}]}})");
  ASSERT_EQ(b.calls.size(), 1u);
  EXPECT_EQ(b.calls[0], R"(t:{"a":1}:claude-code)");
  Got missing = PostTo(s, R"({"jsonrpc":"2.0","id":3,"method":"tools/call","params":{"name":"missing"}})", "s1");
  EXPECT_NE(missing.body.find(R"("code":-32602)"), std::string::npos);
  EXPECT_EQ(PostTo(s, R"({"jsonrpc":"2.0","id":4,"method":"ping"})", "s1").body,
            R"({"jsonrpc":"2.0","id":4,"result":{}})");
  EXPECT_NE(PostTo(s, R"({"jsonrpc":"2.0","id":5,"method":"resources/list"})", "s1").body.find("-32601"),
            std::string::npos);
}

TEST(AgentMcp, LegacyNeedsAKnownSession) {
  FakeBackend b;
  mcp::Server s(&b);
  EXPECT_EQ(PostTo(s, R"({"jsonrpc":"2.0","id":2,"method":"tools/list"})").status, 400);
  EXPECT_EQ(PostTo(s, R"({"jsonrpc":"2.0","id":2,"method":"tools/list"})", "nope").status, 404);
  PostTo(s, R"({"jsonrpc":"2.0","id":1,"method":"initialize","params":{}})");
  EXPECT_EQ(PostTo(s, R"({"jsonrpc":"2.0","id":2,"method":"tools/list"})", "s1", "1.0").status, 400);
  EXPECT_EQ(s.HandleDelete(std::string("s1")), 200);
  EXPECT_EQ(s.HandleDelete(std::string("s1")), 404);
  EXPECT_EQ(s.HandleDelete(std::nullopt), 400);
  EXPECT_EQ(PostTo(s, R"({"jsonrpc":"2.0","id":2,"method":"tools/list"})", "s1").status, 404);
  EXPECT_EQ(b.ended, 1);
}

TEST(AgentMcp, MalformedMessages) {
  FakeBackend b;
  mcp::Server s(&b);
  EXPECT_NE(PostTo(s, "{").body.find("-32700"), std::string::npos);
  EXPECT_NE(PostTo(s, "[]").body.find("Batches"), std::string::npos);
  EXPECT_NE(PostTo(s, R"({"id":1,"method":"x"})").body.find("-32600"), std::string::npos);
  EXPECT_NE(PostTo(s, R"({"jsonrpc":"2.0","id":1.5,"method":"x"})").body.find("-32600"), std::string::npos);
  EXPECT_NE(PostTo(s, R"({"jsonrpc":"2.0","id":1,"method":"x","params":[]})").body.find("-32600"),
            std::string::npos);
  EXPECT_EQ(PostTo(s, R"({"jsonrpc":"2.0","id":1,"method":"x"})").status, 400);
}

TEST(AgentMcp, SessionsAreCapped) {
  FakeBackend b;
  mcp::Server s(&b);
  for (size_t i = 0; i < mcp::Server::kMaxSessions + 3; ++i) {
    PostTo(s, R"({"jsonrpc":"2.0","id":1,"method":"initialize","params":{}})");
  }
  EXPECT_EQ(s.sessions().size(), mcp::Server::kMaxSessions);
  s.EndAll();
  EXPECT_TRUE(s.sessions().empty());
}

constexpr char kMeta[] =
    R"("_meta":{"io.modelcontextprotocol/protocolVersion":"2026-07-28","io.modelcontextprotocol/clientInfo":)"
    R"({"name":"claude-code","title":"Claude Code","version":"3.0"},"io.modelcontextprotocol/clientCapabilities":{}})";

TEST(AgentMcp, ModernStatelessRequests) {
  FakeBackend b;
  mcp::Server s(&b);
  const std::string discover = std::string(R"({"jsonrpc":"2.0","id":"d","method":"server/discover","params":{)") +
                               kMeta + "}}";
  Got d = PostTo(s, discover, std::nullopt, "2026-07-28", "server/discover");
  EXPECT_EQ(d.status, 200) << d.body;
  EXPECT_NE(d.body.find(R"("resultType":"complete")"), std::string::npos);
  EXPECT_NE(d.body.find(R"("supportedVersions":["2026-07-28")"), std::string::npos);
  EXPECT_NE(d.body.find(R"("io.modelcontextprotocol/serverInfo":{"name":"veyra")"), std::string::npos);
  EXPECT_NE(d.body.find(R"("cacheScope":"private")"), std::string::npos);
  EXPECT_TRUE(d.session.empty());  // No sessions in the modern era.

  const std::string list = std::string(R"({"jsonrpc":"2.0","id":2,"method":"tools/list","params":{)") + kMeta + "}}";
  Got l = PostTo(s, list, std::nullopt, "2026-07-28", "tools/list");
  EXPECT_NE(l.body.find(R"("tools":[{"name":"t")"), std::string::npos) << l.body;
  EXPECT_NE(l.body.find(R"("ttlMs":)"), std::string::npos);

  const std::string call = std::string(R"({"jsonrpc":"2.0","id":3,"method":"tools/call","params":{"name":"t",)"
                                       R"("arguments":{"x":true},)") +
                           kMeta + "}}";
  Got c = PostTo(s, call, std::nullopt, "2026-07-28", "tools/call", "t");
  EXPECT_EQ(c.status, 200);
  EXPECT_EQ(c.body.find(R"({"jsonrpc":"2.0","id":3,"result":{"resultType":"complete",)"), 0u) << c.body;
  EXPECT_NE(c.body.find(R"("content":[{"type":"text","text":"ok"}])"), std::string::npos);
  ASSERT_EQ(b.calls.size(), 1u);
  EXPECT_EQ(b.calls[0], R"(t:{"x":true}:claude-code)");
  // The client shows up once in the UI's list.
  EXPECT_EQ(s.sessions().size(), 1u);
  EXPECT_TRUE(s.sessions().begin()->second.modern);
  EXPECT_EQ(b.started, 1);
  // Base64 sentinel in Mcp-Name ("t").
  EXPECT_EQ(PostTo(s, call, std::nullopt, "2026-07-28", "tools/call", "=?base64?dA==?=").status, 200);
}

TEST(AgentMcp, ModernHeaderChecks) {
  FakeBackend b;
  mcp::Server s(&b);
  const std::string call = std::string(R"({"jsonrpc":"2.0","id":3,"method":"tools/call","params":{"name":"t",)") +
                           kMeta + "}}";
  // Missing / mismatched headers: 400 HeaderMismatch.
  Got g = PostTo(s, call, std::nullopt, std::nullopt, "tools/call", "t");
  EXPECT_EQ(g.status, 400);
  EXPECT_NE(g.body.find("-32020"), std::string::npos);
  EXPECT_EQ(PostTo(s, call, std::nullopt, "2026-07-28", "tools/list", "t").status, 400);
  EXPECT_EQ(PostTo(s, call, std::nullopt, "2026-07-28", std::nullopt, "t").status, 400);
  EXPECT_EQ(PostTo(s, call, std::nullopt, "2026-07-28", "tools/call", "other").status, 400);
  EXPECT_EQ(PostTo(s, call, std::nullopt, "2026-07-28", "tools/call").status, 400);
  EXPECT_EQ(PostTo(s, call, std::nullopt, "2025-11-25", "tools/call", "t").status, 400);  // != _meta version
  EXPECT_TRUE(b.calls.empty());
  // An unsupported modern version: -32022 with the supported list.
  const std::string future = R"({"jsonrpc":"2.0","id":1,"method":"tools/list","params":{"_meta":{)"
                             R"("io.modelcontextprotocol/protocolVersion":"2030-01-01"}}})";
  Got u = PostTo(s, future, std::nullopt, "2030-01-01", "tools/list");
  EXPECT_EQ(u.status, 400);
  EXPECT_NE(u.body.find("-32022"), std::string::npos);
  EXPECT_NE(u.body.find(R"("supported":["2026-07-28")"), std::string::npos) << u.body;
  EXPECT_NE(u.body.find(R"("requested":"2030-01-01")"), std::string::npos);
  // Unknown methods (ping is gone in this era): HTTP 404 + -32601.
  const std::string ping = std::string(R"({"jsonrpc":"2.0","id":9,"method":"ping","params":{)") + kMeta + "}}";
  Got p = PostTo(s, ping, std::nullopt, "2026-07-28", "ping");
  EXPECT_EQ(p.status, 404);
  EXPECT_NE(p.body.find("-32601"), std::string::npos);
}

TEST(AgentMcp, DecodeHeaderValue) {
  EXPECT_EQ(mcp::DecodeHeaderValue("plain"), "plain");
  EXPECT_EQ(mcp::DecodeHeaderValue("=?base64?SGVsbG8sIOS4lueVjA==?="), "Hello, \xE4\xB8\x96\xE7\x95\x8C");
  EXPECT_FALSE(mcp::DecodeHeaderValue("=?base64?***?="));
  EXPECT_FALSE(mcp::DecodeHeaderValue("=?base64?QQ==QQ?="));
}


// The stdio transport is one JSON message per line: line breaks a reply carries as whitespace (a tool schema written
// over several lines) must not split it (the Mac e2e's stdio client waited for an answer it could not parse).
TEST(AgentMcp, StdioLineIsOneLine) {
  EXPECT_EQ(mcp::StdioLine("{\"a\":\n  {\"b\": 1},\r\n \"c\":\"x\\ny\"}\n"), "{\"a\":   {\"b\": 1},   \"c\":\"x\\ny\"}");
  const std::string line = mcp::StdioLine("{\"jsonrpc\":\"2.0\",\n\"id\":1}\n\n");
  EXPECT_EQ(line.find('\n'), std::string::npos);
  EXPECT_EQ(line.find('\r'), std::string::npos);
  EXPECT_TRUE(json::Parse(line).has_value());
}

}  // namespace
}  // namespace veyra::agent
