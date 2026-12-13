// "agent" feature (AGT-*, docs/bridge/agent.md): the Veyra Agent Connector. Veyra runs a local MCP server so
// Claude (Claude Code, the Claude desktop app, any MCP client) can use this profile's browser through tools.
// Off by default. This feature owns the profile's prefs, its token (OS keystore), its Connector (tool calls,
// approvals, activity log), its MCP Endpoint and the "agent.*" bridge commands of Settings -> Claude & agents
// and of the sidebar's approval cards / active-session pill. The HTTP listener is process-wide
// (agent_server.h); each enabled profile registers there with its own token.

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>

#include "app/features/agent/agent_connector.h"
#include "app/features/agent/agent_endpoint.h"
#include "app/features/agent/page_access.h"
#include "app/features/agent/agent_token.h"
#include "app/features/agent/core/policy.h"
#include "app/features/feature.h"
#include "app/services/prefs/prefs.h"
#include "app/services/util/utf8_path.h"
#include "include/base/cef_callback.h"
#include "include/base/cef_logging.h"
#include "include/cef_command_line.h"
#include "include/cef_task.h"
#include "include/wrapper/cef_closure_task.h"
#include "include/wrapper/cef_helpers.h"

namespace veyra {
namespace {

using agent::Connector;
using agent::Endpoint;

class AgentFeature : public Feature {
 public:
  AgentFeature() = default;
  ~AgentFeature() override { Shutdown(); }

  std::string_view name() const override { return "agent"; }

  void Start(FeatureHost& host) override {
    host_ = &host;
    prefs::Prefs& prefs = host.Prefs();
    if (!prefs.IsRegistered(agent::kPrefEnabled)) {
      prefs.Register(agent::kPrefEnabled, false);
      prefs.Register(agent::kPrefPort, int64_t{agent::kDefaultPort});
      prefs.Register(agent::kPrefPolicyRead, std::string("allow"));
      prefs.Register(agent::kPrefPolicyAct, std::string("allow"));
      prefs.Register(agent::kPrefPolicySensitive, std::string("ask"));
      prefs.Register(agent::kPrefBrowsing, std::string("own"));
    }
    if (!prefs.IsRegistered(agent::kPrefPolicyVaultContent)) {
      prefs.Register(agent::kPrefPolicyVaultContent, std::string("ask"));
    }
    profile_dir_ = agent::ProfileDirOf(host.DataDir());
    connector_ = std::make_shared<Connector>(host);
    connector_->set_policy(PolicyFromPrefs());
    connector_->set_browsing(prefs.GetString(agent::kPrefBrowsing));
    connector_->on_change = [this]() { ScheduleStateEvent(); };
    endpoint_ = std::make_unique<Endpoint>(connector_);
    endpoint_->on_sessions_changed = [this]() { ScheduleStateEvent(); };
    observer_ = prefs.AddObserver([this](const std::string& key) {
      if (key.rfind("agent.", 0) != 0 || !connector_) return;
      connector_->set_policy(PolicyFromPrefs());
      connector_->set_browsing(host_->Prefs().GetString(agent::kPrefBrowsing));
      if (key == agent::kPrefEnabled || key == agent::kPrefPort) ApplyEnabled();
      ScheduleStateEvent();
    });
    ApplyEnabled();
    ScheduleTick();
  }

  void Shutdown() override {
    if (host_ && observer_) host_->Prefs().RemoveObserver(observer_);
    observer_ = 0;
    if (connector_) {
      connector_->on_change = nullptr;
      connector_->CancelAll("Veyra is closing this profile");
    }
    if (endpoint_) {
      endpoint_->on_sessions_changed = nullptr;
      endpoint_->Stop();
      RemoveEndpointFile();
    }
    endpoint_.reset();
    connector_.reset();
    *alive_ = false;
    host_ = nullptr;
  }

