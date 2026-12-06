#include "app/features/translate/translate_renderer.h"

#include <map>
#include <string>

#include "include/base/cef_logging.h"

namespace veyra {
namespace {

#include "app/features/translate/renderer/content_js.inc"

constexpr size_t kMaxMessageBytes = 512 * 1024;
constexpr char kEngineOrigin[] = "https://translate.veyra.browser/";

const std::string& ContentScript() {
  static const std::string* script = [] {
    auto* s = new std::string();
    for (const char* piece : kContentScriptPieces) s->append(piece);
    return s;
  }();
  return *script;
}

class TranslateWatch : public CefV8Handler {
 public:
  TranslateWatch(CefRefPtr<CefFrame> frame, CefRefPtr<CefV8Context> context) : frame_(frame), context_(context) {}

  bool Install() {
    CefRefPtr<CefV8Value> factory;
    CefRefPtr<CefV8Exception> exception;
    if (!context_->Eval(ContentScript(), CefString(), 0, factory, exception) || !factory || !factory->IsFunction()) {
      LOG(ERROR) << "translate: page script did not install: "
                 << (exception ? exception->GetMessage().ToString() : std::string("no function"))
                 << (exception ? " (line " + std::to_string(exception->GetLineNumber()) + ")" : std::string());
      return false;
    }
    CefRefPtr<CefV8Value> send = CefV8Value::CreateFunction("send", this);
    CefRefPtr<CefV8Value> receive = factory->ExecuteFunctionWithContext(context_, nullptr, {send});
    if (!receive || !receive->IsFunction()) {
      CefRefPtr<CefV8Exception> error = factory->GetException();
      LOG(ERROR) << "translate: page script failed: "
                 << (error ? error->GetMessage().ToString() + " (line " + std::to_string(error->GetLineNumber()) + ")"
                           : std::string("no receiver"));
      return false;
    }
    receive_ = receive;
    return true;
  }

  bool IsFor(CefRefPtr<CefV8Context> context) const { return context_ && context_->IsSame(context); }

  void Detach() {
    receive_ = nullptr;
    context_ = nullptr;
    frame_ = nullptr;
  }

  // Page script -> browser.
  bool Execute(const CefString& name, CefRefPtr<CefV8Value> object, const CefV8ValueList& arguments,
               CefRefPtr<CefV8Value>& retval, CefString& exception) override {
    if (!frame_ || !frame_->IsValid() || arguments.empty() || !arguments[0] || !arguments[0]->IsString()) return true;
    const std::string json = arguments[0]->GetStringValue().ToString();
    if (json.empty() || json.size() > kMaxMessageBytes) return true;
    CefRefPtr<CefProcessMessage> m = CefProcessMessage::Create(kTranslateMessage);
    m->GetArgumentList()->SetString(0, json);
    frame_->SendProcessMessage(PID_BROWSER, m);
    return true;
  }

  // Browser -> page script.
  void Deliver(const std::string& json) {
    if (!receive_ || !context_ || !context_->IsValid()) return;
    receive_->ExecuteFunctionWithContext(context_, nullptr, {CefV8Value::CreateString(json)});
  }

 private:
  CefRefPtr<CefFrame> frame_;
  CefRefPtr<CefV8Context> context_;
  CefRefPtr<CefV8Value> receive_;
  IMPLEMENT_REFCOUNTING(TranslateWatch);
};

std::map<std::string, CefRefPtr<TranslateWatch>>& Watches() {
  static std::map<std::string, CefRefPtr<TranslateWatch>> watches;
  return watches;
}

bool IsWebUrl(const std::string& url) {
  return url.rfind("https://", 0) == 0 || url.rfind("http://", 0) == 0;
}

}  // namespace

void InstallTranslateWatch(CefRefPtr<CefFrame> frame, CefRefPtr<CefV8Context> context) {
  if (!frame || !context || !frame->IsMain()) return;
  const std::string url = frame->GetURL().ToString();
  if (!IsWebUrl(url) || url.rfind(kEngineOrigin, 0) == 0) return;
  CefRefPtr<CefV8Context> main_world = frame->GetV8Context();
  if (!main_world || !main_world->IsSame(context)) return;  // Isolated worlds: not the page.
  const std::string id = frame->GetIdentifier().ToString();
  auto& watches = Watches();
  if (auto it = watches.find(id); it != watches.end()) {
    it->second->Detach();
    watches.erase(it);
  }
  CefRefPtr<TranslateWatch> watch = new TranslateWatch(frame, context);
  if (watch->Install()) {
    watches[id] = watch;
  } else {
    watch->Detach();
  }
}

void ReleaseTranslateWatch(CefRefPtr<CefFrame> frame, CefRefPtr<CefV8Context> context) {
  if (!frame) return;
  auto& watches = Watches();
  auto it = watches.find(frame->GetIdentifier().ToString());
  if (it == watches.end() || !it->second->IsFor(context)) return;
  it->second->Detach();
  watches.erase(it);
}

bool HandleTranslateMessage(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame,
                            CefRefPtr<CefProcessMessage> message) {
  if (message->GetName().ToString() != kTranslateMessage) return false;
  if (!frame) return true;
  auto it = Watches().find(frame->GetIdentifier().ToString());
  if (it == Watches().end()) return true;
  CefRefPtr<CefListValue> args = message->GetArgumentList();
  if (args->GetSize() < 1 || args->GetType(0) != VTYPE_STRING) return true;
  it->second->Deliver(args->GetString(0).ToString());
  return true;
}

}  // namespace veyra
