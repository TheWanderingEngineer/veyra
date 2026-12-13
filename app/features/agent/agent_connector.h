// The agent connector of one profile (AGT-*): runs tool calls (schema check, policy, approval, rate limit,
// activity log, cancel on Stop) and implements ToolContext for the handlers. Owned by the "agent" feature
// (agent_feature.cc) as a shared_ptr; ToolCalls hold a weak_ptr, so a call that outlives the profile never
// touches it. UI thread only.

#pragma once

#include <functional>
#include <map>
#include <set>
#include <memory>
#include <string>

#include "app/features/agent/agent_tool.h"
#include "app/features/agent/core/activity_log.h"
#include "app/features/agent/core/approval.h"
#include "app/features/agent/core/json_write.h"
#include "app/features/agent/core/policy.h"
#include "app/features/agent/core/rate_limit.h"

namespace veyra::agent {

int64_t NowSteadyMs();
int64_t NowWallMs();

class Connector : public ToolContext, public std::enable_shared_from_this<Connector> {
 public:
  explicit Connector(FeatureHost& host);
  ~Connector() override;

  // Results of CallTool.
  struct Outcome {
    // A JSON-RPC error (unknown tool, refused) instead of a result: code + message.
    bool rpc_error = false;
    int code = 0;
    std::string message;
    // The tools/call "result" object (JSON text) otherwise.
    std::string result_json;
  };
  using OutcomeDone = std::function<void(Outcome)>;

  // Runs tool |name| with |args| (already parsed JSON; an object or null) for |client|. |done| runs exactly
  // once on the UI thread (possibly synchronously for refusals).
  void CallTool(const std::string& name, const json::Value& args, const std::string& client, OutcomeDone done);

  // Every tool (for tools/list).
  const ToolRegistry& registry() const { return registry_; }

  // Where pages the agent opens go: "own" (the agent window, default) or "current" (the owner's window).
  void set_browsing(const std::string& mode) { browsing_ = mode == "current" ? "current" : "own"; }
  const std::string& browsing() const { return browsing_; }

  void set_policy(const Policy& p) { policy_ = p; }
  const Policy& policy() const { return policy_; }

  // The user's answer to an approval card ("agent.answer" from the sidebar). False for an unknown id.
  bool Answer(int64_t id, agent::Answer answer);
  const ApprovalQueue& approvals() const { return approvals_; }

  ActivityLog& log() { return log_; }
  // Adds a log line that is not a tool call ("connected", "stopped", ...).
  void Note(const std::string& client, const std::string& what, const std::string& outcome);

  // Stop: cancels every call in flight (their clients get an error) and every pending approval, and forgets
  // "Allow for this session".
  void CancelAll(const std::string& why);
  int in_flight() const { return static_cast<int>(calls_.size()); }
  // Stop / off: the agent window stays open as an ordinary window (its "Claude" mark goes); the next session
  // opens a new one. Agent tabs are no longer marked.
  void ReleaseAgentWindow();
  // Tabs the agent opened that are still open (the sidebar marks them).
  std::vector<int> AgentTabs();

  // Called after anything the UI shows changed (approvals, activity, calls in flight). Set by the feature.
  std::function<void()> on_change;

  // ToolContext
  FeatureHost& host() override { return host_; }
  void Bridge(const std::string& cmd, CefRefPtr<CefDictionaryValue> args, BridgeDone done, int window_id) override;
  std::vector<TabInfo> VisibleTabs() override;
  bool FindTab(int tab_id, TabInfo* out) override;
  bool ResolveTab(const ToolCall& call, TabInfo* out, std::string* error) override;
  CefRefPtr<CefBrowser> BrowserOf(int tab_id) override;
  int ActiveWindowId() override;
  void Approve(const ToolCall& call, const ApprovalAsk& ask, std::function<void(bool allowed)> done) override;
  bool VaultContentAllowed() override { return policy_.Decide(Risk::kRead, true) == Decision::kAllow; }
  void OpenAgentTab(const std::string& url, std::function<void(int tab_id, std::string error)> done) override;
  int AgentWindowId() override;
  bool IsAgentTab(int tab_id) override;
  void GetSelection(int tab_id, std::function<void(std::string text, std::string error)> done) override;

 private:
  void FinishOpenAgentTab(int tab_id, int window_id, int attempt,
                          std::function<void(int tab_id, std::string error)> done);
  void Run(std::shared_ptr<ToolCall> call, int64_t call_id);
  // Shows the approval card for |call|, then runs it (allowed) or answers it (denied / timed out).
  void AskThenRun(std::shared_ptr<ToolCall> call, int64_t id, ApprovalAsk ask);
  void ScheduleExpiry();
  void Changed();

  FeatureHost& host_;
  ToolRegistry registry_;
  Policy policy_;
  ApprovalQueue approvals_;
  ActivityLog log_;
  RateLimiter rate_;
  int64_t next_call_id_ = 1;
  // Calls in flight: id -> (call, how to answer its client if cancelled).
  struct InFlight {
    std::weak_ptr<ToolCall> call;
    std::function<void(Outcome)> cancel;
  };
  std::map<int64_t, InFlight> calls_;
  bool expiry_scheduled_ = false;
  std::string browsing_ = "own";
  bool pending_agent_window_ = false;  // The agent window was asked for; its first tab is not there yet
  int agent_window_id_ = 0;      // "own" mode: the agent window (0 until first needed / after it closed)
  std::set<int> agent_tabs_;     // tabs the agent opened (marked while it uses them)
  int last_agent_tab_ = 0;       // "current" mode: the working tab
  std::shared_ptr<bool> alive_ = std::make_shared<bool>(true);
};

}  // namespace veyra::agent
