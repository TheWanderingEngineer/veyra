// "vpn" feature: Veyra's own VPN (VPN-001..VPN-012, ADR-0015, docs/bridge/vpn.md). Only Veyra's traffic goes
// through it: no driver, no system setting, no admin rights. WireGuard runs in a separate engine process
// (veyra-vpn, docs/bridge/vpn_engine.md) that offers a SOCKS5 proxy on 127.0.0.1; this feature
//   - imports WireGuard .conf files (core/wg_config.h, core/location_guess.h) and keeps the keys only in the OS
//     keystore (core/vpn_store.h);
//   - starts one engine per location in use (lazily, on "on"), restarts it with a backoff when it exits or its
//     tunnel stays down, and stops it when the VPN is turned off or the profile closes (the engine also exits on
//     its own when its stdin closes);
//   - points the profile's request context at the engine with the "proxy" pref (fixed_servers socks5, the bypass
//     list, no DIRECT fallback; core/proxy_rules.h). While the engine is not up the proxy is the kill switch's
//     refuser port (refuser.h): nothing goes out directly, pages get Veyra's VPN page;
//   - WebRTC: webrtc.ip_handling_policy = disable_non_proxied_udp while on (the privacy feature's own choice is
//     put back when off; a privacy change while on is overridden again);
//   - a request gate on tabs (the kill switch's second line): while a covered tab's tunnel is not connected, its
//     http(s) requests that are not bypassed fail with ERR_PROXY_CONNECTION_FAILED before they reach the network
//     (covers the moment between turning on and Chromium applying the proxy pref);
//   - existing connections are closed when the route changes (direct -> VPN, location A -> B).
//
// Scope (vpn.scope): "normal" (default: the profile's normal windows), "private", "all". Private windows share one
// in-memory context in the whole app (INC-001), so, like their other settings, they follow the Default profile:
// only the Default profile's instance drives the private context (a process-wide hub tells the others).
// Veyra's own background requests (sync, updates, filter lists, translation files) use the Default profile's
// context and follow its normal-window choice, bypasses included (the sync/update server is on Tailscale).
//
// Bridge (sidebar and veyra://settings; veyra://error may read vpn.status): vpn.status, vpn.list, vpn.import,
// vpn.replace, vpn.update, vpn.remove, vpn.set, vpn.setBypass, vpn.watch, vpn.reconnect. Events: vpn.changed,
// vpn.stats. Never offered to agents (app/features/agent/core/allowlist.cc forbids "vpn.").
//
// Test builds: --veyra-vpn-engine-test=<path> starts that engine instead of the bundled one (tests/vpn).

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <thread>

#include "app/features/feature.h"
#include "app/features/privacy/core/privacy_policy.h"
#include "app/features/vpn/core/engine_protocol.h"
#include "app/features/vpn/core/location_guess.h"
#include "app/features/vpn/core/proxy_rules.h"
#include "app/features/vpn/core/vpn_store.h"
#include "app/features/vpn/core/wg_config.h"
#include "app/features/vpn/engine_process.h"
#include "app/features/vpn/net_watch.h"
#include "app/features/vpn/refuser.h"
#include "app/services/crypto/crypto.h"
#include "app/services/prefs/prefs.h"
#include "app/services/update/crypto.h"
#include "app/services/util/utf8_path.h"
#include "include/base/cef_callback.h"
#include "include/base/cef_logging.h"
#include "include/cef_command_line.h"
#include "include/cef_parser.h"
#include "include/cef_request_context.h"
#include "include/cef_resource_handler.h"
#include "include/wrapper/cef_closure_task.h"
#include "include/wrapper/cef_helpers.h"
#include "veyra_build_config.h"

namespace veyra {

namespace {

using vpn::Location;
using vpn::Scope;

#if VEYRA_TEST_HOOKS
constexpr char kEngineTestSwitch[] = "veyra-vpn-engine-test";
#endif

constexpr char kProxyPref[] = "proxy";
constexpr char kWebRtcProxied[] = "disable_non_proxied_udp";
constexpr size_t kMaxImportFiles = 50;
constexpr int64_t kWatchLeaseMs = 12000;
constexpr int kReadyTimeoutMs = 10000;      // engine started, no "ready"

int64_t NowMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch())
      .count();
}

void PostDelayedToUi(std::function<void()> task, int64_t delay_ms) {
  CefPostDelayedTask(TID_UI, base::BindOnce([](std::function<void()> t) { t(); }, std::move(task)), delay_ms);
}

std::string NewLocationId() {
  crypto::Bytes b = crypto::RandomBytes(8);
  return update::ToHex(b.data(), b.size());
}

std::string ProfileDirOf(const std::string& data_dir) {
  if (data_dir.empty()) return {};
  const std::u8string name = PathFromUtf8(data_dir).parent_path().filename().u8string();
  return std::string(name.begin(), name.end());
}

// ---------------------------------------------------------------- args

std::optional<std::string> StrArg(const CefRefPtr<CefDictionaryValue>& args, const char* key, size_t max) {
  if (!args || args->GetType(key) != VTYPE_STRING) return std::nullopt;
  std::string v = args->GetString(key).ToString();
  if (v.size() > max) return std::nullopt;
  return v;
}

std::optional<bool> BoolArg(const CefRefPtr<CefDictionaryValue>& args, const char* key) {
  if (!args || args->GetType(key) != VTYPE_BOOL) return std::nullopt;
  return args->GetBool(key);
}

CefRefPtr<CefListValue> StringList(const std::vector<std::string>& items) {
  CefRefPtr<CefListValue> out = CefListValue::Create();
  for (const std::string& s : items) out->SetString(out->GetSize(), s);
  return out;
}

// ---------------------------------------------------------------- prefs on request contexts

CefRefPtr<CefValue> ProxyValue(int port, const std::vector<std::string>& bypass) {
  CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
  d->SetString("mode", "fixed_servers");
  d->SetString("server", vpn::SocksServer(port));
  d->SetString("bypass_list", vpn::BypassList(bypass));
  CefRefPtr<CefValue> v = CefValue::Create();
  v->SetDictionary(d);
  return v;
}

CefRefPtr<CefValue> DirectValue() {
  CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
  d->SetString("mode", "direct");
  CefRefPtr<CefValue> v = CefValue::Create();
  v->SetDictionary(d);
  return v;
}

// The proxy server a context uses now ("" when not a fixed server).
std::string ProxyServerOf(CefRefPtr<CefRequestContext> context) {
  CefRefPtr<CefValue> v = context ? context->GetPreference(kProxyPref) : nullptr;
  if (!v || v->GetType() != VTYPE_DICTIONARY) return {};
  CefRefPtr<CefDictionaryValue> d = v->GetDictionary();
  if (d->GetString("mode").ToString() != "fixed_servers") return {};
  return d->GetString("server").ToString();
}

#if VEYRA_TEST_HOOKS  // Only vpn.status's test-build debug block reads it.
std::string ProxyModeOf(CefRefPtr<CefRequestContext> context) {
  CefRefPtr<CefValue> v = context ? context->GetPreference(kProxyPref) : nullptr;
  if (!v || v->GetType() != VTYPE_DICTIONARY) return {};
  return v->GetDictionary()->GetString("mode").ToString();
}
#endif

