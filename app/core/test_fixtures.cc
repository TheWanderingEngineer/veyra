#include "app/core/test_fixtures.h"

#include <cstdlib>
#include <map>
#include <mutex>
#include <random>
#include <string>

#include "include/base/cef_logging.h"
#include "include/cef_parser.h"
#include "include/cef_server.h"

namespace veyra::test_fixtures {

namespace {

// Switches whose tests load pages from the fixture server.
constexpr const char* kSwitches[] = {"veyra-self-test", "veyra-profile-test",
                                     "veyra-private-test", "veyra-perf-test",
                                     "veyra-fullscreen-test", "veyra-test-fixtures"};
constexpr int kMaxAttempts = 20;

struct State {
  std::mutex mutex;
  bool requested = false;
  bool stopping = false;
  int fixed_port = 0;
  int attempts = 0;
  std::string base_url;
  CefRefPtr<CefServer> server;
};

State& GetState() {
  static State state;
  return state;
}

std::string HtmlEscape(const std::string& in) {
  std::string out;
  out.reserve(in.size());
  for (char c : in) {
    switch (c) {
      case '&': out += "&amp;"; break;
      case '<': out += "&lt;"; break;
      case '>': out += "&gt;"; break;
      case '"': out += "&quot;"; break;
      case '\'': out += "&#39;"; break;
      default: out += c;
    }
  }
  return out;
}

// Cookie names and other tokens: [A-Za-z0-9_-] only, at most 64 characters.
bool IsToken(const std::string& s) {
  if (s.empty() || s.size() > 64) return false;
  for (char c : s) {
    const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                    c == '_' || c == '-';
    if (!ok) return false;
  }
  return true;
}

std::map<std::string, std::string> ParseQuery(const std::string& query) {
  std::map<std::string, std::string> out;
  size_t pos = 0;
  while (pos < query.size()) {
    size_t end = query.find('&', pos);
    if (end == std::string::npos) end = query.size();
    const std::string pair = query.substr(pos, end - pos);
    const size_t eq = pair.find('=');
    const std::string key = pair.substr(0, eq);
    std::string value = eq == std::string::npos ? std::string() : pair.substr(eq + 1);
    for (char& c : value) {
      if (c == '+') c = ' ';
    }
    value = CefURIDecode(value, /*convert_to_utf8=*/true,
                         static_cast<cef_uri_unescape_rule_t>(UU_SPACES | UU_PATH_SEPARATORS |
                                                              UU_URL_SPECIAL_CHARS_EXCEPT_PATH_SEPARATORS))
                .ToString();
    if (!key.empty()) out[key] = value;
    pos = end + 1;
  }
  return out;
}

int RandomPort() {
  static std::mt19937 rng(std::random_device{}());
  return std::uniform_int_distribution<int>(20000, 59999)(rng);
}

void CreateServerLocked(State& s);

class FixtureHandler : public CefServerHandler {
 public:
  FixtureHandler() = default;

  void OnServerCreated(CefRefPtr<CefServer> server) override {
    State& s = GetState();
    std::lock_guard<std::mutex> lock(s.mutex);
    if (server->IsRunning() && !s.stopping) {
      s.server = server;
      s.base_url = "http://" + server->GetAddress().ToString();
      LOG(WARNING) << "TESTFIXTURES listening " << s.base_url;
      return;
    }
    if (server->IsRunning()) {
      server->Shutdown();  // Stop() came first.
      return;
    }
    if (s.stopping) return;
    if (s.fixed_port == 0 && ++s.attempts < kMaxAttempts) {
      CreateServerLocked(s);  // Port taken: try another one.
      return;
    }
    LOG(ERROR) << "TESTFIXTURES could not start the loopback fixture server";
  }

  void OnServerDestroyed(CefRefPtr<CefServer> server) override {
    State& s = GetState();
    std::lock_guard<std::mutex> lock(s.mutex);
    if (s.server && s.server->GetAddress() == server->GetAddress()) {
      s.server = nullptr;
      s.base_url.clear();
    }
  }

  void OnClientConnected(CefRefPtr<CefServer>, int) override {}
  void OnClientDisconnected(CefRefPtr<CefServer>, int) override {}

