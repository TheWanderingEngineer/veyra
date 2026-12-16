// Calls another feature's bridge command inside the browser process (no page involved): the import feature adds
// search engines through the search feature, the welcome page's few settings go through the settings feature, so
// their checks and events stay in one place. The reply arrives later, on the UI thread, parsed. UI thread only.

#pragma once

#include <functional>
#include <string>
#include <utility>

#include "app/features/feature.h"
#include "include/cef_parser.h"

namespace veyra {

struct FeatureReply {
  bool ok = false;
  int code = 0;
  std::string error;
  CefRefPtr<CefValue> value;  // The reply's JSON, parsed (null if none).
};

class FeatureCallCallback : public CefMessageRouterBrowserSide::Callback {
 public:
  explicit FeatureCallCallback(std::function<void(FeatureReply)> done) : done_(std::move(done)) {}
  ~FeatureCallCallback() override {
    if (done_) Deliver({false, 500, "no reply", nullptr});
  }
  void Success(const CefString& response) override {
    Deliver({true, 0, std::string(), CefParseJSON(response, JSON_PARSER_RFC)});
  }
  void Success(const void* data, size_t size) override {
    Deliver({true, 0, std::string(), CefParseJSON(std::string(static_cast<const char*>(data), size), JSON_PARSER_RFC)});
  }
  void Failure(int code, const CefString& message) override { Deliver({false, code, message.ToString(), nullptr}); }

 private:
  void Deliver(FeatureReply r) {
    if (!done_) return;
    auto done = std::move(done_);
    done_ = nullptr;
    PostToUi([done = std::move(done), r = std::move(r)]() mutable { done(std::move(r)); });
  }
  std::function<void(FeatureReply)> done_;
  IMPLEMENT_REFCOUNTING(FeatureCallCallback);
};

// Runs |cmd| on the feature of |host| that owns it, as the settings page would (page_host "settings"). The caller
// decides what may be called. |done| always runs (404 when no feature has the command).
inline void CallFeature(FeatureHost& host, const std::string& cmd, CefRefPtr<CefDictionaryValue> args,
                        std::function<void(FeatureReply)> done) {
  Feature* feature = host.FeatureForCommand(cmd);
  CefRefPtr<FeatureCallCallback> callback = new FeatureCallCallback(std::move(done));
  if (!feature) {
    callback->Failure(404, "unknown command");
    return;
  }
  BridgeRequest request;
  request.cmd = cmd;
  request.args = args ? args : CefDictionaryValue::Create();
  request.page_host = "settings";
  feature->HandleCommand(request, callback);
}

}  // namespace veyra
