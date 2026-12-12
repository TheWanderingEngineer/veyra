// Covers: SEC-040 (parsers of untrusted input are robust), SEC-009 (fail closed on malformed input).
//
// 2026-12-12 security audit (docs/audits/2026-12-12-security.md, S5): a randomized robustness ("fuzz") test of
// the CEF-free parsers that read data Veyra does not control: HTTP requests and JSON-RPC from local programs
// (Agent Connector), signed update manifests before their signature checks out and package entry names, sync and
// Vault protobufs and server-sent events (a compromised server), search suggestions and dashboard redirects (web
// sites), bookmark HTML and password CSV imports (files), crash dumps, HTTP Range headers, translation markup.
//
// Each parser gets mutated copies of valid seed inputs (bit flips, cut, duplicated and spliced parts, interesting
// bytes) plus random bytes, from a fixed seed so a failure repeats. The test checks that nothing crashes, hangs or
// reads out of bounds (run the unit tests under AddressSanitizer for the last: see the audit doc), and a few
// invariants. VEYRA_FUZZ_ITERATIONS (environment) raises the count per parser (default 3000).

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <random>
#include <string>
#include <string_view>
#include <vector>

#include "app/features/agent/core/http.h"
#include "app/features/agent/core/mcp.h"
#include "app/features/agent/core/schema.h"
#include "app/features/agent/core/tool_json.h"
#include "app/features/bookmarks/core/netscape_html.h"
#include "app/features/dashboard/core/dashboard_fetch.h"
#include "app/features/passwords/core/csv.h"
#include "app/features/reliability/core/minidump_info.h"
#include "app/features/search/core/suggest.h"
#include "app/features/sync/collections/core/plain_record.h"
#include "app/features/sync/core/api.h"
#include "app/features/sync/core/pb.h"
#include "app/features/sync/core/sse.h"
#include "app/features/translate/core/text_markup.h"
#include "app/features/vault/core/chunk_layout.h"
#include "app/features/vault/core/vault_pb.h"
#include "app/services/update/json.h"
#include "app/services/update/manifest.h"
#include "app/services/update/package.h"
#include "tests/gtest/include/gtest/gtest.h"

namespace veyra {
namespace {

int Iterations() {
  const char* env = std::getenv("VEYRA_FUZZ_ITERATIONS");
  const int n = env ? std::atoi(env) : 0;
  return n > 0 ? n : 3000;
}

class Mutator {
 public:
  explicit Mutator(uint32_t seed) : rng_(seed) {}

  size_t Below(size_t n) { return n ? std::uniform_int_distribution<size_t>(0, n - 1)(rng_) : 0; }

  std::string Random(size_t max) {
    std::string s(Below(max + 1), '\0');
    for (char& c : s) c = static_cast<char>(Below(256));
    return s;
  }

  // One input: a mutated seed (most of the time) or random bytes.
  std::string Next(const std::vector<std::string>& seeds) {
    if (seeds.empty() || Below(10) == 0) return Random(512);
    std::string s = seeds[Below(seeds.size())];
    const size_t rounds = 1 + Below(6);
    for (size_t r = 0; r < rounds; ++r) Mutate(&s, seeds);
    if (s.size() > (1 << 16)) s.resize(1 << 16);
    return s;
  }

