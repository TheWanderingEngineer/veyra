#include "app/features/feature.h"

#include <algorithm>

#include "app/core/perf_markers.h"
#include "include/base/cef_callback.h"
#include "include/base/cef_logging.h"
#include "include/cef_parser.h"
#include "include/cef_task.h"
#include "include/wrapper/cef_closure_task.h"
#include "include/wrapper/cef_helpers.h"

namespace veyra {

void ReplyOk(BridgeCallback callback) {
  if (callback) callback->Success("{\"ok\":true}");
}

void ReplyValue(BridgeCallback callback, CefRefPtr<CefValue> value) {
  if (!callback) return;
  if (!value) {
    ReplyOk(callback);
    return;
  }
  callback->Success(CefWriteJSON(value, JSON_WRITER_DEFAULT));
}

void ReplyDictionary(BridgeCallback callback,
                     CefRefPtr<CefDictionaryValue> value) {
  CefRefPtr<CefValue> v = CefValue::Create();
  v->SetDictionary(value ? value : CefDictionaryValue::Create());
  ReplyValue(callback, v);
}

void ReplyList(BridgeCallback callback, CefRefPtr<CefListValue> value) {
  CefRefPtr<CefValue> v = CefValue::Create();
  v->SetList(value ? value : CefListValue::Create());
  ReplyValue(callback, v);
}

void ReplyError(BridgeCallback callback, int code, const std::string& message) {
  if (callback) callback->Failure(code, message);
}

void PostToUi(std::function<void()> task) {
  CefPostTask(TID_UI, base::BindOnce([](std::function<void()> t) { t(); },
                                     std::move(task)));
}

// static
std::vector<FeatureRegistry::Factory>& FeatureRegistry::Factories() {
  static std::vector<Factory> factories;  // Filled during static init.
  return factories;
}

// static
bool FeatureRegistry::AddFactory(Factory factory) {
  Factories().push_back(factory);
  return true;
}

void FeatureRegistry::StartAll(FeatureHost& host) {
  CEF_REQUIRE_UI_THREAD();
  if (started_) return;
  started_ = true;
  for (Factory factory : Factories()) features_.push_back(factory());
  std::sort(features_.begin(), features_.end(),
            [](const auto& a, const auto& b) { return a->name() < b->name(); });
  for (size_t i = 1; i < features_.size(); ++i) {
    if (features_[i]->name() == features_[i - 1]->name()) {
      LOG(FATAL) << "Duplicate feature name: " << features_[i]->name();
    }
  }
  for (const auto& f : features_) {
    VLOG(1) << "Starting feature " << f->name();
    const double t0 = perf::NowEpochMs();
    f->Start(host);
    // Startup breakdown for perf runs (docs/PERF_REFERENCE.md).
    if (perf::Enabled()) {
      LOG(WARNING) << "PERFSTEP feature " << f->name() << " " << (perf::NowEpochMs() - t0);
    }
  }
}

bool FeatureRegistry::OpenStartupWindows(FeatureHost& host) {
  for (const auto& f : features_) {
    if (f->OpenStartupWindows(host)) return true;
  }
  return false;
}

void FeatureRegistry::ShutdownAll() {
  // Reverse order of start.
  for (auto it = features_.rbegin(); it != features_.rend(); ++it) {
    (*it)->Shutdown();
  }
  features_.clear();
  started_ = false;
}

Feature* FeatureRegistry::FindForCommand(std::string_view cmd) const {
  const size_t dot = cmd.find('.');
  if (dot == std::string_view::npos || dot == 0) return nullptr;
  const std::string_view prefix = cmd.substr(0, dot);
  for (const auto& f : features_) {
    if (f->name() == prefix) return f.get();
  }
  return nullptr;
}

namespace {

// Calls several features' handlers for every request, in feature-name order
// (IO thread). Handlers in a chain answer synchronously: a handler that
// returns RV_CONTINUE_ASYNC ends the chain for that request.
class ChainedResourceRequestHandler : public CefResourceRequestHandler {
 public:
  explicit ChainedResourceRequestHandler(
      std::vector<CefRefPtr<CefResourceRequestHandler>> handlers)
      : handlers_(std::move(handlers)) {}

  CefRefPtr<CefCookieAccessFilter> GetCookieAccessFilter(
      CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame,
      CefRefPtr<CefRequest> request) override {
    for (const auto& h : handlers_) {
      if (auto filter = h->GetCookieAccessFilter(browser, frame, request)) return filter;
    }
    return nullptr;
  }

