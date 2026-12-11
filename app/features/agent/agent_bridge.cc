#include "app/features/agent/agent_bridge.h"

#include <memory>
#include <utility>

#include "app/features/agent/core/allowlist.h"
#include "include/cef_parser.h"
#include "include/wrapper/cef_helpers.h"

namespace veyra::agent {
namespace {

// Captures one bridge reply. Features reply exactly once (maybe later, from a DbWorker via PostToUi); a feature
// that drops the callback without replying still produces an answer (500) when the last reference goes.
class CapturingCallback : public CefMessageRouterBrowserSide::Callback {
 public:
  explicit CapturingCallback(BridgeDone done) : done_(std::move(done)) {}
  ~CapturingCallback() override {
    if (done_) Deliver({false, 500, "the command ended without a reply", {}, nullptr});
  }

  void Success(const CefString& response) override {
    BridgeResult r;
    r.ok = true;
    r.json = response.ToString();
    Deliver(std::move(r));
  }
  void Success(const void* data, size_t size) override {
    BridgeResult r;
    r.ok = true;
    r.json = std::string(static_cast<const char*>(data), size);
    Deliver(std::move(r));
  }
  void Failure(int error_code, const CefString& error_message) override {
    Deliver({false, error_code, error_message.ToString(), {}, nullptr});
  }

 private:
  void Deliver(BridgeResult r) {
    if (!done_) return;  // Only the first reply counts.
    BridgeDone done = std::move(done_);
    done_ = nullptr;
    // Always later and on the UI thread: never re-enter the caller from inside HandleCommand.
    PostToUi([done = std::move(done), r = std::move(r)]() mutable {
      if (r.ok && !r.json.empty()) r.value = CefParseJSON(r.json, JSON_PARSER_RFC);
      done(std::move(r));
    });
  }

  BridgeDone done_;
  IMPLEMENT_REFCOUNTING(CapturingCallback);
};

void FailLater(BridgeDone done, int code, std::string message) {
  PostToUi([done = std::move(done), code, message = std::move(message)]() {
    done({false, code, message, {}, nullptr});
  });
}

}  // namespace

void DispatchBridge(FeatureHost& host, const std::string& cmd, CefRefPtr<CefDictionaryValue> args, int window_id,
                    BridgeDone done) {
  CEF_REQUIRE_UI_THREAD();
  if (!IsBridgeCommandAllowed(cmd)) return FailLater(std::move(done), 403, "not available to agents: " + cmd);
  if (!args) args = CefDictionaryValue::Create();
  // The connector's own prefs (agent.*: on/off, policy, port) never change through a generic settings command:
  // an agent must not widen its own permissions (AGT-006).
  if (args->GetType("key") == VTYPE_STRING && args->GetString("key").ToString().rfind("agent.", 0) == 0) {
    return FailLater(std::move(done), 403, "the connector's own settings are the user's to change");
  }
  if (!window_id) window_id = host.ActiveWindowId();
  if (IsWindowCommand(cmd)) {
    if (!window_id) return FailLater(std::move(done), 409, "no open window");
    CefRefPtr<CapturingCallback> callback = new CapturingCallback(std::move(done));
    if (!host.RunWindowCommand(window_id, cmd, args, callback)) {
      callback->Failure(404, "unknown window");
    }
    return;
  }
  Feature* feature = host.FeatureForCommand(cmd);
  if (!feature) return FailLater(std::move(done), 404, "unknown command " + cmd);
  BridgeRequest request;
  request.cmd = cmd;
  request.args = args;
  request.page_host = "agent";
  request.window_id = window_id;
  request.tab_id = 0;
  request.is_private = false;
  CefRefPtr<CapturingCallback> callback = new CapturingCallback(std::move(done));
  feature->HandleCommand(request, callback);
}

}  // namespace veyra::agent