// Sets |name| unless it already has |value| (null: back to the default). False if the context refused (not ready).
bool SetPref(CefRefPtr<CefRequestContext> context, const char* name, CefRefPtr<CefValue> value) {
  if (!context) return false;
  CefRefPtr<CefValue> current = context->GetPreference(name);
  if (value && current && current->IsEqual(value)) return true;
  if (!value && !context->HasPreference(name)) return true;
  CefString error;
  if (!context->CanSetPreference(name) || !context->SetPreference(name, value, error)) {
    VLOG(1) << "vpn: cannot set " << name << ": " << error.ToString();
    return false;
  }
  return true;
}

CefRefPtr<CefValue> StringValue(const std::string& s) {
  CefRefPtr<CefValue> v = CefValue::Create();
  v->SetString(s);
  return v;
}

bool IsVeyraProxy(const std::string& server) { return server.rfind("socks5://127.0.0.1:", 0) == 0; }

// ---------------------------------------------------------------- the request gate (IO thread)

// Fails a request the way a refused proxy would: the tab shows Veyra's VPN page (kill switch).
class RefusedHandler : public CefResourceHandler {
 public:
  bool Open(CefRefPtr<CefRequest> request, bool& handle_request, CefRefPtr<CefCallback> callback) override {
    handle_request = true;
    return true;
  }
  void GetResponseHeaders(CefRefPtr<CefResponse> response, int64_t& response_length,
                          CefString& redirect_url) override {
    response->SetError(ERR_PROXY_CONNECTION_FAILED);
    response_length = 0;
  }
  bool Read(void* data_out, int bytes_to_read, int& bytes_read, CefRefPtr<CefResourceReadCallback> callback) override {
    bytes_read = 0;
    return false;
  }
  void Cancel() override {}

 private:
  IMPLEMENT_REFCOUNTING(RefusedHandler);
};

// CEF binds the callback's OnComplete without a null check: CloseAllConnections(nullptr) crashes the browser
// process (macOS: SIGSEGV on the UI thread; Windows: the UI thread hung) right after the VPN turned on. Always pass one.
class NoopCompletion : public CefCompletionCallback {
 public:
  void OnComplete() override {}
  IMPLEMENT_REFCOUNTING(NoopCompletion);
};

struct GateState {
  std::atomic<bool> normal_blocked{false};
  std::mutex mutex;
  std::set<int> private_browsers;  // CefBrowser ids of this profile's private tabs
  std::vector<std::string> bypass;
};

std::atomic<bool> g_private_blocked{false};  // Process-wide: the private windows' tunnel is not up.

class GateHandler : public CefResourceRequestHandler {
 public:
  explicit GateHandler(std::shared_ptr<GateState> state) : state_(std::move(state)) {}

  CefRefPtr<CefResourceHandler> GetResourceHandler(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame,
                                                   CefRefPtr<CefRequest> request) override {
    bool is_private = false;
    std::vector<std::string> bypass;
    {
      std::lock_guard<std::mutex> lock(state_->mutex);
      is_private = browser && state_->private_browsers.count(browser->GetIdentifier()) > 0;
      if (!(is_private ? g_private_blocked.load() : state_->normal_blocked.load())) return nullptr;
      bypass = state_->bypass;
    }
    CefURLParts parts;
    if (!CefParseURL(request->GetURL(), parts)) return nullptr;
    const std::string scheme = CefString(&parts.scheme).ToString();
    if (scheme != "http" && scheme != "https" && scheme != "ws" && scheme != "wss") return nullptr;
    if (vpn::BypassMatches(CefString(&parts.host).ToString(), bypass)) return nullptr;
    return new RefusedHandler();
  }

 private:
  std::shared_ptr<GateState> state_;
  IMPLEMENT_REFCOUNTING(GateHandler);
};

// ---------------------------------------------------------------- feature

enum class TunnelState { kOff, kStarting, kConnecting, kConnected, kReconnecting, kFailed };

const char* StateName(TunnelState s) {
  switch (s) {
    case TunnelState::kStarting:
    case TunnelState::kConnecting:
      return "connecting";
    case TunnelState::kConnected:
      return "connected";
    case TunnelState::kReconnecting:
      return "reconnecting";
    case TunnelState::kFailed:
      return "failed";
    default:
      return "off";
  }
}

struct Tunnel {
  std::string location_id;
  TunnelState state = TunnelState::kOff;
  std::unique_ptr<vpn::EngineProcess> process;
  int generation = 0;
  int port = 0;  // the engine's SOCKS port once ready
  int attempt = 0;
  int rtt_ms = 0;
  int64_t rx = 0, tx = 0;
  int64_t since_ms = 0;  // connected since (wall ms)
  std::string error;
  bool stats_on = false;
  int64_t rejected = 0;  // local programs the engine refused (client_rejected count)
  bool ever_connected = false;
};

class VpnFeature;

// UI thread only.
struct Hub {
  std::vector<VpnFeature*> instances;
  VpnFeature* default_instance = nullptr;
};

Hub& GetHub() {
  static Hub* hub = new Hub();  // Lives until exit.
  return *hub;
}

// Stops an engine without blocking the UI thread (the destructor may wait up to 1 s).
void StopProcess(std::unique_ptr<vpn::EngineProcess> process) {
  if (!process) return;
  std::thread([p = std::move(process)]() mutable {
    p->Write(vpn::DownCommand());
    p.reset();
  }).detach();
}

void UpdateNetWatch();

class VpnFeature : public Feature {
 public:
  std::string_view name() const override { return "vpn"; }

  void Start(FeatureHost& host) override {
    CEF_REQUIRE_UI_THREAD();
    host_ = &host;
    alive_ = std::make_shared<bool>(true);
    gate_ = std::make_shared<GateState>();
    handler_ = new GateHandler(gate_);
    profile_dir_ = ProfileDirOf(host.DataDir());
    prefs::Prefs& prefs = host.Prefs();
    prefs.Register(vpn::kEnabledKey, false);
    prefs.Register(vpn::kScopeKey, std::string("normal"));
    prefs.Register(vpn::kLocationKey, std::string());
    prefs.Register(vpn::kPrivateLocationKey, std::string());
    prefs.Register(vpn::kBypassKey, std::string());
    prefs.Register(vpn::kLocationsKey, std::string());
    // privacy.webrtcIpPolicy is registered by the privacy feature (started before this one).
    locations_ = vpn::ParseLocations(prefs.GetString(vpn::kLocationsKey));
    bypass_ = vpn::ParseBypassText(prefs.GetString(vpn::kBypassKey));
    {
      std::lock_guard<std::mutex> lock(gate_->mutex);
      gate_->bypass = bypass_;
    }
    CefRefPtr<CefRequestContext> global = CefRequestContext::GetGlobalContext();
    is_default_ = host.RequestContext() && global && host.RequestContext()->IsSame(global);
    Hub& hub = GetHub();
    hub.instances.push_back(this);
    if (is_default_) hub.default_instance = this;
    prefs_observer_ = prefs.AddObserver([this](const std::string& key) {
      // The privacy feature rewrote WebRTC's policy (its observer runs first): ours wins while the VPN is on.
      if (key == privacy::kWebRtcPolicyKey) ApplyContexts(0);
    });
    if (is_default_) {
      private_hook_ = AddPrivateContextHook([alive = alive_, this](CefRefPtr<CefRequestContext> context) {
        if (*alive) ApplyPrivate(context);
      });
    } else if (!hub.default_instance) {
      // The Default profile is not open: a proxy it left on the shared contexts would point at nothing (or at
      // whatever took that port since). Private windows and background requests go direct until it opens.
      CefRefPtr<CefRequestContext> g = CefRequestContext::GetGlobalContext();
      if (IsVeyraProxy(ProxyServerOf(g))) SetPref(g, kProxyPref, nullptr);
      if (CefRefPtr<CefRequestContext> p = host.PrivateRequestContext()) SetPref(p, kProxyPref, nullptr);
    }
    // Fail closed from the first moment: the gate and the refuser port until the engine is up.
    Reconcile();
    // Contexts of new profiles are still initializing; WebRTC may be rewritten by the privacy feature's own retry.
    PostDelayedToUi(
        [alive = alive_, this] {
          if (*alive) ApplyContexts(0);
        },
        1000);
  }