  // The agent world of a closed tab goes (page_access.cc).
  void OnTabClosed(const TabInfo& info, bool window_closing) override {
    agent::ForgetPage(info.tab_id);
    if (connector_ && connector_->AgentWindowId()) ScheduleStateEvent();
  }
  // The agent window's sidebar finds itself by its tabs (agentWindowTabs): new tabs there change the state.
  void OnTabCreated(const TabInfo& info) override {
    if (connector_ && !info.is_private && info.window_id == connector_->AgentWindowId()) ScheduleStateEvent();
  }

  bool AllowCommandFromPage(std::string_view page_host, std::string_view cmd) const override {
    // Settings -> Claude & agents. The sidebar ("ui") may call every command (approval cards, Stop).
    return page_host == "settings" &&
           (cmd == "agent.get" || cmd == "agent.set" || cmd == "agent.log" || cmd == "agent.clearLog" ||
            cmd == "agent.stop" || cmd == "agent.answer" || cmd == "agent.token" ||
            cmd == "agent.regenerateToken");
  }

  void HandleCommand(const BridgeRequest& request, BridgeCallback callback) override {
    CEF_REQUIRE_UI_THREAD();
    if (!host_ || !connector_) return ReplyError(callback, 503, "unavailable");
    // Defense in depth: the connector's own commands never come from an agent (the allowlist refuses them).
    if (request.page_host == "agent") return ReplyError(callback, 403, "forbidden");
    const std::string& cmd = request.cmd;
    const CefRefPtr<CefDictionaryValue>& args = request.args;
    prefs::Prefs& prefs = host_->Prefs();
    if (cmd == "agent.get") return ReplyDictionary(callback, StateDict());
    if (cmd == "agent.set") return Set(args, callback);
    if (cmd == "agent.answer") {
      // {id, answer: "once" | "session" | "deny"}
      const std::optional<agent::Answer> answer =
          args->GetType("answer") == VTYPE_STRING ? agent::ParseAnswer(args->GetString("answer").ToString())
                                                  : std::nullopt;
      if (!answer || (args->GetType("id") != VTYPE_INT && args->GetType("id") != VTYPE_DOUBLE)) {
        return ReplyError(callback, 400, "expected {id, answer: once|session|deny}");
      }
      const int64_t id = args->GetType("id") == VTYPE_INT ? args->GetInt("id")
                                                          : static_cast<int64_t>(args->GetDouble("id"));
      if (!connector_->Answer(id, *answer)) return ReplyError(callback, 404, "unknown approval");
      return ReplyOk(callback);
    }
    if (cmd == "agent.stop") {
      // AGT-007: ends every session, cancels every call and card, and turns the connector off until the user
      // turns it on again.
      Stop("the user pressed Stop in Veyra");
      return ReplyOk(callback);
    }
    if (cmd == "agent.log") {
      const int limit = args->GetType("limit") == VTYPE_INT ? std::clamp(args->GetInt("limit"), 1, 500) : 500;
      CefRefPtr<CefListValue> list = CefListValue::Create();
      for (const agent::ActivityEntry& e : connector_->log().Recent(static_cast<size_t>(limit))) {
        CefRefPtr<CefDictionaryValue> item = CefDictionaryValue::Create();
        item->SetDouble("id", static_cast<double>(e.id));
        item->SetDouble("time", static_cast<double>(e.time_ms));
        item->SetString("client", e.client);
        item->SetString("tool", e.tool);
        item->SetString("args", e.args);
        item->SetString("outcome", e.outcome);
        item->SetInt("durationMs", static_cast<int>(std::min<int64_t>(e.duration_ms, 1 << 30)));
        list->SetDictionary(list->GetSize(), item);
      }
      CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
      d->SetList("entries", list);
      return ReplyDictionary(callback, d);
    }
    if (cmd == "agent.clearLog") {
      connector_->log().Clear();
      ScheduleStateEvent();
      return ReplyOk(callback);
    }
    if (cmd == "agent.token") {
      // The settings page's Copy buttons (the setup commands carry it). Never sent in events or agent.get.
      if (request.page_host != "settings" && request.page_host != "ui") return ReplyError(callback, 403, "forbidden");
      std::string error;
      const std::string token = agent::LoadOrCreateToken(profile_dir_, &error);
      if (token.empty()) return ReplyError(callback, 503, error);
      CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
      d->SetString("token", token);
      return ReplyDictionary(callback, d);
    }
    if (cmd == "agent.regenerateToken") {
      std::string error;
      const std::string token = agent::RegenerateToken(profile_dir_, &error);
      if (token.empty()) return ReplyError(callback, 503, error);
      // Every connected client used the old token: end their sessions and serve the new one.
      endpoint_->EndSessions();
      connector_->CancelAll("the token was regenerated");
      connector_->Note("", "token", "regenerated; clients must use the new token");
      ApplyEnabled();
      return ReplyOk(callback);
    }
    (void)prefs;
    ReplyError(callback, 404, "unknown command");
  }

