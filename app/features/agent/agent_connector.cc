#include "app/features/agent/agent_connector.h"

#include <chrono>
#include <utility>

#include "app/features/agent/agent_bridge.h"
#include "app/features/agent/page_access.h"
#include "include/base/cef_callback.h"
#include "include/base/cef_logging.h"
#include "include/cef_task.h"
#include "include/wrapper/cef_closure_task.h"
#include "include/wrapper/cef_helpers.h"

namespace veyra::agent {

namespace {

// Text returned to the client per call (Claude Code's default limit is about 25k tokens).
constexpr size_t kMaxResultTextBytes = 96 * 1024;

// Runs a function at most once (the client's answer: result, or cancel).
template <typename T>
class Once {
 public:
  explicit Once(std::function<void(T)> fn) : fn_(std::make_shared<std::function<void(T)>>(std::move(fn))) {}
  void operator()(T value) const {
    if (!*fn_) return;
    auto fn = std::move(*fn_);
    *fn_ = nullptr;
    fn(std::move(value));
  }

 private:
  std::shared_ptr<std::function<void(T)>> fn_;
};

Connector::Outcome ErrorResult(const std::string& message) {
  Connector::Outcome o;
  o.result_json = ToolResult::Error(message).ToJson(kMaxResultTextBytes);
  return o;
}

}  // namespace

int64_t NowSteadyMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

int64_t NowWallMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch())
      .count();
}

Connector::Connector(FeatureHost& host) : host_(host) { RegisterAllTools(registry_); }

Connector::~Connector() { *alive_ = false; }

void Connector::Changed() {
  if (on_change) on_change();
}

void Connector::Note(const std::string& client, const std::string& what, const std::string& outcome) {
  ActivityEntry e;
  e.time_ms = NowWallMs();
  e.client = client;
  e.tool = what;
  e.outcome = outcome;
  log_.Add(std::move(e));
  Changed();
}