  void OnQuitRequested() override { quitting_ = true; }

  void Shutdown() override {
    CEF_REQUIRE_UI_THREAD();
    if (alive_) *alive_ = false;
    if (host_ && prefs_observer_) host_->Prefs().RemoveObserver(prefs_observer_);
    prefs_observer_ = 0;
    if (private_hook_) RemovePrivateContextHook(private_hook_);
    private_hook_ = 0;
    for (auto& [id, t] : tunnels_) StopProcess(std::move(t.process));
    tunnels_.clear();
    UpdateNetWatch();
    Hub& hub = GetHub();
    hub.instances.erase(std::remove(hub.instances.begin(), hub.instances.end(), this), hub.instances.end());
    if (hub.default_instance == this) {
      hub.default_instance = nullptr;
      g_private_blocked.store(false);
      // The profile closes while Veyra keeps running with other profiles: nothing drives the VPN of the shared
      // contexts any more, so they go back to Chromium's default. At quit the proxy is left in place (fail closed
      // until the next start reconciles it).
      if (!quitting_) {
        SetPref(CefRequestContext::GetGlobalContext(), kProxyPref, nullptr);
        if (host_) {
          if (CefRefPtr<CefRequestContext> p = host_->PrivateRequestContext()) SetPref(p, kProxyPref, nullptr);
        }
      }
      for (VpnFeature* f : hub.instances) f->BroadcastStatus();
    } else if (!quitting_ && host_) {
      // Another profile closed: its own context returns to the default (it may be opened again).
      SetPref(host_->RequestContext(), kProxyPref, nullptr);
    }
    host_ = nullptr;
  }

  CefRefPtr<CefResourceRequestHandler> GetResourceRequestHandler() override { return handler_; }

  void OnTabCreated(const TabInfo& info) override { TrackBrowser(info); }
  void OnTabNavigated(const TabInfo& info, NavigationKind) override { TrackBrowser(info); }
  void OnTabClosed(const TabInfo& info, bool) override {
    if (!info.browser_id) return;
    std::lock_guard<std::mutex> lock(gate_->mutex);
    gate_->private_browsers.erase(info.browser_id);
  }

  std::string BrowserUiState(std::string_view what) const override {
    // "killswitch <normal|private> <net error>" (veyra_window_errors.cc): the VPN page instead of a connection error.
    if (what.rfind("killswitch ", 0) != 0) return {};
    const bool is_private = what.substr(11, 7) == "private";
    const size_t sp = what.rfind(' ');
    const int code = std::atoi(std::string(what.substr(sp + 1)).c_str());
    if (!vpn::IsProxyNetError(code)) return {};
    if (is_private) {
      const VpnFeature* d = GetHub().default_instance;
      return d && d->Blocked(true) ? "on" : "";
    }
    return Blocked(false) ? "on" : "";
  }

  bool AllowCommandFromPage(std::string_view page_host, std::string_view cmd) const override {
    if (page_host == "settings") return true;
    if (page_host == "error") return cmd == "vpn.status" || cmd == "vpn.reconnect";
    return false;
  }

  void HandleCommand(const BridgeRequest& request, BridgeCallback callback) override {
    const std::string& cmd = request.cmd;
    if (cmd == "vpn.status") {
      CefRefPtr<CefDictionaryValue> status = StatusDict();
      // Which target the calling page belongs to (the VPN error page waits for that one).
      status->SetString("here", request.is_private ? "private" : "normal");
      ReplyDictionary(callback, status);
    } else if (cmd == "vpn.list") {
      ReplyDictionary(callback, ListDict());
    } else if (cmd == "vpn.import") {
      Import(request, callback);
    } else if (cmd == "vpn.replace") {
      Replace(request, callback);
    } else if (cmd == "vpn.update") {
      Update(request, callback);
    } else if (cmd == "vpn.remove") {
      Remove(request, callback);
    } else if (cmd == "vpn.set") {
      Set(request, callback);
    } else if (cmd == "vpn.setBypass") {
      SetBypass(request, callback);
    } else if (cmd == "vpn.watch") {
      watch_until_ms_ = NowMs() + kWatchLeaseMs;
      UpdateStats();
      ReplyOk(callback);
    } else if (cmd == "vpn.reconnect") {
      for (auto& [id, t] : tunnels_) {
        t.attempt = 0;
        if (t.state != TunnelState::kConnected) RestartTunnel(id);
      }
      ReplyDictionary(callback, StatusDict());
#if VEYRA_TEST_HOOKS
    } else if (cmd == "vpn.testNetworkChanged") {
      // Test builds only (tests/vpn/vpn_cdp.mjs): what net_watch does on a network change or wake, for every
      // profile's engines.
      for (VpnFeature* f : GetHub().instances) f->NotifyNetworkChanged();
      ReplyOk(callback);
#endif
    } else {
      ReplyError(callback, 404, "unknown command");
    }
  }

  // ------------------------------------------------------------ state (also read by other instances)

  // The tunnel covering normal (or private) windows is wanted but not connected.
  bool Blocked(bool is_private) const {
    const std::string id = is_private ? PrivateLocation() : NormalLocation();
    if (id.empty()) return false;
    auto it = tunnels_.find(id);
    if (it == tunnels_.end()) return true;
    // Once the engine listens, requests may go to it: it holds them until the first handshake and refuses them
    // while the tunnel is down (docs/bridge/vpn_engine.md). Before that, and while it is down, the gate holds.
    const Tunnel& t = it->second;
    return !(t.state == TunnelState::kConnected || (t.state == TunnelState::kConnecting && t.port > 0));
  }

  CefRefPtr<CefDictionaryValue> TargetDict(bool is_private) const {
    CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
    const std::string id = is_private ? PrivateLocation() : NormalLocation();
    d->SetBool("on", !id.empty());
    d->SetString("location", id);
    TunnelState state = TunnelState::kOff;
    if (!id.empty()) {
      state = TunnelState::kStarting;
      auto it = tunnels_.find(id);
      if (it != tunnels_.end()) {
        const Tunnel& t = it->second;
        state = t.state;
        d->SetInt("rtt", t.rtt_ms);
        d->SetDouble("rx", static_cast<double>(t.rx));
        d->SetDouble("tx", static_cast<double>(t.tx));
        d->SetDouble("since", static_cast<double>(t.since_ms));
        d->SetString("error", t.error);
      }
      if (const Location* l = FindLocation(id)) {
        d->SetString("name", l->name);
        d->SetString("country", l->country);
        d->SetString("city", l->city);
      }
    }
    d->SetString("state", StateName(state));
    return d;
  }