 private:
  void Set(CefRefPtr<CefDictionaryValue> args, BridgeCallback callback) {
    // Any of: enabled (bool), port (int), browsing ("own"|"current"), policy {read?, act?, sensitive?, vaultContent?}
    // ("allow"|"ask"). Everything is checked before anything changes.
    prefs::Prefs& prefs = host_->Prefs();
    if (args->HasKey("enabled") && args->GetType("enabled") != VTYPE_BOOL) {
      return ReplyError(callback, 400, "bad enabled");
    }
    int port = 0;
    if (args->HasKey("port")) {
      if (args->GetType("port") != VTYPE_INT) return ReplyError(callback, 400, "bad port");
      port = args->GetInt("port");
      if (port < agent::kMinPort || port > agent::kMaxPort) return ReplyError(callback, 400, "port must be 1024-65535");
    }
    std::string browsing;
    if (args->HasKey("browsing")) {
      browsing = args->GetType("browsing") == VTYPE_STRING ? args->GetString("browsing").ToString() : "";
      if (!agent::IsValidBrowsingMode(browsing)) return ReplyError(callback, 400, "bad browsing");
    }
    std::vector<std::pair<const char*, std::string>> policy;
    if (args->HasKey("policy")) {
      if (args->GetType("policy") != VTYPE_DICTIONARY) return ReplyError(callback, 400, "bad policy");
      CefRefPtr<CefDictionaryValue> p = args->GetDictionary("policy");
      static constexpr std::pair<const char*, const char*> kKeys[] = {{"read", agent::kPrefPolicyRead},
                                                                      {"act", agent::kPrefPolicyAct},
                                                                      {"sensitive", agent::kPrefPolicySensitive},
                                                                      {"vaultContent", agent::kPrefPolicyVaultContent}};
      for (const auto& [name, pref] : kKeys) {
        if (!p->HasKey(name)) continue;
        const std::string v = p->GetType(name) == VTYPE_STRING ? p->GetString(name).ToString() : "";
        if (!agent::ParseDecision(v)) return ReplyError(callback, 400, "bad policy value");
        policy.emplace_back(pref, v);
      }
    }
    if (port) prefs.Set(agent::kPrefPort, int64_t{port});
    if (!browsing.empty()) prefs.Set(agent::kPrefBrowsing, browsing);
    for (const auto& [pref, v] : policy) prefs.Set(pref, v);
    if (args->HasKey("enabled")) prefs.Set(agent::kPrefEnabled, args->GetBool("enabled"));
    ReplyDictionary(callback, StateDict());
  }

  void Stop(const std::string& why) {
    endpoint_->EndSessions();
    connector_->CancelAll(why);
    connector_->Note("", "stop", why);
    connector_->ReleaseAgentWindow();
    host_->Prefs().Set(agent::kPrefEnabled, false);  // ApplyEnabled via the observer.
  }