  void OnHttpRequest(CefRefPtr<CefServer> server,
                     int connection_id,
                     const CefString& client_address,
                     CefRefPtr<CefRequest> request) override {
    // Bound to 127.0.0.1, so only local clients can connect; refuse anything
    // that is not a plain GET anyway.
    if (client_address.ToString().rfind("127.0.0.1:", 0) != 0 ||
        request->GetMethod().ToString() != "GET") {
      server->SendHttp404Response(connection_id);
      return;
    }
    CefURLParts parts;
    if (!CefParseURL(request->GetURL(), parts)) {
      server->SendHttp404Response(connection_id);
      return;
    }
    const std::string path = CefString(&parts.path).ToString();
    const std::map<std::string, std::string> q = ParseQuery(CefString(&parts.query).ToString());
    auto arg = [&q](const char* key) {
      auto it = q.find(key);
      return it == q.end() ? std::string() : it->second;
    };

    CefServer::HeaderMap headers;
    std::string body;
    if (path == "/page") {
      const std::string title = HtmlEscape(arg("title").empty() ? "Fixture" : arg("title"));
      body = "<!doctype html><html><head><meta charset=utf-8><title>" + title +
             "</title></head><body><h1>" + title +
             "</h1><p>Veyra loopback test fixture.</p></body></html>";
      if (IsToken(arg("cookie"))) {
        headers.insert({"Set-Cookie", arg("cookie") + "=1; Max-Age=86400; Path=/; SameSite=Lax"});
      }
      headers.insert({"Cache-Control", arg("nocache").empty() ? "max-age=600" : "no-store"});
    } else if (path == "/perf/tab") {
      const std::string i = HtmlEscape(arg("i"));
      body = "<!doctype html><html><head><meta charset=utf-8><title>Perf tab " + i +
             "</title></head><body><h1>Perf tab " + i + "</h1>";
      for (int p = 0; p < 40; ++p) {
        body += "<p>Paragraph " + std::to_string(p) +
                ": the quick brown fox jumps over the lazy dog.</p>";
      }
      body +=
          "<script>document.addEventListener('visibilitychange',()=>{if(document.hidden)return;"
          "requestAnimationFrame(()=>console.log('VEYRAPERF visible '+"
          "(performance.timeOrigin+performance.now()).toFixed(2)+' "
          "'+location.search));});</script></body></html>";
      headers.insert({"Cache-Control", "no-store"});
    } else if (path == "/bg/opener" || path == "/bg/target") {
      // Background-open check (tabs_selftest "bgopen"): the page keeps a log
      // of its visibility ("v"/"h"), focus ("f", also at the start) and blur
      // ("b") in its title, "<name> <events>", so the browser process sees
      // every change.
      const bool opener = path == "/bg/opener";
      const std::string name = opener ? std::string("Opener") : "Target-" + HtmlEscape(arg("i"));
      body = "<!doctype html><html><head><meta charset=utf-8><title>" + name +
             "</title></head><body style=\"margin:0;font:16px sans-serif\">";
      if (opener) {
        // Big links at known places (CSS pixels): y 0-50, 50-100, ...
        for (const char* i : {"mid", "ctrl", "blank", "cshift", "menu"}) {
          body += std::string("<a href=\"/bg/target?i=") + i + "\"" +
                  (std::string(i) == "blank" ? " target=_blank" : "") +
                  " style=\"display:block;height:50px;width:400px\">" + i + "</a>";
        }
        body += "<input id=inp style=\"width:300px\">";
      } else {
        body += "<h1>" + name + "</h1>";
      }
      body +=
          "<script>const N=document.title;"
          "let L=document.visibilityState[0]+(document.hasFocus()?'f':'');"
          "const S=()=>document.title=N+' '+L;"
          "document.addEventListener('visibilitychange',()=>{L+=document.visibilityState[0];S()});"
          "addEventListener('focus',()=>{L+='f';S()});addEventListener('blur',()=>{L+='b';S()});"
          "S();</script></body></html>";
      headers.insert({"Cache-Control", "no-store"});
    } else if (path == "/link/opener" || path == "/link/target") {
      // Plain link clicks (linkopen_selftest, TAB-015): the opener has one
      // 40 px high row per case at y = 40 * n (CSS pixels, x 0-400); the
      // target names itself in its title.
      const bool opener = path == "/link/opener";
      const std::string name = opener ? "Opener-" + HtmlEscape(arg("n")) : "Target-" + HtmlEscape(arg("i"));
      body = "<!doctype html><html><head><meta charset=utf-8><title>" + name +
             "</title><style>body{margin:0;font:14px sans-serif}a,button,div.r{display:block;box-sizing:"
             "border-box;height:40px;width:400px;margin:0;padding:0;border:0}form{margin:0}</style>"
             "</head><body>";
      if (opener) {
        body +=
            "<a href=\"/link/target?i=plain\">0 plain</a>"
            "<a id=other href=\"/link/target?i=other\">1 other site</a>"
            "<a href=\"/link/target?i=blank\" target=_blank>2 blank</a>"
            "<a href=\"#frag\">3 fragment</a>"
            "<form action=\"/link/target\"><input type=hidden name=i value=form><button>4 form</button></form>"
            "<a href=\"/link/download\">5 download</a>"
            "<div class=r onclick=\"location.href='/link/target?i=script'\">6 script</div>"
            "<a id=spa href=\"/link/target?i=spa\">7 spa</a>"
            "<a href=\"javascript:void(document.title='JS-link')\">8 javascript</a>"
            "<a href=\"/link/empty\">9 no content</a>"
            "<a id=rw href=\"/link/target?i=before\">10 rewritten</a>"
            "<a id=rc href=\"/link/target?i=before2\">11 rewritten on click</a>"
            "<script>document.getElementById('other').href='http://localhost:'+location.port+"
            "'/link/target?i=other';"
            "document.getElementById('spa').addEventListener('click',e=>{e.preventDefault();"
            "history.pushState({},'','/link/target?i=spa-pushed');document.title='SPA';});"
            "document.getElementById('rw').addEventListener('mousedown',e=>{e.currentTarget.href="
            "'/link/target?i=rewritten';});"
            "document.getElementById('rc').addEventListener('click',e=>{e.currentTarget.href="
            "'/link/target?i=clickrewritten';});</script>";
      } else {
        body += "<h1>" + name + "</h1><a href=\"/link/target?i=next\">0 next</a>";
      }
      body += "</body></html>";
      headers.insert({"Cache-Control", "no-store"});
    } else if (path == "/link/download") {
      body = "Veyra link test download\n";
      headers.insert({"Content-Disposition", "attachment; filename=veyra-link-test.txt"});
      headers.insert({"Cache-Control", "no-store"});
    } else if (path == "/link/empty") {
      server->SendHttpResponse(connection_id, 204, "text/plain", 0, headers);
      return;
    } else if (path == "/sw.js") {
      // A service worker (the private test registers one: INC-001).
      body = "self.addEventListener('fetch',()=>{});";
      headers.insert({"Cache-Control", "no-store"});
      server->SendHttpResponse(connection_id, 200, "text/javascript", static_cast<int64_t>(body.size()), headers);
      server->SendRawData(connection_id, body.data(), body.size());
      return;
    } else if (path.rfind("/corpus/", 0) == 0) {
      const std::string n = HtmlEscape(path.substr(8));
      body = "<!doctype html><html><head><meta charset=utf-8><title>Corpus " + n +
             "</title><style>li{margin:2px 0}</style></head><body><h1>Corpus page " + n +
             "</h1><ul>";
      for (int p = 0; p < 300; ++p) {
        body += "<li>Item " + std::to_string(p) + " of page " + n + "</li>";
      }
      body += "</ul></body></html>";
      headers.insert({"Cache-Control", "max-age=600"});
    } else {
      server->SendHttp404Response(connection_id);
      return;
    }
    server->SendHttpResponse(connection_id, 200, "text/html; charset=utf-8",
                             static_cast<int64_t>(body.size()), headers);
    server->SendRawData(connection_id, body.data(), body.size());
  }