  CefRefPtr<CefDictionaryValue> StatusDict() const {
    CefRefPtr<CefDictionaryValue> out = CefDictionaryValue::Create();
    const prefs::Prefs& prefs = host_->Prefs();
    out->SetBool("enabled", prefs.GetBool(vpn::kEnabledKey));
    out->SetString("scope", prefs.GetString(vpn::kScopeKey));
    out->SetBool("available", !EnginePath().empty());
    out->SetBool("defaultProfile", is_default_);
    out->SetInt("count", static_cast<int>(locations_.size()));
    out->SetDictionary("normal", TargetDict(false));
    const VpnFeature* d = GetHub().default_instance;
    if (d) {
      out->SetDictionary("private", d->TargetDict(true));
    } else {
      CefRefPtr<CefDictionaryValue> off = CefDictionaryValue::Create();
      off->SetBool("on", false);
      off->SetString("state", "off");
      out->SetDictionary("private", off);
    }
#if VEYRA_TEST_HOOKS
    // What the contexts really use (tests/vpn): the proxy server ("" = not a fixed server), its mode, WebRTC.
    CefRefPtr<CefDictionaryValue> prefs_now = CefDictionaryValue::Create();
    CefRefPtr<CefRequestContext> ctx = host_->RequestContext();
    prefs_now->SetString("normalProxy", ProxyServerOf(ctx));
    prefs_now->SetString("normalMode", ProxyModeOf(ctx));
    CefRefPtr<CefValue> webrtc = ctx ? ctx->GetPreference(privacy::kWebRtcIpHandlingPref) : nullptr;
    prefs_now->SetString("normalWebrtc",
                         webrtc && webrtc->GetType() == VTYPE_STRING ? webrtc->GetString().ToString() : "");
    if (CefRefPtr<CefRequestContext> p = host_->PrivateRequestContext()) {
      prefs_now->SetString("privateProxy", ProxyServerOf(p));
      prefs_now->SetString("privateMode", ProxyModeOf(p));
      CefRefPtr<CefValue> pw = p->GetPreference(privacy::kWebRtcIpHandlingPref);
      prefs_now->SetString("privateWebrtc", pw && pw->GetType() == VTYPE_STRING ? pw->GetString().ToString() : "");
    }
    prefs_now->SetString("globalProxy", ProxyServerOf(CefRequestContext::GetGlobalContext()));
    prefs_now->SetInt("refuserPort", vpn::RefuserPort());
    for (const auto& [id, t] : tunnels_) {
      if (t.process) prefs_now->SetInt("pid_" + id, t.process->pid());
      prefs_now->SetInt("port_" + id, t.port);
      prefs_now->SetInt("rejected_" + id, static_cast<int>(t.rejected));
    }
    out->SetDictionary("debug", prefs_now);
#endif
    return out;
  }

  void BroadcastStatus() {
    if (host_) host_->Broadcast("vpn.changed", StatusDict());
  }

 private:
  // ------------------------------------------------------------ desired state

  Scope CurrentScope() const { return vpn::ParseScope(host_->Prefs().GetString(vpn::kScopeKey)); }

  std::string NormalLocation() const {
    if (!host_) return {};
    const prefs::Prefs& prefs = host_->Prefs();
    if (!prefs.GetBool(vpn::kEnabledKey) || !vpn::CoversNormal(CurrentScope())) return {};
    const std::string id = prefs.GetString(vpn::kLocationKey);
    return FindLocation(id) ? id : std::string();
  }

  std::string PrivateLocation() const {
    if (!host_ || !is_default_) return {};
    const prefs::Prefs& prefs = host_->Prefs();
    if (!prefs.GetBool(vpn::kEnabledKey) || !vpn::CoversPrivate(CurrentScope())) return {};
    std::string id = prefs.GetString(vpn::kPrivateLocationKey);
    if (id.empty() || !FindLocation(id)) id = prefs.GetString(vpn::kLocationKey);
    return FindLocation(id) ? id : std::string();
  }

  const Location* FindLocation(const std::string& id) const {
    if (id.empty()) return nullptr;
    for (const Location& l : locations_) {
      if (l.id == id) return &l;
    }
    return nullptr;
  }
  Location* FindLocation(const std::string& id) {
    return const_cast<Location*>(static_cast<const VpnFeature*>(this)->FindLocation(id));
  }

  std::string EnginePath() const {
#if VEYRA_TEST_HOOKS
    CefRefPtr<CefCommandLine> cl = CefCommandLine::GetGlobalCommandLine();
    if (cl && cl->HasSwitch(kEngineTestSwitch)) {
      const std::string p = cl->GetSwitchValue(kEngineTestSwitch).ToString();
      return vpn::EngineBinaryExists(p) ? p : std::string();
    }
#endif
    return vpn::FindEngineBinary();
  }

  void TrackBrowser(const TabInfo& info) {
    if (!info.browser_id || !info.is_private) return;
    std::lock_guard<std::mutex> lock(gate_->mutex);
    gate_->private_browsers.insert(info.browser_id);
  }

  // Starts / stops engines for what the prefs ask, then points the contexts and the gate at them.
  void Reconcile() {
    if (!host_) return;
    const std::string n = NormalLocation();
    const std::string p = PrivateLocation();
    for (auto it = tunnels_.begin(); it != tunnels_.end();) {
      if (it->first != n && it->first != p) {
        StopProcess(std::move(it->second.process));
        it = tunnels_.erase(it);
      } else {
        ++it;
      }
    }
    for (const std::string& id : {n, p}) {
      if (!id.empty() && !tunnels_.count(id)) {
        tunnels_[id].location_id = id;
        LaunchTunnel(id);
      }
    }
    ApplyContexts(0);
    UpdateStats();
    Changed();
  }

  void Changed() {
    UpdateNetWatch();
    UpdateGate();
    BroadcastStatus();
    if (is_default_) {
      for (VpnFeature* f : GetHub().instances) {
        if (f != this) f->BroadcastStatus();
      }
    }
  }

  void UpdateGate() {
    gate_->normal_blocked.store(Blocked(false));
    if (is_default_) g_private_blocked.store(Blocked(true));
  }

  int PortFor(const std::string& id) const {
    auto it = tunnels_.find(id);
    // A running engine's port, also while its tunnel is down (it refuses by itself, and its connections survive a
    // short outage); the refuser port while no engine listens.
    if (it != tunnels_.end() && it->second.port > 0 && it->second.process && it->second.state != TunnelState::kFailed) {
      return it->second.port;
    }
    return vpn::RefuserPort();
  }

  // Points |context| at |port| (0: no proxy of ours; |direct|: explicitly direct, so a private context does not
  // read the Default profile's proxy through). Closes existing connections when the route changed.
  bool RouteContext(CefRefPtr<CefRequestContext> context, int port, bool direct) {
    if (!context) return true;
    const std::string before = ProxyServerOf(context);
    bool ok;
    if (port > 0) {
      ok = SetPref(context, kProxyPref, ProxyValue(port, bypass_));
    } else if (direct) {
      ok = SetPref(context, kProxyPref, DirectValue());
    } else {
      ok = SetPref(context, kProxyPref, nullptr);
    }
    const std::string after = ProxyServerOf(context);
    const std::string refuser = vpn::SocksServer(vpn::RefuserPort());
    // Direct -> VPN, or one engine -> another: drop every open connection (keep-alive, HTTP/2, WebSockets) so
    // nothing keeps using the old route. The refuser -> engine step has nothing open to drop.
    if (ok && before != after && !after.empty() && !(before == refuser)) {
      context->CloseAllConnections(new NoopCompletion());
    }
    return ok;
  }

  void ApplyWebRtc(CefRefPtr<CefRequestContext> context, bool on, bool is_private) {
    if (!context) return;
    if (on) {
      SetPref(context, privacy::kWebRtcIpHandlingPref, StringValue(kWebRtcProxied));
    } else if (is_private) {
      SetPref(context, privacy::kWebRtcIpHandlingPref, nullptr);  // read through from the Default profile
    } else {
      const std::string own(privacy::ChromiumWebRtcPolicy(host_->Prefs().GetString(privacy::kWebRtcPolicyKey)));
      SetPref(context, privacy::kWebRtcIpHandlingPref, StringValue(own));
    }
  }