  ReturnValue OnBeforeResourceLoad(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame,
                                   CefRefPtr<CefRequest> request,
                                   CefRefPtr<CefCallback> callback) override {
    for (const auto& h : handlers_) {
      const ReturnValue rv = h->OnBeforeResourceLoad(browser, frame, request, callback);
      if (rv != RV_CONTINUE) return rv;  // Cancelled, or continued asynchronously.
    }
    return RV_CONTINUE;
  }

  CefRefPtr<CefResourceHandler> GetResourceHandler(CefRefPtr<CefBrowser> browser,
                                                   CefRefPtr<CefFrame> frame,
                                                   CefRefPtr<CefRequest> request) override {
    for (const auto& h : handlers_) {
      if (auto handler = h->GetResourceHandler(browser, frame, request)) return handler;
    }
    return nullptr;
  }

  void OnResourceRedirect(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame,
                          CefRefPtr<CefRequest> request, CefRefPtr<CefResponse> response,
                          CefString& new_url) override {
    for (const auto& h : handlers_) {
      h->OnResourceRedirect(browser, frame, request, response, new_url);
    }
  }

  bool OnResourceResponse(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame,
                          CefRefPtr<CefRequest> request,
                          CefRefPtr<CefResponse> response) override {
    for (const auto& h : handlers_) {
      if (h->OnResourceResponse(browser, frame, request, response)) return true;
    }
    return false;
  }

  CefRefPtr<CefResponseFilter> GetResourceResponseFilter(
      CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame,
      CefRefPtr<CefRequest> request, CefRefPtr<CefResponse> response) override {
    for (const auto& h : handlers_) {
      if (auto filter = h->GetResourceResponseFilter(browser, frame, request, response)) {
        return filter;
      }
    }
    return nullptr;
  }

  void OnResourceLoadComplete(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame,
                              CefRefPtr<CefRequest> request, CefRefPtr<CefResponse> response,
                              URLRequestStatus status,
                              int64_t received_content_length) override {
    for (const auto& h : handlers_) {
      h->OnResourceLoadComplete(browser, frame, request, response, status,
                                received_content_length);
    }
  }

  void OnProtocolExecution(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame,
                           CefRefPtr<CefRequest> request, bool& allow_os_execution) override {
    // Each handler sees the previous answer; one that does not implement the
    // method leaves it unchanged (CEF's default is false: never launched).
    for (const auto& h : handlers_) {
      h->OnProtocolExecution(browser, frame, request, allow_os_execution);
    }
  }

 private:
  const std::vector<CefRefPtr<CefResourceRequestHandler>> handlers_;
  IMPLEMENT_REFCOUNTING(ChainedResourceRequestHandler);
};

}  // namespace

CefRefPtr<CefResourceRequestHandler> CombineResourceRequestHandlers(
    std::vector<CefRefPtr<CefResourceRequestHandler>> handlers) {
  handlers.erase(std::remove(handlers.begin(), handlers.end(), nullptr), handlers.end());
  if (handlers.empty()) return nullptr;
  if (handlers.size() == 1) return handlers.front();
  return new ChainedResourceRequestHandler(std::move(handlers));
}

namespace {
std::vector<std::pair<int, std::function<void(CefRefPtr<CefRequestContext>)>>>& PrivateContextHooks() {
  static auto* hooks = new std::vector<std::pair<int, std::function<void(CefRefPtr<CefRequestContext>)>>>();
  return *hooks;
}
}  // namespace

int AddPrivateContextHook(std::function<void(CefRefPtr<CefRequestContext>)> hook) {
  static int next_id = 0;
  PrivateContextHooks().emplace_back(++next_id, std::move(hook));
  return next_id;
}

void RemovePrivateContextHook(int id) {
  auto& hooks = PrivateContextHooks();
  hooks.erase(std::remove_if(hooks.begin(), hooks.end(), [id](const auto& h) { return h.first == id; }), hooks.end());
}

void RunPrivateContextHooks(CefRefPtr<CefRequestContext> context) {
  // A copy: a hook may add or remove hooks.
  const auto hooks = PrivateContextHooks();
  for (const auto& h : hooks) h.second(context);
}

}  // namespace veyra