  // Listens (or not) as the prefs say.
  void ApplyEnabled() {
    if (!host_ || !endpoint_) return;
    prefs::Prefs& prefs = host_->Prefs();
    const bool enabled = prefs.GetBool(agent::kPrefEnabled);
    const int port = static_cast<int>(prefs.GetInt(agent::kPrefPort));
    if (!enabled) {
      if (endpoint_->running()) {
        endpoint_->Stop();
        connector_->CancelAll("the connector was turned off");
        connector_->Note("", "off", "connector turned off");
        connector_->ReleaseAgentWindow();
      }
      RemoveEndpointFile();
      error_.clear();
      ScheduleStateEvent();
      return;
    }
    std::string error;
    const std::string token = agent::LoadOrCreateToken(profile_dir_, &error);
    if (token.empty()) {
      endpoint_->Stop();
      error_ = error;
      ScheduleStateEvent();
      return;
    }
    if (endpoint_->running() && endpoint_->port() != port) endpoint_->Stop();
    error_ = endpoint_->Start(port, token);
    if (error_.empty()) {
      WriteEndpointFile(port);
    } else {
      LOG(WARNING) << "Agent connector: " << error_;
      RemoveEndpointFile();
    }
    ScheduleStateEvent();
  }

  // <profile>/Veyra/agent-endpoint.json: where the stdio shim (agent_stdio.cc) finds the port. No secrets.
  std::filesystem::path EndpointFile() const {
    const std::string dir = host_ ? host_->DataDir() : std::string();
    return dir.empty() ? std::filesystem::path() : PathFromUtf8(dir) / "agent-endpoint.json";
  }
  void WriteEndpointFile(int port) {
    const std::filesystem::path file = EndpointFile();
    if (file.empty()) return;
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    out << "{\"version\":1,\"port\":" << port << "}\n";
  }
  void RemoveEndpointFile() {
    const std::filesystem::path file = EndpointFile();
    std::error_code ec;
    if (!file.empty()) std::filesystem::remove(file, ec);
  }

  agent::Policy PolicyFromPrefs() const {
    agent::Policy p;
    prefs::Prefs& prefs = host_->Prefs();
    auto read = [&](const char* key, agent::Decision fallback) {
      return agent::ParseDecision(prefs.GetString(key)).value_or(fallback);
    };
    p.read = read(agent::kPrefPolicyRead, agent::Decision::kAllow);
    p.act = read(agent::kPrefPolicyAct, agent::Decision::kAllow);
    p.sensitive = read(agent::kPrefPolicySensitive, agent::Decision::kAsk);
    p.vault_content = read(agent::kPrefPolicyVaultContent, agent::Decision::kAsk);
    return p;
  }