  void ApplyPrivate(CefRefPtr<CefRequestContext> context) {
    if (!context || !host_ || !is_default_) return;
    const std::string n = NormalLocation();
    const std::string p = PrivateLocation();
    const std::string global_before = ProxyServerOf(CefRequestContext::GetGlobalContext());
    RouteContext(context, p.empty() ? 0 : PortFor(p), /*direct=*/p.empty() && !n.empty());
    ApplyWebRtc(context, !p.empty(), /*is_private=*/true);
    // The private context's prefs must stay its own (an in-memory overlay); never let them reach the profile.
    const std::string global_after = ProxyServerOf(CefRequestContext::GetGlobalContext());
    if (global_after != global_before) LOG(ERROR) << "vpn: the private windows' proxy reached the Default profile";
  }

  void ApplyContexts(int attempt) {
    if (!host_) return;
    const std::string n = NormalLocation();
    CefRefPtr<CefRequestContext> context = host_->RequestContext();
    const bool ok = RouteContext(context, n.empty() ? 0 : PortFor(n), false);
    ApplyWebRtc(context, !n.empty(), false);
    if (is_default_) ApplyPrivate(host_->PrivateRequestContext());
    if (!ok && attempt < 100) {
      // A new profile's context is still initializing (the gate holds meanwhile).
      PostDelayedToUi(
          [alive = alive_, this, attempt] {
            if (*alive) ApplyContexts(attempt + 1);
          },
          50);
    } else if (!ok) {
      LOG(ERROR) << "vpn: cannot set the profile's proxy";
    }
  }

  // ------------------------------------------------------------ engines

  void LaunchTunnel(const std::string& id) {
    auto it = tunnels_.find(id);
    if (it == tunnels_.end()) return;
    Tunnel& t = it->second;
    const int gen = ++t.generation;
    t.port = 0;
    t.stats_on = false;
    if (t.state != TunnelState::kReconnecting) t.state = TunnelState::kStarting;
    const std::string path = EnginePath();
    if (path.empty()) {
      Fail(id, "The VPN engine is missing from this copy of Veyra.");
      return;
    }
    const Location* loc = FindLocation(id);
    if (!loc) return;
    const std::string item = vpn::KeyItemName(profile_dir_, id);
    std::thread([alive = alive_, this, id, gen, path, item] {
      crypto::KeystoreItem keys = crypto::KeystoreRead(item);
      auto shared = std::make_shared<crypto::KeystoreItem>(std::move(keys));
      PostToUi([alive, this, id, gen, path, shared] {
        if (*alive) OnKeys(id, gen, path, *shared);
        crypto::Wipe(shared->value);
      });
    }).detach();
  }

  void OnKeys(const std::string& id, int gen, const std::string& path, const crypto::KeystoreItem& keys) {
    auto it = tunnels_.find(id);
    if (it == tunnels_.end() || it->second.generation != gen) return;
    Tunnel& t = it->second;
    if (keys.not_found()) {
      Fail(id, "This location's keys are not in the system keystore any more. Import its file again.");
      return;
    }
    if (keys.error()) {
      t.error = "The system keystore did not hand out the keys. Trying again.";
      ScheduleRestart(id);
      return;
    }
    std::optional<vpn::KeySecret> secret = vpn::UnpackSecret(keys.value);
    const Location* loc = FindLocation(id);
    if (!secret || !loc) {
      Fail(id, "This location's keys are damaged. Import its file again.");
      return;
    }
    vpn::EngineProcess::Callbacks cb;
    cb.on_line = [alive = alive_, this, id, gen](std::string line) {
      PostToUi([alive, this, id, gen, line = std::move(line)] {
        if (*alive) OnEngineLine(id, gen, line);
      });
    };
    cb.on_exit = [alive = alive_, this, id, gen](int code) {
      PostToUi([alive, this, id, gen, code] {
        if (*alive) OnEngineExit(id, gen, code);
      });
    };
    std::string error;
    t.process = vpn::EngineProcess::Launch(path, std::move(cb), &error);
    if (!t.process) {
      LOG(WARNING) << "vpn: " << error;
      t.error = "The VPN engine did not start.";
      ScheduleRestart(id);
      return;
    }
    std::string up = vpn::UpCommand(gen, *loc, *secret);
    const bool sent = t.process->Write(up);
    crypto::Wipe(up);
    crypto::Wipe(secret->private_key);
    crypto::Wipe(secret->preshared_key);
    if (!sent) {
      t.error = "The VPN engine did not take the configuration.";
      return;  // on_exit follows.
    }
    UpdateStats();
    // No "ready" in time: restart.
    PostDelayedToUi(
        [alive = alive_, this, id, gen] {
          if (!*alive) return;
          auto i = tunnels_.find(id);
          if (i != tunnels_.end() && i->second.generation == gen && i->second.port == 0 &&
              i->second.state != TunnelState::kFailed) {
            LOG(WARNING) << "vpn: the engine did not get ready; restarting it";
            i->second.error = "The VPN engine did not answer.";
            RestartTunnel(id);
          }
        },
        kReadyTimeoutMs);
  }

  void OnEngineLine(const std::string& id, int gen, const std::string& line) {
    auto it = tunnels_.find(id);
    if (it == tunnels_.end() || it->second.generation != gen) return;
    Tunnel& t = it->second;
    std::optional<vpn::EngineEvent> ev = vpn::ParseEngineEvent(line);
    if (!ev) {
      VLOG(1) << "vpn: unexpected engine output";
      return;
    }
    switch (ev->type) {
      case vpn::EngineEvent::Type::kReady:
        t.port = ev->socks_port;
        if (t.state != TunnelState::kConnected) t.state = TunnelState::kConnecting;
        ApplyContexts(0);
        Changed();
        break;
      case vpn::EngineEvent::Type::kHandshake: {
        const bool was = t.state == TunnelState::kConnected;
        t.state = TunnelState::kConnected;
        t.rtt_ms = ev->rtt_ms;
        t.attempt = 0;
        t.error.clear();
        if (!was) {
          t.since_ms = NowMs();
          t.ever_connected = true;
        }
        if (Location* l = FindLocation(id)) {
          l->last_used_ms = NowMs();
          if (ev->rtt_ms > 0) l->last_rtt_ms = ev->rtt_ms;
          if (!was) SaveLocations();
        }
        ApplyContexts(0);
        Changed();
        break;
      }
      case vpn::EngineEvent::Type::kStats:
        t.rx = ev->rx;
        t.tx = ev->tx;
        if (host_) {
          CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
          d->SetString("location", id);
          d->SetDouble("rx", static_cast<double>(t.rx));
          d->SetDouble("tx", static_cast<double>(t.tx));
          host_->Broadcast("vpn.stats", d);
        }
        break;
      case vpn::EngineEvent::Type::kDown:
        if (ev->text == "requested") break;  // our own down (the engine is being stopped)
        // The engine keeps retrying by itself and sends a handshake when the server answers again.
        LOG(WARNING) << "vpn: tunnel down: " << ev->text;
        t.state = TunnelState::kReconnecting;
        t.since_ms = 0;
        t.error = ev->text == "no_handshake" ? "The VPN server does not answer." : "The connection to the VPN server dropped.";
        Changed();
        break;
      case vpn::EngineEvent::Type::kError:
        LOG(WARNING) << "vpn: engine error " << ev->code << ": " << ev->text;
        if (ev->code == "bad_config" || ev->code == "bad_command") {
          // The engine refused this location's configuration: retrying cannot help.
          Fail(id, "The VPN engine refused this location's file" + (ev->text.empty() ? std::string(".") : ": " + ev->text) +
                       " Replace the file in Settings.");
        } else if (ev->code == "endpoint") {
          t.error = "The VPN server's name could not be found. Trying again.";
          RestartTunnel(id);
        } else if (t.port == 0) {
          // The up failed (socket, listen, ...): no tunnel. Start again with the backoff.
          t.error = "The VPN could not start. Trying again.";
          RestartTunnel(id);
        } else {
          t.error = ev->text;
          Changed();
        }
        break;
      case vpn::EngineEvent::Type::kClientRejected:
        // Another local program tried this engine's proxy (or, if Chromium's own network process ever were, pages
        // would fail: the e2e checks the count stays 0).
        LOG(WARNING) << "vpn: the engine refused a local program (" << ev->count << " so far): " << ev->text;
        t.rejected = ev->count;
        break;
      default:
        break;
    }
  }