void Connector::CallTool(const std::string& name, const json::Value& args, const std::string& client,
                         OutcomeDone done) {
  CEF_REQUIRE_UI_THREAD();
  std::shared_ptr<const ToolSpec> spec = registry_.Find(name);
  if (!spec) {
    Outcome o;
    o.rpc_error = true;
    o.code = -32602;
    o.message = "Unknown tool: " + name + " (call tools/list for the available tools)";
    return done(std::move(o));
  }
  json::Value a = args;
  if (a.type == json::Value::Type::kNull) a.type = json::Value::Type::kObject;
  const std::string summary = ArgsSummary(a);
  auto log_refusal = [&](const std::string& outcome) {
    ActivityEntry e;
    e.time_ms = NowWallMs();
    e.client = client;
    e.tool = name;
    e.args = summary;
    e.outcome = outcome;
    log_.Add(std::move(e));
    Changed();
  };
  if (!rate_.Take(NowSteadyMs())) {
    log_refusal("refused: too many calls");
    return done(ErrorResult("Too many calls: Veyra allows about 20 tool calls per second. Wait a moment and retry."));
  }
  if (!a.is_object()) {
    log_refusal("error: arguments must be an object");
    return done(ErrorResult("Invalid arguments: expected a JSON object."));
  }
  if (const Schema* schema = registry_.SchemaOf(name)) {
    const std::string error = schema->Validate(a);
    if (!error.empty()) {
      log_refusal("error: " + error);
      return done(ErrorResult("Invalid arguments: " + error + ". See the tool's inputSchema."));
    }
  }

  const int64_t id = next_call_id_++;
  const int64_t start = NowSteadyMs();
  Once<Outcome> once(std::move(done));
  std::weak_ptr<Connector> weak = weak_from_this();
  auto reply = [weak, id, name, client, summary, start, once](ToolResult r) {
    if (std::shared_ptr<Connector> self = weak.lock()) {
      self->calls_.erase(id);
      ActivityEntry e;
      e.time_ms = NowWallMs();
      e.client = client;
      e.tool = name;
      e.args = summary;
      e.outcome = r.Summary();
      e.duration_ms = NowSteadyMs() - start;
      self->log_.Add(std::move(e));
      self->Changed();
    }
    Outcome o;
    o.result_json = r.ToJson(kMaxResultTextBytes);
    once(std::move(o));
  };
  std::weak_ptr<ToolContext> ctx = std::static_pointer_cast<ToolContext>(shared_from_this());
  auto call = std::make_shared<ToolCall>(spec, DictFromJson(json::Write(a)), client, ctx, std::move(reply));
  calls_[id] = InFlight{call, [once](Outcome o) { once(std::move(o)); }};
  Changed();

  const Risk risk = spec->risk_of ? spec->risk_of(*call) : spec->risk;
  const bool reads_content = spec->reads_vault_content && spec->reads_vault_content(*call);
  if (policy_.Decide(risk, reads_content) == Decision::kAsk && !approvals_.AllowedForSession(name)) {
    ApprovalAsk fallback;
    if (spec->describe) {
      fallback = spec->describe(*call);
    } else {
      fallback.title = spec->title;
      fallback.detail = summary.empty() ? spec->description.substr(0, spec->description.find('.') + 1) : summary;
    }
    if (!spec->prepare) {
      AskThenRun(call, id, std::move(fallback));
      return;
    }
    // The tool looks up what the card should say (titles, not ids) first; one card either way. If it does not
    // answer within 10 s, the card shows the plain description.
    auto shown = std::make_shared<bool>(false);
    PostDelayed(
        [weak, call, id, shown, fallback]() {
          std::shared_ptr<Connector> self = weak.lock();
          if (!self || *shown || !call->alive()) return;
          *shown = true;
          self->AskThenRun(call, id, fallback);
        },
        10000);
    spec->prepare(call, [weak, call, id, shown, fallback](ApprovalAsk ask) {
      std::shared_ptr<Connector> self = weak.lock();
      if (!self || *shown || !call->alive()) return;
      *shown = true;
      if (ask.title.empty() && ask.detail.empty()) ask = fallback;
      // Called synchronously from prepare: show the card from a fresh task all the same.
      PostToUi([weak, call, id, ask]() {
        if (std::shared_ptr<Connector> s = weak.lock(); s && call->alive()) s->AskThenRun(call, id, ask);
      });
    });
    return;
  }
  Run(call, id);
}

void Connector::AskThenRun(std::shared_ptr<ToolCall> call, int64_t id, ApprovalAsk ask) {
  const ToolSpec& spec = call->spec();
  if (ask.title.empty()) ask.title = spec.title;
  PendingApproval card;
  card.tool = spec.name;
  card.title = ask.title;
  card.detail = ask.detail;
  card.site = ask.site;
  card.client = call->client_name();
  std::weak_ptr<Connector> weak = weak_from_this();
  approvals_.Add(std::move(card), NowSteadyMs(), [weak, call, id](agent::Answer answer) {
    std::shared_ptr<Connector> self = weak.lock();
    if (!self || !call->alive()) return;
    if (!IsAllowed(answer)) {
      call->Reply(ToolResult::Error(answer == Answer::kTimeout
                                        ? "Not done: nobody answered the approval card in Veyra in time."
                                        : "Not done: the user denied this action in Veyra. Do not retry it "
                                          "unless the user asks."));
      return;
    }
    self->Run(call, id);
  });
  ScheduleExpiry();
  Changed();
}

void Connector::Run(std::shared_ptr<ToolCall> call, int64_t call_id) {
  if (!call->alive()) return;
  call->spec().run(call);
}

bool Connector::Answer(int64_t id, agent::Answer answer) {
  const bool ok = approvals_.Resolve(id, answer);
  if (ok) Changed();
  return ok;
}

void Connector::Approve(const ToolCall& call, const ApprovalAsk& ask, std::function<void(bool allowed)> done) {
  if (policy_.sensitive == Decision::kAllow || approvals_.AllowedForSession(call.spec().name)) {
    PostToUi([done = std::move(done)]() { done(true); });
    return;
  }
  PendingApproval card;
  card.tool = call.spec().name;
  card.title = ask.title.empty() ? call.spec().title : ask.title;
  card.detail = ask.detail;
  card.site = ask.site;
  card.client = call.client_name();
  approvals_.Add(std::move(card), NowSteadyMs(), [done = std::move(done)](agent::Answer a) { done(IsAllowed(a)); });
  ScheduleExpiry();
  Changed();
}