 private:
  void Mutate(std::string* s, const std::vector<std::string>& seeds) {
    static const char* const kInteresting[] = {
        "\x00",  "\xff",  "\x7f",  "\x80", "\"",   "\\",       "{",          "}",     "[",        "]",
        ",",     ":",     "<",     ">",    "&",    "&#x110000;", "\r\n",     "\n\n",  "\xc3",     "\xed\xa0\x80",
        "\xf4\x90\x80\x80", "1e999", "-0", "4294967296", "18446744073709551616", "\\u0000", "\\ud800", "%",
        "..",    "/",     "\\",    "bytes=", "data:", "0x",  "\x08\x96\x01", "\x0a\xff\xff\xff\xff\x0f"};
    switch (Below(8)) {
      case 0:  // Flip a bit.
        if (!s->empty()) (*s)[Below(s->size())] ^= static_cast<char>(1u << Below(8));
        break;
      case 1:  // Set a byte.
        if (!s->empty()) (*s)[Below(s->size())] = static_cast<char>(Below(256));
        break;
      case 2:  // Cut.
        if (!s->empty()) s->resize(Below(s->size()));
        break;
      case 3: {  // Remove a range.
        if (s->empty()) break;
        const size_t at = Below(s->size());
        s->erase(at, 1 + Below(s->size() - at));
        break;
      }
      case 4: {  // Insert an interesting token.
        const std::string_view t = kInteresting[Below(std::size(kInteresting))];
        const std::string tok = t.empty() ? std::string(1, '\0') : std::string(t);
        s->insert(Below(s->size() + 1), tok);
        break;
      }
      case 5: {  // Duplicate a range (deep nesting, repeated fields).
        if (s->empty()) break;
        const size_t at = Below(s->size());
        const std::string part = s->substr(at, 1 + Below(std::min<size_t>(64, s->size() - at)));
        const size_t times = 1 + Below(8);
        for (size_t i = 0; i < times; ++i) s->insert(at, part);
        break;
      }
      case 6: {  // Splice in part of another seed.
        const std::string& other = seeds[Below(seeds.size())];
        if (other.empty()) break;
        const size_t from = Below(other.size());
        s->insert(Below(s->size() + 1), other.substr(from, Below(other.size() - from + 1)));
        break;
      }
      default:  // Random bytes.
        s->insert(Below(s->size() + 1), Random(16));
        break;
    }
  }