 public:
  // The network changed or the machine woke: every running engine handshakes again now (docs/bridge/vpn_engine.md).
  void NotifyNetworkChanged() {
    for (auto& [id, t] : tunnels_) {
      if (t.process) t.process->Write(vpn::NetworkChangedCommand());
    }
  }
  bool HasEngines() const {
    for (const auto& [id, t] : tunnels_) {
      if (t.process) return true;
    }
    return false;
  }

 private:
  void OnEngineExit(const std::string& id, int gen, int code) {
    auto it = tunnels_.find(id);
    if (it == tunnels_.end() || it->second.generation != gen) return;
    Tunnel& t = it->second;
    LOG(WARNING) << "vpn: engine exited (" << code << ")";
    StopProcess(std::move(t.process));
    t.port = 0;
    if (t.state == TunnelState::kFailed) return;
    if (t.error.empty()) t.error = "The VPN engine stopped.";
    ScheduleRestart(id);
  }

  void ScheduleRestart(const std::string& id) {
    auto it = tunnels_.find(id);
    if (it == tunnels_.end()) return;
    Tunnel& t = it->second;
    t.state = TunnelState::kReconnecting;
    t.port = 0;
    t.since_ms = 0;
    const int gen = ++t.generation;  // Late events of the old engine are ignored from now on.
    const int delay = vpn::RestartDelayMs(t.attempt++);
    ApplyContexts(0);
    Changed();
    PostDelayedToUi(
        [alive = alive_, this, id, gen] {
          if (!*alive) return;
          auto i = tunnels_.find(id);
          if (i != tunnels_.end() && i->second.generation == gen) LaunchTunnel(id);
        },
        delay);
  }

  void RestartTunnel(const std::string& id) {
    auto it = tunnels_.find(id);
    if (it == tunnels_.end()) return;
    StopProcess(std::move(it->second.process));
    ScheduleRestart(id);
  }

  void Fail(const std::string& id, const std::string& error) {
    auto it = tunnels_.find(id);
    if (it == tunnels_.end()) return;
    LOG(WARNING) << "vpn: " << error;
    StopProcess(std::move(it->second.process));
    it->second.state = TunnelState::kFailed;
    it->second.error = error;
    it->second.port = 0;
    ApplyContexts(0);
    Changed();
  }

  void UpdateStats() {
    const bool want = NowMs() < watch_until_ms_;
    for (auto& [id, t] : tunnels_) {
      if (t.process && t.stats_on != want) {
        t.stats_on = want;
        t.process->Write(vpn::StatsCommand(want));
      }
    }
    if (want && !stats_timer_) {
      stats_timer_ = true;
      PostDelayedToUi(
          [alive = alive_, this] {
            if (!*alive) return;
            stats_timer_ = false;
            UpdateStats();
          },
          kWatchLeaseMs + 500);
    }
  }

  // ------------------------------------------------------------ storage

  void SaveLocations() { host_->Prefs().Set(vpn::kLocationsKey, vpn::SerializeLocations(locations_)); }

  CefRefPtr<CefDictionaryValue> LocationDict(const Location& l) const {
    CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
    d->SetString("id", l.id);
    d->SetString("name", l.name);
    d->SetString("country", l.country);
    d->SetString("city", l.city);
    d->SetBool("favorite", l.favorite);
    d->SetDouble("created", static_cast<double>(l.created_ms));
    d->SetDouble("lastUsed", static_cast<double>(l.last_used_ms));
    d->SetInt("rtt", l.last_rtt_ms);
    d->SetString("host", l.endpoint_host);
    d->SetInt("port", l.endpoint_port);
    d->SetList("addresses", StringList(l.addresses));
    d->SetList("dns", StringList(l.dns));
    d->SetBool("ipv6", std::any_of(l.addresses.begin(), l.addresses.end(),
                                   [](const std::string& a) { return a.find(':') != std::string::npos; }));
    d->SetBool("presharedKey", l.has_preshared_key);
    return d;
  }

  CefRefPtr<CefDictionaryValue> ListDict() const {
    CefRefPtr<CefDictionaryValue> out = CefDictionaryValue::Create();
    CefRefPtr<CefListValue> list = CefListValue::Create();
    for (const Location& l : locations_) list->SetDictionary(list->GetSize(), LocationDict(l));
    out->SetList("locations", list);
    const prefs::Prefs& prefs = host_->Prefs();
    out->SetString("location", prefs.GetString(vpn::kLocationKey));
    out->SetString("privateLocation", prefs.GetString(vpn::kPrivateLocationKey));
    out->SetString("scope", prefs.GetString(vpn::kScopeKey));
    out->SetBool("enabled", prefs.GetBool(vpn::kEnabledKey));
    out->SetList("bypass", StringList(bypass_));
    std::vector<std::string> builtin;
    for (std::string_view b : vpn::BuiltinBypass()) builtin.emplace_back(b);
    out->SetList("builtinBypass", StringList(builtin));
    out->SetBool("defaultProfile", is_default_);
    return out;
  }

  struct ImportItem {
    std::string name;
    std::string text;
  };

  struct Prepared {
    std::string file;
    bool ok = false;
    std::string error;
    Location location;
    std::vector<std::string> ignored;
    std::vector<uint8_t> secret;  // packed; wiped after the keystore write
  };

