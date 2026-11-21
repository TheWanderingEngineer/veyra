#include "app/features/feature.h"

#include <algorithm>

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

// static
FeatureRegistry& FeatureRegistry::Get() {
  static FeatureRegistry registry;
  return registry;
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
    f->Start(host);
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

}  // namespace veyra