void Connector::ScheduleExpiry() {
  if (expiry_scheduled_ || !approvals_.size()) return;
  expiry_scheduled_ = true;
  std::weak_ptr<Connector> weak = weak_from_this();
  CefPostDelayedTask(TID_UI,
                     base::BindOnce(
                         [](std::weak_ptr<Connector> weak) {
                           std::shared_ptr<Connector> self = weak.lock();
                           if (!self) return;
                           self->expiry_scheduled_ = false;
                           if (self->approvals_.Expire(NowSteadyMs())) self->Changed();
                           self->ScheduleExpiry();
                         },
                         weak),
                     500);
}

void Connector::ReleaseAgentWindow() {
  if (agent_window_id_) host_.SetWindowBadge(agent_window_id_, "");
  agent_window_id_ = 0;
  pending_agent_window_ = false;
  agent_tabs_.clear();
  last_agent_tab_ = 0;
  Changed();
}

std::vector<int> Connector::AgentTabs() {
  std::vector<int> out;
  for (auto it = agent_tabs_.begin(); it != agent_tabs_.end();) {
    if (FindTab(*it, nullptr)) {
      out.push_back(*it++);
    } else {
      it = agent_tabs_.erase(it);  // Closed.
    }
  }
  return out;
}

void Connector::CancelAll(const std::string& why) {
  std::map<int64_t, InFlight> calls;
  calls.swap(calls_);
  for (auto& [id, f] : calls) {
    if (std::shared_ptr<ToolCall> call = f.call.lock()) call->Cancel();
    if (f.cancel) f.cancel(ErrorResult("Stopped: " + why));
  }
  approvals_.CancelAll();
  Changed();
}

// ---------------------------------------------------------------------------
// ToolContext

void Connector::Bridge(const std::string& cmd, CefRefPtr<CefDictionaryValue> args, BridgeDone done, int window_id) {
  DispatchBridge(host_, cmd, args, window_id, std::move(done));
}

std::vector<TabInfo> Connector::VisibleTabs() {
  std::vector<TabInfo> out;
  for (TabInfo& t : host_.AllTabs()) {
    // AGT-005: private windows and ghost tabs never reach an agent.
    if (t.is_private || t.ghost) continue;
    out.push_back(std::move(t));
  }
  return out;
}

bool Connector::FindTab(int tab_id, TabInfo* out) {
  if (tab_id <= 0) return false;
  for (TabInfo& t : VisibleTabs()) {
    if (t.tab_id == tab_id) {
      if (out) *out = std::move(t);
      return true;
    }
  }
  return false;
}

bool Connector::ResolveTab(const ToolCall& call, TabInfo* out, std::string* error) {
  if (call.Has("tab_id")) {
    const int id = call.Int("tab_id");
    if (FindTab(id, out)) return true;
    if (error) *error = "No tab with tab_id " + std::to_string(id) + ". Call list_tabs for the current ids.";
    return false;
  }
  // The agent's working tab: its latest tab ("current"), or the agent window's active tab ("own").
  if (browsing_ == "current" && last_agent_tab_ && FindTab(last_agent_tab_, out)) return true;
  if (const int window = AgentWindowId()) {
    for (TabInfo& t : VisibleTabs()) {
      if (t.window_id == window && t.active) {
        if (out) *out = std::move(t);
        return true;
      }
    }
  }
  if (error) {
    *error = browsing_ == "own"
                 ? "Claude has no working tab yet. Call navigate with a url (it opens Claude's own Veyra window), "
                   "or pass tab_id (from list_tabs) to work in one of the user's tabs."
                 : "Claude has no working tab yet. Call navigate with a url (it opens a background tab in the "
                   "user's window), or pass tab_id (from list_tabs).";
  }
  return false;
}