  void Import(const BridgeRequest& request, BridgeCallback callback) {
    if (request.args->GetType("files") != VTYPE_LIST) {
      ReplyError(callback, 400, "files: expected [{name, text}]");
      return;
    }
    CefRefPtr<CefListValue> files = request.args->GetList("files");
    if (files->GetSize() == 0 || files->GetSize() > kMaxImportFiles) {
      ReplyError(callback, 400, "files: 1 to 50 files");
      return;
    }
    auto prepared = std::make_shared<std::vector<Prepared>>();
    size_t room = vpn::kMaxLocations > locations_.size() ? vpn::kMaxLocations - locations_.size() : 0;
    for (size_t i = 0; i < files->GetSize(); ++i) {
      Prepared p;
      CefRefPtr<CefDictionaryValue> f = files->GetDictionary(i);
      std::optional<std::string> name = f ? StrArg(f, "name", 512) : std::nullopt;
      std::optional<std::string> text = f ? StrArg(f, "text", vpn::kMaxConfigBytes) : std::nullopt;
      p.file = name ? *name : std::string("pasted");
      if (!text) {
        p.error = "Not a WireGuard configuration (or larger than 64 KB).";
        prepared->push_back(std::move(p));
        continue;
      }
      vpn::ParseResult parsed = vpn::ParseWgConfig(*text);
      if (!parsed.config) {
        p.error = parsed.error;
        prepared->push_back(std::move(p));
        continue;
      }
      const vpn::WgConfig& cfg = *parsed.config;
      const bool duplicate =
          std::any_of(locations_.begin(), locations_.end(), [&](const Location& l) {
            return l.peer_public_key == cfg.peer.public_key && l.addresses == cfg.addresses &&
                   l.endpoint_host == cfg.peer.endpoint_host && l.endpoint_port == cfg.peer.endpoint_port;
          }) ||
          std::any_of(prepared->begin(), prepared->end(), [&](const Prepared& q) {
            return q.ok && q.location.peer_public_key == cfg.peer.public_key &&
                   q.location.addresses == cfg.addresses && q.location.endpoint_host == cfg.peer.endpoint_host;
          });
      if (duplicate) {
        p.error = "Already imported.";
        prepared->push_back(std::move(p));
        continue;
      }
      if (room == 0) {
        p.error = "Veyra keeps at most 200 locations.";
        prepared->push_back(std::move(p));
        continue;
      }
      std::optional<vpn::KeySecret> secret = vpn::SecretFromConfig(cfg);
      if (!secret) {
        p.error = "The keys could not be read.";
        prepared->push_back(std::move(p));
        continue;
      }
      vpn::LocationGuess g = vpn::GuessLocation(p.file, cfg.hint_country, cfg.hint_city, cfg.peer.endpoint_host);
      std::string display = !cfg.hint_name.empty() ? cfg.hint_name : g.name;
      std::optional<std::string> clean = vpn::CleanLocationName(display);
      p.location = vpn::LocationFromConfig(cfg, NewLocationId(), clean ? *clean : std::string("WireGuard"), g.country,
                                           g.city, NowMs());
      p.ignored = cfg.ignored;
      p.secret = vpn::PackSecret(*secret);
      crypto::Wipe(secret->private_key);
      crypto::Wipe(secret->preshared_key);
      p.ok = true;
      --room;
      prepared->push_back(std::move(p));
    }
    // Keystore writes off the UI thread.
    const std::string dir = profile_dir_;
    std::thread([alive = alive_, this, prepared, dir, callback] {
      for (Prepared& p : *prepared) {
        if (!p.ok) continue;
        if (!crypto::KeystorePut(vpn::KeyItemName(dir, p.location.id), p.secret)) {
          p.ok = false;
          p.error = "The system keystore did not save the keys.";
        }
        crypto::Wipe(p.secret);
      }
      PostToUi([alive, this, prepared, callback] {
        if (!*alive) {
          ReplyError(callback, 503, "the profile closed");
          return;
        }
        FinishImport(*prepared, callback);
      });
    }).detach();
  }

  void FinishImport(std::vector<Prepared>& prepared, BridgeCallback callback) {
    CefRefPtr<CefListValue> results = CefListValue::Create();
    int added = 0;
    std::string first;
    for (Prepared& p : prepared) {
      CefRefPtr<CefDictionaryValue> r = CefDictionaryValue::Create();
      r->SetString("file", p.file);
      r->SetBool("ok", p.ok);
      if (p.ok) {
        locations_.push_back(p.location);
        if (first.empty()) first = p.location.id;
        r->SetDictionary("location", LocationDict(p.location));
        r->SetList("ignored", StringList(p.ignored));
        ++added;
      } else {
        r->SetString("error", p.error);
      }
      results->SetDictionary(results->GetSize(), r);
    }
    if (added) {
      SaveLocations();
      prefs::Prefs& prefs = host_->Prefs();
      if (!FindLocation(prefs.GetString(vpn::kLocationKey))) prefs.Set(vpn::kLocationKey, first);
      Reconcile();
    }
    CefRefPtr<CefDictionaryValue> out = CefDictionaryValue::Create();
    out->SetInt("added", added);
    out->SetList("results", results);
    ReplyDictionary(callback, out);
  }

  void Replace(const BridgeRequest& request, BridgeCallback callback) {
    std::optional<std::string> id = StrArg(request.args, "id", 16);
    std::optional<std::string> text = StrArg(request.args, "text", vpn::kMaxConfigBytes);
    if (!id || !FindLocation(*id) || !text) {
      ReplyError(callback, 400, "id: an imported location; text: its new WireGuard file");
      return;
    }
    vpn::ParseResult parsed = vpn::ParseWgConfig(*text);
    if (!parsed.config) {
      ReplyError(callback, 422, parsed.error);
      return;
    }
    std::optional<vpn::KeySecret> secret = vpn::SecretFromConfig(*parsed.config);
    if (!secret) {
      ReplyError(callback, 422, "The keys could not be read.");
      return;
    }
    auto blob = std::make_shared<std::vector<uint8_t>>(vpn::PackSecret(*secret));
    crypto::Wipe(secret->private_key);
    crypto::Wipe(secret->preshared_key);
    auto cfg = std::make_shared<vpn::WgConfig>(std::move(*parsed.config));
    crypto::Wipe(cfg->private_key);
    crypto::Wipe(cfg->peer.preshared_key);
    const std::string item = vpn::KeyItemName(profile_dir_, *id);
    std::thread([alive = alive_, this, blob, cfg, item, id = *id, callback] {
      const bool ok = crypto::KeystorePut(item, *blob);
      crypto::Wipe(*blob);
      PostToUi([alive, this, ok, cfg, id, callback] {
        if (!*alive) {
          ReplyError(callback, 503, "the profile closed");
          return;
        }
        if (!ok) {
          ReplyError(callback, 500, "The system keystore did not save the keys.");
          return;
        }
        Location* l = FindLocation(id);
        if (!l) {
          ReplyError(callback, 404, "unknown location");
          return;
        }
        // Keep the owner's name, country and favorite; take everything of the connection from the new file.
        Location fresh = vpn::LocationFromConfig(*cfg, l->id, l->name, l->country, l->city, l->created_ms);
        fresh.favorite = l->favorite;
        fresh.last_used_ms = l->last_used_ms;
        *l = fresh;
        SaveLocations();
        if (tunnels_.count(id)) RestartTunnel(id);
        ReplyDictionary(callback, LocationDict(*l));
        Changed();
      });
    }).detach();
  }

  void Update(const BridgeRequest& request, BridgeCallback callback) {
    std::optional<std::string> id = StrArg(request.args, "id", 16);
    Location* l = id ? FindLocation(*id) : nullptr;
    if (!l) {
      ReplyError(callback, 404, "unknown location");
      return;
    }
    if (request.args->HasKey("name")) {
      std::optional<std::string> raw = StrArg(request.args, "name", 512);
      std::optional<std::string> name = raw ? vpn::CleanLocationName(*raw) : std::nullopt;
      if (!name) {
        ReplyError(callback, 400, "name: 1 to 60 characters");
        return;
      }
      l->name = *name;
    }
    if (request.args->HasKey("country")) {
      std::optional<std::string> c = StrArg(request.args, "country", 2);
      if (!c || (!c->empty() && !vpn::IsCountryCode(*c))) {
        ReplyError(callback, 400, "country: a two-letter country code or \"\"");
        return;
      }
      std::string up = *c;
      for (char& ch : up) ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
      if (up != l->country) l->city.clear();
      l->country = up;
    }
    if (request.args->HasKey("city")) {
      std::optional<std::string> c = StrArg(request.args, "city", 120);
      std::optional<std::string> city = c ? vpn::CleanLocationName(*c) : std::nullopt;
      l->city = city ? city->substr(0, 40) : std::string();
    }
    if (std::optional<bool> fav = BoolArg(request.args, "favorite")) l->favorite = *fav;
    SaveLocations();
    ReplyDictionary(callback, LocationDict(*l));
    Changed();
  }

