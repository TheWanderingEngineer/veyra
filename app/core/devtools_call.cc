#include "app/core/devtools_call.h"

#include <utility>

#include "include/base/cef_callback.h"
#include "include/cef_devtools_message_observer.h"
#include "include/cef_parser.h"
#include "include/cef_task.h"
#include "include/wrapper/cef_closure_task.h"

namespace veyra::devtools {
namespace {

class Observer : public CefDevToolsMessageObserver {
 public:
  explicit Observer(Done done) : done_(std::move(done)) {}

  void Start(CefRefPtr<CefBrowser> browser, const std::string& method, CefRefPtr<CefDictionaryValue> params) {
    registration_ = browser->GetHost()->AddDevToolsMessageObserver(this);
    id_ = browser->GetHost()->ExecuteDevToolsMethod(0, method, params);
    if (id_ == 0) Finish(nullptr);
  }

  void OnDevToolsMethodResult(CefRefPtr<CefBrowser> browser, int message_id, bool success, const void* result,
                              size_t result_size) override {
    if (message_id != id_) return;
    CefRefPtr<CefDictionaryValue> dict;
    if (success && result && result_size > 0) {
      CefRefPtr<CefValue> v = CefParseJSON(result, result_size, JSON_PARSER_RFC);
      if (v && v->GetType() == VTYPE_DICTIONARY) dict = v->GetDictionary();
    }
    // Not from inside the observer call (the registration goes away).
    CefPostTask(TID_UI, base::BindOnce([](CefRefPtr<Observer> self, CefRefPtr<CefDictionaryValue> d) { self->Finish(d); },
                                       CefRefPtr<Observer>(this), dict));
  }

  // The page went away before the result came (closed tab).
  void OnDevToolsAgentDetached(CefRefPtr<CefBrowser> browser) override {
    CefPostTask(TID_UI,
                base::BindOnce([](CefRefPtr<Observer> self) { self->Finish(nullptr); }, CefRefPtr<Observer>(this)));
  }

 private:
  void Finish(CefRefPtr<CefDictionaryValue> result) {
    registration_ = nullptr;
    if (!done_) return;
    Done done = std::move(done_);
    done_ = nullptr;
    done(result);
  }

  Done done_;
  int id_ = 0;
  CefRefPtr<CefRegistration> registration_;
  IMPLEMENT_REFCOUNTING(Observer);
};

}  // namespace

void Call(CefRefPtr<CefBrowser> browser, const std::string& method, CefRefPtr<CefDictionaryValue> params,
          Done done) {
  if (!browser) {
    if (done) done(nullptr);
    return;
  }
  CefRefPtr<Observer> observer = new Observer(std::move(done));
  observer->Start(browser, method, params);
}

void Evaluate(CefRefPtr<CefBrowser> browser, const std::string& expression, bool user_gesture,
              std::function<void(CefRefPtr<CefValue> value, const std::string& error)> done) {
  CefRefPtr<CefDictionaryValue> p = CefDictionaryValue::Create();
  p->SetString("expression", expression);
  p->SetBool("returnByValue", true);
  p->SetBool("awaitPromise", true);
  if (user_gesture) p->SetBool("userGesture", true);
  Call(browser, "Runtime.evaluate", p, [done](CefRefPtr<CefDictionaryValue> r) {
    if (!done) return;
    CefRefPtr<CefValue> value;
    std::string error;
    if (!r) {
      error = "no result";
    } else if (r->GetType("exceptionDetails") == VTYPE_DICTIONARY) {
      CefRefPtr<CefDictionaryValue> ex = r->GetDictionary("exceptionDetails");
      error = ex->GetString("text").ToString();
      if (ex->GetType("exception") == VTYPE_DICTIONARY) {
        error += " " + ex->GetDictionary("exception")->GetString("description").ToString();
      }
    } else if (r->GetType("result") == VTYPE_DICTIONARY) {
      CefRefPtr<CefDictionaryValue> res = r->GetDictionary("result");
      if (res->HasKey("value")) value = res->GetValue("value");
    }
    done(value, error);
  });
}

}  // namespace veyra::devtools