void Connector::OpenAgentTab(const std::string& url, std::function<void(int tab_id, std::string error)> done) {
  int tab_id = 0;
  int window_id = 0;
  if (browsing_ == "own") {
    if (const int window = AgentWindowId()) {
      tab_id = host_.OpenTabInWindow(window, url, /*activate=*/true);
    } else {
      window_id = host_.OpenBackgroundWindow(url, /*keep_focus=*/true);
      agent_window_id_ = window_id;
    }
  } else {
    int window = host_.ActiveWindowId();
    if (window && window == agent_window_id_) window = 0;  // Not the agent window: the user's own.
    if (!window) {
      for (const TabInfo& t : VisibleTabs()) {
        if (t.window_id != agent_window_id_) {
          window = t.window_id;
          break;
        }
      }
    }
    if (window) tab_id = host_.OpenTabInWindow(window, url, /*activate=*/false);
  }
  if (!tab_id && !window_id) return done(0, "Veyra could not open a tab for Claude (no normal window is open).");
  if (window_id) pending_agent_window_ = true;
  FinishOpenAgentTab(tab_id, window_id, 0, std::move(done));
}

// The new window's first tab exists once the window has been created (later): look it up then, for up to ~5 s.
void Connector::FinishOpenAgentTab(int tab_id, int window_id, int attempt,
                                   std::function<void(int tab_id, std::string error)> done) {
  std::weak_ptr<Connector> weak = weak_from_this();
  PostDelayed(
      [weak, tab_id, window_id, attempt, done = std::move(done)]() mutable {
        std::shared_ptr<Connector> self = weak.lock();
        if (!self) return;
        int id = tab_id;
        if (!id && window_id) {
          for (const TabInfo& t : self->VisibleTabs()) {
            if (t.window_id == window_id) id = t.tab_id;
          }
          if (!id && attempt < 50) return self->FinishOpenAgentTab(tab_id, window_id, attempt + 1, std::move(done));
          self->pending_agent_window_ = false;
        }
        if (!id) return done(0, "Veyra could not open a tab for Claude.");
        if (window_id && window_id == self->agent_window_id_) self->host_.SetWindowBadge(window_id, "Claude");
        self->agent_tabs_.insert(id);
        self->last_agent_tab_ = id;
        self->Changed();
        done(id, {});
      },
      attempt == 0 ? 0 : 100);
}

int Connector::AgentWindowId() {
  if (!agent_window_id_) return 0;
  if (pending_agent_window_) return agent_window_id_;  // Being created: its first tab comes soon.
  for (const TabInfo& t : VisibleTabs()) {
    if (t.window_id == agent_window_id_) return agent_window_id_;
  }
  agent_window_id_ = 0;  // The user closed it: a new one opens on next need.
  return 0;
}

bool Connector::IsAgentTab(int tab_id) { return agent_tabs_.count(tab_id) > 0; }

CefRefPtr<CefBrowser> Connector::BrowserOf(int tab_id) {
  if (!FindTab(tab_id, nullptr)) return nullptr;
  return host_.TabBrowser(tab_id);
}

int Connector::ActiveWindowId() { return host_.ActiveWindowId(); }

void Connector::GetSelection(int tab_id, std::function<void(std::string text, std::string error)> done) {
  TabInfo tab;
  if (!FindTab(tab_id, &tab)) {
    PostToUi([done, tab_id]() {
      done({}, "No tab with tab_id " + std::to_string(tab_id) + ". Call list_tabs for the current ids.");
    });
    return;
  }
  CefRefPtr<CefBrowser> browser = host_.TabBrowser(tab_id);
  const std::string url = browser ? browser->GetMainFrame()->GetURL().ToString() : tab.url;
  if (!IsAgentWebUrl(url) || !IsAgentWebUrl(tab.url)) {
    PostToUi([done]() { done({}, "That tab does not show a web page (Veyra's own pages are off limits to agents)."); });
    return;
  }
  if (!browser) {
    PostToUi([done]() { done({}, "That tab is asleep (no page loaded), so nothing is selected in it."); });
    return;
  }
  SelectionOf(browser, tab_id, 64 * 1024, std::move(done));
}

}  // namespace veyra::agent