  void Remove(const BridgeRequest& request, BridgeCallback callback) {
    std::optional<std::string> id = StrArg(request.args, "id", 16);
    if (!id || !FindLocation(*id)) {
      ReplyError(callback, 404, "unknown location");
      return;
    }
    const Location removed = *FindLocation(*id);
    locations_.erase(std::remove_if(locations_.begin(), locations_.end(),
                                    [&](const Location& l) { return l.id == *id; }),
                     locations_.end());
    SaveLocations();
    prefs::Prefs& prefs = host_->Prefs();
    // The location in use goes away: the next one of the same country (else any; else the VPN turns off). The
    // owner confirmed the removal in the UI.
    auto successor = [&]() -> std::string {
      for (const Location& l : locations_) {
        if (!removed.country.empty() && l.country == removed.country) return l.id;
      }
      return locations_.empty() ? std::string() : locations_.front().id;
    };
    if (prefs.GetString(vpn::kLocationKey) == *id) {
      const std::string next = successor();
      prefs.Set(vpn::kLocationKey, next);
      if (next.empty()) prefs.Set(vpn::kEnabledKey, false);
    }
    if (prefs.GetString(vpn::kPrivateLocationKey) == *id) prefs.Set(vpn::kPrivateLocationKey, std::string());
    const std::string item = vpn::KeyItemName(profile_dir_, *id);
    std::thread([item] { crypto::KeystoreDelete(item); }).detach();
    Reconcile();
    ReplyDictionary(callback, ListDict());
  }

  void Set(const BridgeRequest& request, BridgeCallback callback) {
    prefs::Prefs& prefs = host_->Prefs();
    std::optional<std::string> location;
    std::optional<std::string> private_location;
    std::optional<std::string> scope;
    if (request.args->HasKey("location")) {
      location = StrArg(request.args, "location", 16);
      if (!location || !FindLocation(*location)) {
        ReplyError(callback, 400, "location: an imported location");
        return;
      }
    }
    if (request.args->HasKey("privateLocation")) {
      private_location = StrArg(request.args, "privateLocation", 16);
      if (!private_location || (!private_location->empty() && !FindLocation(*private_location))) {
        ReplyError(callback, 400, "privateLocation: an imported location or \"\"");
        return;
      }
    }
    if (request.args->HasKey("scope")) {
      scope = StrArg(request.args, "scope", 16);
      if (!scope || (*scope != "normal" && *scope != "private" && *scope != "all")) {
        ReplyError(callback, 400, "scope: \"normal\", \"private\" or \"all\"");
        return;
      }
    }
    std::optional<bool> enabled = BoolArg(request.args, "enabled");
    if (request.args->HasKey("enabled") && !enabled) {
      ReplyError(callback, 400, "enabled: true or false");
      return;
    }
    if (enabled && *enabled && locations_.empty()) {
      ReplyError(callback, 409, "Import a WireGuard file first.");
      return;
    }
    if (location) prefs.Set(vpn::kLocationKey, *location);
    if (private_location) prefs.Set(vpn::kPrivateLocationKey, *private_location);
    if (scope) prefs.Set(vpn::kScopeKey, *scope);
    if (enabled) {
      if (*enabled && !FindLocation(prefs.GetString(vpn::kLocationKey))) {
        // On without a chosen location: a favorite, else the last used, else the first.
        const Location* pick = nullptr;
        for (const Location& l : locations_) {
          if (l.favorite && (!pick || l.last_used_ms > pick->last_used_ms)) pick = &l;
        }
        if (!pick) {
          for (const Location& l : locations_) {
            if (!pick || l.last_used_ms > pick->last_used_ms) pick = &l;
          }
        }
        prefs.Set(vpn::kLocationKey, pick->id);
      }
      prefs.Set(vpn::kEnabledKey, *enabled);
    }
    if (const Location* l = FindLocation(prefs.GetString(vpn::kLocationKey)); l && location) {
      // Picked from the list: remember it as last used (the picker's "Recent").
      FindLocation(l->id)->last_used_ms = NowMs();
      SaveLocations();
    }
    // A location switch while on restarts its tunnel through Reconcile (a new id = a new engine).
    Reconcile();
    ReplyDictionary(callback, StatusDict());
  }

  void SetBypass(const BridgeRequest& request, BridgeCallback callback) {
    if (request.args->GetType("entries") != VTYPE_LIST) {
      ReplyError(callback, 400, "entries: expected a list of site names or addresses");
      return;
    }
    CefRefPtr<CefListValue> list = request.args->GetList("entries");
    std::vector<std::string> entries;
    CefRefPtr<CefListValue> rejected = CefListValue::Create();
    for (size_t i = 0; i < list->GetSize() && i < 200; ++i) {
      if (list->GetType(i) != VTYPE_STRING) continue;
      const std::string raw = list->GetString(i).ToString().substr(0, 300);
      std::string why;
      std::optional<std::string> n = vpn::NormalizeBypassEntry(raw, &why);
      if (n && entries.size() >= vpn::kMaxBypassEntries) {
        n.reset();
        why = "at most 50 entries";
      }
      if (!n) {
        CefRefPtr<CefDictionaryValue> r = CefDictionaryValue::Create();
        r->SetString("entry", raw);
        r->SetString("error", why);
        rejected->SetDictionary(rejected->GetSize(), r);
        continue;
      }
      if (std::find(entries.begin(), entries.end(), *n) == entries.end()) entries.push_back(*n);
    }
    bypass_ = entries;
    host_->Prefs().Set(vpn::kBypassKey, vpn::BypassText(entries));
    {
      std::lock_guard<std::mutex> lock(gate_->mutex);
      gate_->bypass = bypass_;
    }
    ApplyContexts(0);
    CefRefPtr<CefDictionaryValue> out = CefDictionaryValue::Create();
    out->SetList("entries", StringList(entries));
    out->SetList("rejected", rejected);
    ReplyDictionary(callback, out);
    Changed();
  }

  FeatureHost* host_ = nullptr;
  std::shared_ptr<bool> alive_;
  std::shared_ptr<GateState> gate_;
  CefRefPtr<GateHandler> handler_;
  std::string profile_dir_;
  bool is_default_ = false;
  bool quitting_ = false;
  int prefs_observer_ = 0;
  int private_hook_ = 0;
  std::vector<Location> locations_;
  std::vector<std::string> bypass_;
  std::map<std::string, Tunnel> tunnels_;
  int64_t watch_until_ms_ = 0;
  bool stats_timer_ = false;
};

// The network watch runs while any profile has an engine (UI thread).
void UpdateNetWatch() {
  bool any = false;
  for (VpnFeature* f : GetHub().instances) any = any || f->HasEngines();
  if (any) {
    vpn::StartNetWatch([] {
      LOG(INFO) << "vpn: network changed or woke: engines handshake again";
      for (VpnFeature* f : GetHub().instances) f->NotifyNetworkChanged();
    });
  } else {
    vpn::StopNetWatch();
  }
}

}  // namespace

VEYRA_REGISTER_FEATURE(VpnFeature);

}  // namespace veyra