  CefRefPtr<CefDictionaryValue> StateDict() const {
    CefRefPtr<CefDictionaryValue> d = CefDictionaryValue::Create();
    prefs::Prefs& prefs = host_->Prefs();
    const int64_t now = agent::NowSteadyMs();
    const int64_t wall = agent::NowWallMs();
    d->SetBool("enabled", prefs.GetBool(agent::kPrefEnabled));
    d->SetBool("listening", endpoint_ && endpoint_->running());
    if (!error_.empty()) d->SetString("error", error_);
    d->SetInt("port", static_cast<int>(prefs.GetInt(agent::kPrefPort)));
    d->SetInt("defaultPort", agent::kDefaultPort);
    d->SetString("profileDir", profile_dir_);
    // For the Claude desktop app's setup snippet (the stdio shim is this executable with --mcp-stdio).
    if (CefRefPtr<CefCommandLine> cl = CefCommandLine::GetGlobalCommandLine()) {
      d->SetString("exePath", cl->GetProgram().ToString());
      if (cl->HasSwitch("veyra-user-data-dir")) {
        d->SetString("userDataDir", cl->GetSwitchValue("veyra-user-data-dir").ToString());
      }
    }
    d->SetString("browsing", connector_->browsing());
    d->SetInt("agentWindowId", connector_->AgentWindowId());
    CefRefPtr<CefListValue> agent_tabs = CefListValue::Create();
    for (int id : connector_->AgentTabs()) agent_tabs->SetInt(agent_tabs->GetSize(), id);
    d->SetList("agentTabs", agent_tabs);
    // The sidebar of the agent window knows itself by its tabs (sidebars do not know their window id).
    CefRefPtr<CefListValue> window_tabs = CefListValue::Create();
    if (const int agent_window = connector_->AgentWindowId()) {
      for (const TabInfo& t : connector_->VisibleTabs()) {
        if (t.window_id == agent_window) window_tabs->SetInt(window_tabs->GetSize(), t.tab_id);
      }
    }
    d->SetList("agentWindowTabs", window_tabs);
    CefRefPtr<CefDictionaryValue> policy = CefDictionaryValue::Create();
    const agent::Policy& p = connector_->policy();
    policy->SetString("read", std::string(agent::DecisionName(p.read)));
    policy->SetString("act", std::string(agent::DecisionName(p.act)));
    policy->SetString("sensitive", std::string(agent::DecisionName(p.sensitive)));
    policy->SetString("vaultContent", std::string(agent::DecisionName(p.vault_content)));
    d->SetDictionary("policy", policy);
    d->SetInt("tools", static_cast<int>(connector_->registry().tools().size()));
    d->SetInt("inFlight", connector_->in_flight());
    d->SetBool("active", endpoint_ && endpoint_->HasActiveSession(now));
    CefRefPtr<CefListValue> sessions = CefListValue::Create();
    if (endpoint_) {
      for (const auto& [id, s] : endpoint_->server().sessions()) {
        CefRefPtr<CefDictionaryValue> item = CefDictionaryValue::Create();
        item->SetString("client", s.client_title.empty() ? s.client_name : s.client_title);
        item->SetString("version", s.client_version);
        // Wall-clock times for the page (steady clock -> wall clock).
        item->SetDouble("since", static_cast<double>(wall - (now - s.created_ms)));
        item->SetDouble("lastSeen", static_cast<double>(wall - (now - s.last_ms)));
        sessions->SetDictionary(sessions->GetSize(), item);
      }
    }
    d->SetList("sessions", sessions);
    CefRefPtr<CefListValue> approvals = CefListValue::Create();
    for (const agent::PendingApproval& a : connector_->approvals().Pending()) {
      CefRefPtr<CefDictionaryValue> item = CefDictionaryValue::Create();
      item->SetDouble("id", static_cast<double>(a.id));
      item->SetString("tool", a.tool);
      item->SetString("title", a.title);
      item->SetString("detail", a.detail);
      if (!a.site.empty()) item->SetString("site", a.site);
      item->SetString("client", a.client);
      item->SetInt("remainingMs", static_cast<int>(std::max<int64_t>(0, a.deadline_ms - now)));
      item->SetInt("timeoutMs", static_cast<int>(a.deadline_ms - a.created_ms));
      approvals->SetDictionary(approvals->GetSize(), item);
    }
    d->SetList("approvals", approvals);
    return d;
  }

  // One "agent.state" event per burst of changes.
  void ScheduleStateEvent() {
    if (event_pending_ || !host_) return;
    event_pending_ = true;
    CefPostTask(TID_UI, base::BindOnce(
                            [](AgentFeature* self, std::shared_ptr<bool> alive) {
                              if (!*alive || !self->host_ || !self->connector_) return;
                              self->event_pending_ = false;
                              self->SendState();
                            },
                            this, alive_));
  }
  void SendState() {
    CefRefPtr<CefDictionaryValue> state = StateDict();
    last_active_ = state->GetBool("active");
    host_->Broadcast("agent.state", state);
  }

  // The "active" flag falls back to false a minute after the last request: check every few seconds while a
  // session exists.
  void ScheduleTick() {
    CefPostDelayedTask(TID_UI,
                       base::BindOnce(
                           [](AgentFeature* self, std::shared_ptr<bool> alive) {
                             if (!*alive || !self->host_ || !self->endpoint_) return;
                             const bool active = self->endpoint_->HasActiveSession(agent::NowSteadyMs());
                             if (active != self->last_active_) self->ScheduleStateEvent();
                             self->ScheduleTick();
                           },
                           this, alive_),
                       5000);
  }

  FeatureHost* host_ = nullptr;
  std::string profile_dir_;
  std::shared_ptr<Connector> connector_;
  std::unique_ptr<Endpoint> endpoint_;
  std::string error_;
  int observer_ = 0;
  bool event_pending_ = false;
  bool last_active_ = false;
  std::shared_ptr<bool> alive_ = std::make_shared<bool>(true);
};

VEYRA_REGISTER_FEATURE(AgentFeature);

}  // namespace
}  // namespace veyra