  void OnWebSocketRequest(CefRefPtr<CefServer>,
                          int,
                          const CefString&,
                          CefRefPtr<CefRequest>,
                          CefRefPtr<CefCallback> callback) override {
    callback->Cancel();
  }
  void OnWebSocketConnected(CefRefPtr<CefServer>, int) override {}
  void OnWebSocketMessage(CefRefPtr<CefServer>, int, const void*, size_t) override {}

 private:
  IMPLEMENT_REFCOUNTING(FixtureHandler);
};

void CreateServerLocked(State& s) {
  const int port = s.fixed_port ? s.fixed_port : RandomPort();
  CefServer::CreateServer("127.0.0.1", static_cast<uint16_t>(port), 16, new FixtureHandler());
}

}  // namespace

void StartIfRequested(CefRefPtr<CefCommandLine> command_line) {
  if (!command_line) return;
  bool wanted = false;
  for (const char* name : kSwitches) wanted = wanted || command_line->HasSwitch(name);
  if (!wanted) return;
  State& s = GetState();
  std::lock_guard<std::mutex> lock(s.mutex);
  if (s.requested) return;
  s.requested = true;
  const std::string port = command_line->GetSwitchValue("veyra-test-fixtures").ToString();
  if (!port.empty()) {
    const int value = std::atoi(port.c_str());
    if (value >= 1025 && value <= 65535) s.fixed_port = value;
  }
  CreateServerLocked(s);
}

std::string BaseUrl() {
  State& s = GetState();
  std::lock_guard<std::mutex> lock(s.mutex);
  return s.base_url;
}

bool Requested() {
  State& s = GetState();
  std::lock_guard<std::mutex> lock(s.mutex);
  return s.requested;
}

void Stop() {
  State& s = GetState();
  std::lock_guard<std::mutex> lock(s.mutex);
  s.stopping = true;
  if (s.server) s.server->Shutdown();
}

}  // namespace veyra::test_fixtures