  std::mt19937 rng_;
};

std::vector<uint8_t> Bytes(const std::string& s) { return std::vector<uint8_t>(s.begin(), s.end()); }
std::string Str(const std::vector<uint8_t>& b) { return std::string(b.begin(), b.end()); }

// Runs |fn| on Iterations() inputs from |seeds|.
template <typename Fn>
void Fuzz(uint32_t seed, const std::vector<std::string>& seeds, Fn fn) {
  Mutator m(seed);
  for (const std::string& s : seeds) fn(s);  // The seeds themselves first.
  const int n = Iterations();
  for (int i = 0; i < n; ++i) fn(m.Next(seeds));
}

// ---------------------------------------------------------------- Agent Connector (local programs)

TEST(ParserRobustness, AgentHttpRequests) {
  const std::vector<std::string> seeds = {
      "POST /mcp HTTP/1.1\r\nHost: 127.0.0.1:47615\r\nAuthorization: Bearer abc\r\nContent-Type: application/json\r\n"
      "Content-Length: 2\r\n\r\n{}",
      "GET /mcp?x=1 HTTP/1.0\r\nHost: localhost:47615\r\nConnection: keep-alive\r\n\r\n",
      "DELETE /mcp HTTP/1.1\r\nHost: 127.0.0.1:1\r\nMcp-Session-Id: s\r\nContent-Length: 0\r\n\r\nPOST /mcp HTTP/1.1\r\n",
  };
  Mutator chunker(7);
  Fuzz(1, seeds, [&](const std::string& input) {
    agent::http::Parser p;
    agent::http::Parser::State state = agent::http::Parser::State::kNeedMore;
    // Fed in random pieces, as a socket delivers it.
    size_t at = 0;
    while (at < input.size() && state == agent::http::Parser::State::kNeedMore) {
      const size_t n = 1 + chunker.Below(64);
      state = p.Feed(std::string_view(input).substr(at, n));
      at += n;
    }
    if (state == agent::http::Parser::State::kDone) {
      const agent::http::Request& r = p.request();
      EXPECT_LE(r.body.size(), agent::http::kMaxBodyBytes);
      EXPECT_FALSE(r.target.empty());
      agent::http::Gate(r, agent::http::GateConfig{47615}, [](const std::string&) { return false; });
    } else if (state == agent::http::Parser::State::kError) {
      EXPECT_GE(p.error_status(), 400);
    }
    agent::http::BearerToken(input.substr(0, 300));
    agent::http::IsAllowedHost(input.substr(0, 100), 47615);
  });
}

TEST(ParserRobustness, AgentJsonRpcAndSchemas) {
  const std::vector<std::string> seeds = {
      R"({"jsonrpc":"2.0","id":1,"method":"tools/call","params":{"name":"open_tab","arguments":{"url":"https://a.example/","background":true,"n":[1,2.5,-3e2,null,{"a":"é😀"}]}}})",
      R"([{"jsonrpc":"2.0","method":"notifications/initialized"},{"jsonrpc":"2.0","id":"x","result":{}}])",
      R"({"jsonrpc":"2.0","id":null,"error":{"code":-32600,"message":"m"}})",
      R"({"type":"object","properties":{"tab_id":{"type":"integer","minimum":1},"text":{"type":"string","maxLength":10},"list":{"type":"array","maxItems":3,"items":{"type":"string","enum":["a","b"]}}},"required":["tab_id"],"additionalProperties":false})",
  };
  std::string error;
  std::unique_ptr<agent::Schema> fixed = agent::Schema::Compile(seeds[3], &error);
  ASSERT_TRUE(fixed) << error;
  Fuzz(2, seeds, [&](const std::string& input) {
    std::string err;
    std::optional<agent::json::Value> v = agent::tooljson::Parse(input, &err);
    if (!v) return;
    agent::mcp::ParseMessage(*v);
    fixed->Validate(*v);
    std::string serr;
    if (std::unique_ptr<agent::Schema> s = agent::Schema::CompileValue(*v, &serr)) s->Validate(*v);
    agent::mcp::DecodeHeaderValue(input.substr(0, 200));
  });
}

// ---------------------------------------------------------------- Updates (feed: plain HTTP in the tailnet)

TEST(ParserRobustness, UpdateManifestsAndJson) {
  const std::string json =
      R"({"format":1,"product":"veyra","platform":"windows-x64","channel":"stable","version":"0.3.4","cef":"158",)"
      R"("chromium":"158.0","published":"2026-12-11T00:00:00Z","critical":false,"notes":"x",)"
      R"("package":{"file":"veyra-0.3.4.zip","size":10,"sha256":"00","signature":"AAAA"}})";
  const std::vector<std::string> seeds = {
      std::string(update::kManifestHeader) + " key1 " + std::string(88, 'A') + "\n" + json,
      json,
      R"([1,-0.5e+3,"A\n",true,false,null,{"a":{"b":[[]]}}])",
  };
  update::PublicKey key{};
  const std::vector<update::PublicKey> keys = {key};
  Fuzz(3, seeds, [&](const std::string& input) {
    std::string err;
    update::json::Parse(input, &err);
    const update::ManifestResult r =
        update::VerifyManifest(input, keys, update::kPlatformWindowsX64, update::Channel::kStable);
    EXPECT_FALSE(r.manifest.has_value());  // Nothing verifies against an all-zero key.
    const std::string name = input.substr(0, 300);
    if (update::IsSafeArchivePath(name)) {
      // No ".." segment, no absolute or backslash path (zip slip).
      EXPECT_EQ(("/" + name + "/").find("/../"), std::string::npos) << name;
      EXPECT_NE(name.front(), '/');
      EXPECT_EQ(name.find('\\'), std::string::npos);
    }
    const size_t mid = name.size() / 2;
    update::IsSafeSymlinkTarget(name.substr(0, mid), name.substr(mid));
    update::IsValidFeedUrl(name);
    update::IsValidPackageFileName(name);
  });
}

// ---------------------------------------------------------------- Sync and Vault (a compromised server)

TEST(ParserRobustness, SyncProtobufAndEvents) {
  sync::pb::Writer w;
  w.Varint(1, 300);
  w.String(2, "bookmarks_k7q29xmd");
  w.Bytes(3, Bytes("\x01\x02\x03"));
  sync::pb::Writer inner;
  inner.Int64(1, -5);
  inner.Bool(2, true);
  w.Message(4, inner.data());
  const std::vector<std::string> seeds = {
      Str(w.data()),
      std::string("\x0a\x05hello\x10\x96\x01\x1a\x03\x08\x01\x10\x02", 14),
      "event: change\ndata: {\"collection\":\"bookmarks_x\",\"seq\":12}\n\n: keepalive\n\nevent: hello\ndata: "
      "{\"heads\":{\"a\":1,\"b\":18446744073709551615}}\n\n",
      R"({"pairing_id":"p1","state":"joined"})",
  };
  Fuzz(4, seeds, [&](const std::string& input) {
    const std::vector<uint8_t> b = Bytes(input);
    sync::pb::Reader r(b);
    int fields = 0;
    while (r.Next() && ++fields < 100000) {
      switch (r.wire_type()) {
        case 0: r.Varint(); break;
        case 2: r.Bytes(); break;
        default: r.Varint(); break;
      }
    }
    sync::pb::PlainRecord plain;
    sync::pb::Decode(b, &plain);
    { sync::api::ChangesResponse x; x.Decode(b); }
    { sync::api::BatchResponse x; x.Decode(b); }
    { sync::api::GetKeysResponse x; x.Decode(b); }
    { sync::api::DevicesResponse x; x.Decode(b); }
    { sync::api::Pairing x; x.Decode(b); }
    { sync::api::TokenResponse x; x.Decode(b); }
    { sync::api::Error x; x.Decode(b); }
    vault::pb::DecodeKeyring(b);
    vault::pb::DecodeNodeMeta(b);
    vault::pb::DecodeStashMeta(b);
    vault::pb::DecodePrefs(b);
    vault::pb::DecodeVaultInfo(b);
    vault::pb::DecodeVersionedBlob(b);
    { vault::ContentRef c; vault::pb::DecodeContentRef(b, &c); }
    sync::SseParser sse;
    bool keepalive = false;
    for (size_t at = 0; at < input.size(); at += 37) sse.Feed(std::string_view(input).substr(at, 37), &keepalive);
    std::map<std::string, uint64_t> heads;
    sync::ParseHelloEvent(input, &heads);
    std::string a, c;
    uint64_t seq = 0;
    sync::ParseChangeEvent(input, &a, &seq);
    sync::ParsePairingEvent(input, &a, &c);
  });
}

// ---------------------------------------------------------------- Web sites, files, crash dumps

TEST(ParserRobustness, WebResponsesAndHeaders) {
  const std::vector<std::string> seeds = {
      "[\"veyra\",[\"veyra browser\",\"veyra sync\",\"\\u202eevil\"],[],{\"google:suggesttype\":[\"QUERY\"]}]",
      "bytes=0-99", "bytes=-500", "bytes=100-", "bytes=0-0,5-9",
      "Hello <b>world</b> &amp; &#x41;&#65;&nbsp;<span data-x=\"1\">x</span><br/>&unknown;",
      "https://a.example/dir/page.html?x=1", "//c.example/y", "../up/x", "http://[::ffff:7f00:1]:80/",
  };
  Fuzz(5, seeds, [&](const std::string& input) {
    for (const std::string& s : search::ParseSuggestResponse(input, "veyra")) {
      EXPECT_FALSE(s.empty());
      EXPECT_LE(s.size(), search::kMaxSuggestionBytes);
    }
    bool unsatisfiable = false;
    if (auto r = vault::ParseRangeHeader(input, 1000, &unsatisfiable)) {
      EXPECT_LE(r->first, r->last);
      EXPECT_LT(r->last, 1000u);
    }
    translate::DecodeEntities(input);
    translate::ParseMarked(input);
    const dashboard::UrlCheck u = dashboard::CheckFetchUrl(input);
    if (u.ok) {
      EXPECT_TRUE(u.url.rfind("http://", 0) == 0 || u.url.rfind("https://", 0) == 0) << u.url;
      dashboard::IsLocalHost(u.host);
    }
    dashboard::ResolveUrl("https://a.example/dir/page.html?x=1", input);
    dashboard::IsLocalHost(input.substr(0, 80));
  });
}

TEST(ParserRobustness, ImportFilesAndCrashDumps) {
  const std::vector<std::string> seeds = {
      "<!DOCTYPE NETSCAPE-Bookmark-file-1>\n<DL><p>\n<DT><H3 ADD_DATE=\"1\">Folder</H3>\n<DL><p>\n"
      "<DT><A HREF=\"https://a.example/\" ADD_DATE=\"2\">A &amp; B</A>\n</DL><p>\n</DL>",
      "name,url,username,password,note\nA,https://a.example/,alice,\"p,\"\"w\"\"\nd\",n\n",
      std::string("MDMP\x93\xa7\x00\x00\x03\x00\x00\x00\x20\x00\x00\x00\x00\x00\x00\x00\x01\x02\x03\x04", 24) +
          std::string(64, '\x00'),
  };
  Fuzz(6, seeds, [&](const std::string& input) {
    const bookmarks::ParseResult r = bookmarks::ParseNetscapeHtml(input, 2000);
    (void)r;
    const std::vector<std::vector<std::string>> rows = passwords::ParseCsv(input);
    (void)rows;
    reliability::MinidumpInfo info;
    reliability::ParseMinidump(input, &info);
  });
}

}  // namespace
}  // namespace veyra
