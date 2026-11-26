#include "app/features/passwords/password_renderer.h"

#include <initializer_list>
#include <iterator>
#include <map>
#include <string>
#include <vector>

#include "app/features/passwords/core/form_classifier.h"
#include "app/features/passwords/core/messages.h"
#include "include/base/cef_callback.h"
#include "include/cef_task.h"
#include "include/wrapper/cef_closure_task.h"

namespace veyra {
namespace {

using passwords::FieldInfo;
using passwords::FormKind;
using passwords::FormRoles;

// The browser's own functions, captured before any page script (order = Original).
constexpr char kOriginalsScript[] = R"JS((() => {
  const d = (o, k) => Object.getOwnPropertyDescriptor(o, k);
  const g = (o, k) => d(o, k).get;
  const I = HTMLInputElement.prototype, E = Element.prototype;
  const C = HTMLCollection.prototype, N = NodeList.prototype, Ev = Event;
  return [EventTarget.prototype.addEventListener, g(Event.prototype, 'target'),
          g(KeyboardEvent.prototype, 'key'), I, Object.prototype.isPrototypeOf, g(I, 'type'),
          g(I, 'value'), d(I, 'value').set, g(I, 'form'), E.getAttribute,
          g(HTMLFormElement.prototype, 'elements'), g(C, 'length'), C.item,
          Document.prototype.querySelectorAll, g(N, 'length'), N.item, E.checkVisibility,
          g(I, 'disabled'), E.closest, g(Node.prototype, 'isConnected'),
          EventTarget.prototype.dispatchEvent, (t) => new Ev(t, {bubbles: true}),
          HTMLFormElement.prototype, document, g(I, 'readOnly')];
})())JS";

enum Original {
  kAddEventListener = 0,
  kEventTarget,
  kEventKey,
  kInputPrototype,
  kIsPrototypeOf,
  kInputType,
  kValueGet,
  kValueSet,
  kInputForm,
  kGetAttribute,
  kFormElements,
  kCollectionLength,
  kCollectionItem,
  kQuerySelectorAll,
  kNodeListLength,
  kNodeListItem,
  kCheckVisibility,
  kInputDisabled,
  kClosest,
  kIsConnected,
  kDispatchEvent,
  kMakeEvent,
  kFormPrototype,
  kDocument,
  kInputReadOnly,
  kOriginalCount,
};

constexpr size_t kMaxInputs = 100;
// After a click / Enter in a password form: when to look whether the password field went away.
constexpr int kGoneChecksMs[] = {400, 1200, 2500, 5000};

std::string Lower(std::string s) {
  for (char& c : s) {
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
  }
  return s;
}

class FrameWatch : public CefV8Handler {
 public:
  FrameWatch(CefRefPtr<CefFrame> frame, CefRefPtr<CefV8Context> context)
      : frame_(frame), context_(context) {}

  bool Install() {
    CefRefPtr<CefV8Value> list;
    CefRefPtr<CefV8Exception> exception;
    if (!context_->Eval(kOriginalsScript, CefString(), 0, list, exception) || !list ||
        !list->IsArray() || list->GetArrayLength() != kOriginalCount) {
      return false;
    }
    for (int i = 0; i < kOriginalCount; ++i) {
      CefRefPtr<CefV8Value> v = list->GetValue(i);
      if (!v) return false;
      originals_.push_back(v);
    }
    CefRefPtr<CefV8Value> window = context_->GetGlobal();
    if (!window) return false;
    // One native function per event type: Execute() learns the type from the function's name,
    // never from the event object (whose getters a page could replace).
    for (const char* type : {"focusin", "focusout", "submit", "click", "keydown"}) {
      Listen(window, type, true);
    }
    Listen(window, "DOMContentLoaded", false);
    Listen(window, "load", false);
    return true;
  }

  bool IsFor(CefRefPtr<CefV8Context> context) const { return context_ && context_->IsSame(context); }

  void Detach() {
    fields_.clear();
    scope_ = nullptr;
    watched_password_ = nullptr;
    originals_.clear();
    handlers_.clear();
    context_ = nullptr;
    frame_ = nullptr;
  }

  bool Execute(const CefString& name, CefRefPtr<CefV8Value> object, const CefV8ValueList& arguments,
               CefRefPtr<CefV8Value>& retval, CefString& exception) override {
    if (!context_ || arguments.empty() || !arguments[0] || !arguments[0]->IsObject()) return true;
    CefRefPtr<CefV8Value> event = arguments[0];
    const std::string t = name.ToString();
    if (t == "focusin") {
      OnFocus(Target(event));
    } else if (t == "focusout") {
      if (sent_role_ != "none") SendFocus("none");
    } else if (t == "submit") {
      OnSubmit(Target(event));
    } else if (t == "click") {
      OnClick(Target(event));
    } else if (t == "keydown") {
      CefRefPtr<CefV8Value> key = Call(kEventKey, event);
      if (key && key->IsString() && key->GetStringValue() == "Enter") OnEnter(Target(event));
    } else if (t == "DOMContentLoaded" || t == "load") {
      ReportForms();
    }
    return true;
  }

  // Browser -> renderer: one login for the form of the field focused last.
  void Fill(const std::string& username, const std::string& password) {
    if (!Enter()) return;
    if (roles_.kind != FormKind::kNone && Connected()) {
      if (roles_.username >= 0 && !username.empty()) SetValue(fields_[roles_.username], username);
      if (roles_.password >= 0) SetValue(fields_[roles_.password], password);
    }
    context_->Exit();
  }

  void FillGenerated(const std::string& password) {
    if (!Enter()) return;
    if (Connected()) {
      if (roles_.new_password >= 0) SetValue(fields_[roles_.new_password], password);
      if (roles_.confirm >= 0) SetValue(fields_[roles_.confirm], password);
    }
    context_->Exit();
  }

  void CheckGone(int generation, size_t step) {
    if (generation != gone_generation_ || !watched_password_ || !Enter()) return;
    const bool gone = !IsTrue(Call(kIsConnected, watched_password_)) || !Visible(watched_password_);
    context_->Exit();
    if (gone) {
      watched_password_ = nullptr;
      Send(passwords::kCaptureMessage, {"gone", "", "", ""});
      return;
    }
    if (step + 1 < std::size(kGoneChecksMs)) ScheduleGoneCheck(step + 1);
    else watched_password_ = nullptr;
  }

 private:
  CefRefPtr<CefV8Value> Call(int original, CefRefPtr<CefV8Value> self, const CefV8ValueList& args = {}) {
    CefRefPtr<CefV8Value> fn = originals_[original];
    if (!fn || !fn->IsFunction()) return nullptr;
    return fn->ExecuteFunctionWithContext(context_, self, args);
  }

  bool Enter() {
    if (!context_ || !context_->IsValid() || !frame_ || !frame_->IsValid()) return false;
    return context_->Enter();
  }

  static bool IsTrue(CefRefPtr<CefV8Value> v) { return v && v->IsBool() && v->GetBoolValue(); }

  static std::string Str(CefRefPtr<CefV8Value> v) {
    return v && v->IsString() ? v->GetStringValue().ToString() : std::string();
  }

  void Listen(CefRefPtr<CefV8Value> target, const char* type, bool capture) {
    CefRefPtr<CefV8Value> fn = CefV8Value::CreateFunction(type, this);
    if (!fn) return;
    handlers_.push_back(fn);
    Call(kAddEventListener, target,
         {CefV8Value::CreateString(type), fn, CefV8Value::CreateBool(capture)});
  }

  CefRefPtr<CefV8Value> Target(CefRefPtr<CefV8Value> event) { return Call(kEventTarget, event); }

  bool IsInput(CefRefPtr<CefV8Value> el) {
    return el && el->IsObject() &&
           IsTrue(Call(kIsPrototypeOf, originals_[kInputPrototype], {el}));
  }
  bool IsForm(CefRefPtr<CefV8Value> el) {
    return el && el->IsObject() && IsTrue(Call(kIsPrototypeOf, originals_[kFormPrototype], {el}));
  }

  std::string Attr(CefRefPtr<CefV8Value> el, const char* name) {
    return Str(Call(kGetAttribute, el, {CefV8Value::CreateString(name)}));
  }

  bool Visible(CefRefPtr<CefV8Value> el) {
    if (!originals_[kCheckVisibility] || !originals_[kCheckVisibility]->IsFunction()) return true;
    CefRefPtr<CefV8Value> v = Call(kCheckVisibility, el);
    return !v || !v->IsBool() || v->GetBoolValue();
  }

  bool Connected() {
    if (fields_.empty()) return false;
    for (const CefRefPtr<CefV8Value>& f : fields_) {
      if (!IsTrue(Call(kIsConnected, f))) return false;
    }
    return true;
  }

  // The inputs of |el|'s form (or of the document's form-less inputs) in document order.
  bool Scope(CefRefPtr<CefV8Value> el, std::vector<CefRefPtr<CefV8Value>>* inputs,
             CefRefPtr<CefV8Value>* scope) {
    inputs->clear();
    CefRefPtr<CefV8Value> form;
    if (IsForm(el)) {
      form = el;
    } else if (IsInput(el)) {
      form = Call(kInputForm, el);
    } else if (el && el->IsObject()) {
      form = Call(kClosest, el, {CefV8Value::CreateString("form")});
    }
    if (form && IsForm(form)) {
      *scope = form;
      CefRefPtr<CefV8Value> elements = Call(kFormElements, form);
      CefRefPtr<CefV8Value> len = elements ? Call(kCollectionLength, elements) : nullptr;
      const int n = len && (len->IsInt() || len->IsUInt()) ? len->GetIntValue() : 0;
      for (int i = 0; i < n && inputs->size() < kMaxInputs; ++i) {
        CefRefPtr<CefV8Value> item = Call(kCollectionItem, elements, {CefV8Value::CreateInt(i)});
        if (IsInput(item)) inputs->push_back(item);
      }
      return true;
    }
    *scope = originals_[kDocument];
    CefRefPtr<CefV8Value> list =
        Call(kQuerySelectorAll, originals_[kDocument], {CefV8Value::CreateString("input")});
    CefRefPtr<CefV8Value> len = list ? Call(kNodeListLength, list) : nullptr;
    const int n = len && (len->IsInt() || len->IsUInt()) ? len->GetIntValue() : 0;
    for (int i = 0; i < n && inputs->size() < kMaxInputs; ++i) {
      CefRefPtr<CefV8Value> item = Call(kNodeListItem, list, {CefV8Value::CreateInt(i)});
      if (!IsInput(item)) continue;
      CefRefPtr<CefV8Value> owner = Call(kInputForm, item);
      if (owner && owner->IsObject()) continue;  // Belongs to a form: not this scope.
      inputs->push_back(item);
    }
    return true;
  }

  // Reads the inputs (password values only with |with_values|) and classifies them. Keeps the
  // candidate inputs in |fields_| (index-aligned with the classification).
  FormRoles Classify(CefRefPtr<CefV8Value> el, bool with_values, std::vector<FieldInfo>* infos) {
    std::vector<CefRefPtr<CefV8Value>> inputs;
    CefRefPtr<CefV8Value> scope;
    Scope(el, &inputs, &scope);
    std::vector<CefRefPtr<CefV8Value>> kept;
    infos->clear();
    for (const CefRefPtr<CefV8Value>& in : inputs) {
      FieldInfo f;
      f.type = Lower(Str(Call(kInputType, in)));
      if (!passwords::IsCandidateType(f.type)) continue;
      f.autocomplete = Lower(Attr(in, "autocomplete"));
      f.hints = Lower(Attr(in, "name") + " " + Attr(in, "id") + " " + Attr(in, "placeholder") + " " +
                      Attr(in, "aria-label"));
      f.visible = Visible(in);
      f.disabled = IsTrue(Call(kInputDisabled, in)) || IsTrue(Call(kInputReadOnly, in));
      if (with_values && f.type == "password") f.value = Str(Call(kValueGet, in));
      infos->push_back(std::move(f));
      kept.push_back(in);
    }
    FormRoles roles = passwords::ClassifyForm(*infos);
    fields_ = std::move(kept);
    scope_ = scope;
    roles_ = roles;
    return roles;
  }

  int IndexOf(CefRefPtr<CefV8Value> el) {
    for (size_t i = 0; i < fields_.size(); ++i) {
      if (fields_[i]->IsSame(el)) return static_cast<int>(i);
    }
    return -1;
  }

  void OnFocus(CefRefPtr<CefV8Value> el) {
    if (!IsInput(el)) {
      if (sent_role_ != "none") SendFocus("none");
      return;
    }
    std::vector<FieldInfo> infos;
    const FormRoles roles = Classify(el, false, &infos);
    SendFocus(passwords::FocusRole(roles, IndexOf(el)));
  }

  void SendFocus(const std::string& role) {
    sent_role_ = role;
    Send(passwords::kFocusMessage, {role});
  }

  // Values typed into the scope of |el|: sent as "submit" or "pending".
  void Capture(CefRefPtr<CefV8Value> el, const char* kind) {
    std::vector<FieldInfo> infos;
    const FormRoles roles = Classify(el, true, &infos);
    if (roles.kind == FormKind::kNone) return;
    auto value = [&](int i) { return i >= 0 ? Str(Call(kValueGet, fields_[i])) : std::string(); };
    std::string username = value(roles.username);
    std::string password, new_password;
    if (roles.kind == FormKind::kLogin) {
      password = value(roles.password);
    } else if (roles.kind == FormKind::kSignup) {
      password = value(roles.new_password);
    } else if (roles.kind == FormKind::kChangePassword) {
      password = value(roles.password);
      new_password = value(roles.new_password);
    }
    for (FieldInfo& f : infos) f.value.assign(f.value.size(), '\0');
    if (password.empty() && new_password.empty() && (roles.kind != FormKind::kUsernameOnly || username.empty())) {
      return;
    }
    if (username.size() > passwords::kMaxFieldBytes || password.size() > passwords::kMaxFieldBytes ||
        new_password.size() > passwords::kMaxFieldBytes) {
      return;
    }
    Send(passwords::kCaptureMessage, {kind, username, password, new_password});
    // Wipe our copies (the page's own field still holds them, of course).
    for (std::string* s : {&username, &password, &new_password}) s->assign(s->size(), '\0');
    if (std::string(kind) == "pending") {
      const int pw = roles.kind == FormKind::kChangePassword ? roles.new_password
                     : roles.password >= 0                    ? roles.password
                                                              : roles.new_password;
      if (pw >= 0) {
        watched_password_ = fields_[pw];
        ++gone_generation_;
        ScheduleGoneCheck(0);
      }
    }
  }

  void ScheduleGoneCheck(size_t step) {
    CefRefPtr<FrameWatch> self(this);
    const int generation = gone_generation_;
    CefPostDelayedTask(TID_RENDERER, base::BindOnce([](CefRefPtr<FrameWatch> w, int g, size_t s) {
                         w->CheckGone(g, s);
                       }, self, generation, step),
                       kGoneChecksMs[step]);
  }

  void OnSubmit(CefRefPtr<CefV8Value> form) {
    if (IsForm(form)) Capture(form, "submit");
  }

  void OnClick(CefRefPtr<CefV8Value> el) {
    if (!el || !el->IsObject()) return;
    CefRefPtr<CefV8Value> button = Call(
        kClosest, el,
        {CefV8Value::CreateString("button, input[type=submit], input[type=image], input[type=button], "
                                  "[role=button], a")});
    if (!button || !button->IsObject()) return;
    // A real submit button fires "submit" as well: the form's submit handler reports that one.
    Capture(button, "pending");
  }

  void OnEnter(CefRefPtr<CefV8Value> el) {
    if (IsInput(el)) Capture(el, "pending");
  }

  void ReportForms() {
    CefRefPtr<CefV8Value> list = Call(kQuerySelectorAll, originals_[kDocument],
                                      {CefV8Value::CreateString("input[type=password]")});
    CefRefPtr<CefV8Value> len = list ? Call(kNodeListLength, list) : nullptr;
    const int n = len && (len->IsInt() || len->IsUInt()) ? len->GetIntValue() : 0;
    bool visible = false;
    for (int i = 0; i < n && i < static_cast<int>(kMaxInputs) && !visible; ++i) {
      CefRefPtr<CefV8Value> item = Call(kNodeListItem, list, {CefV8Value::CreateInt(i)});
      if (item && item->IsObject() && Visible(item)) visible = true;
    }
    if (reported_forms_ == (visible ? 1 : 0)) return;
    reported_forms_ = visible ? 1 : 0;
    CefRefPtr<CefProcessMessage> m = CefProcessMessage::Create(passwords::kFormsMessage);
    m->GetArgumentList()->SetBool(0, visible);
    frame_->SendProcessMessage(PID_BROWSER, m);
  }

  void SetValue(CefRefPtr<CefV8Value> input, const std::string& value) {
    Call(kValueSet, input, {CefV8Value::CreateString(value)});
    for (const char* type : {"input", "change"}) {
      CefRefPtr<CefV8Value> event = originals_[kMakeEvent]->ExecuteFunctionWithContext(
          context_, nullptr, {CefV8Value::CreateString(type)});
      if (event && event->IsObject()) Call(kDispatchEvent, input, {event});
    }
  }

  void Send(const char* name, std::initializer_list<std::string> args) {
    if (!frame_ || !frame_->IsValid()) return;
    CefRefPtr<CefProcessMessage> m = CefProcessMessage::Create(name);
    CefRefPtr<CefListValue> list = m->GetArgumentList();
    size_t i = 0;
    for (const std::string& a : args) list->SetString(i++, a);
    frame_->SendProcessMessage(PID_BROWSER, m);
  }

  CefRefPtr<CefFrame> frame_;
  CefRefPtr<CefV8Context> context_;
  std::vector<CefRefPtr<CefV8Value>> originals_;
  // Our listeners (they keep this object alive; Detach breaks the cycle).
  std::vector<CefRefPtr<CefV8Value>> handlers_;
  // The form (or document) of the field focused / submitted last, its candidate inputs and roles.
  CefRefPtr<CefV8Value> scope_;
  std::vector<CefRefPtr<CefV8Value>> fields_;
  FormRoles roles_;
  std::string sent_role_ = "none";
  CefRefPtr<CefV8Value> watched_password_;
  int gone_generation_ = 0;
  int reported_forms_ = -1;
  IMPLEMENT_REFCOUNTING(FrameWatch);
};

std::map<std::string, CefRefPtr<FrameWatch>>& Watches() {
  static std::map<std::string, CefRefPtr<FrameWatch>> watches;
  return watches;
}

bool IsWebUrl(const std::string& url) {
  return url.rfind("https://", 0) == 0 || url.rfind("http://", 0) == 0;
}

}  // namespace

void InstallPasswordWatch(CefRefPtr<CefFrame> frame, CefRefPtr<CefV8Context> context) {
  if (!frame || !context || !IsWebUrl(frame->GetURL().ToString())) return;
  CefRefPtr<CefV8Context> main_world = frame->GetV8Context();
  if (!main_world || !main_world->IsSame(context)) return;  // Isolated worlds: not the page.
  const std::string id = frame->GetIdentifier().ToString();
  auto& watches = Watches();
  if (auto it = watches.find(id); it != watches.end()) {
    it->second->Detach();
    watches.erase(it);
  }
  CefRefPtr<FrameWatch> watch = new FrameWatch(frame, context);
  if (watch->Install()) {
    watches[id] = watch;
  } else {
    watch->Detach();
  }
}

void ReleasePasswordWatch(CefRefPtr<CefFrame> frame, CefRefPtr<CefV8Context> context) {
  if (!frame) return;
  auto& watches = Watches();
  auto it = watches.find(frame->GetIdentifier().ToString());
  if (it == watches.end() || !it->second->IsFor(context)) return;
  it->second->Detach();
  watches.erase(it);
}

bool HandlePasswordMessage(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame,
                           CefRefPtr<CefProcessMessage> message) {
  const std::string name = message->GetName().ToString();
  const bool fill = name == passwords::kFillMessage;
  if (!fill && name != passwords::kGeneratedMessage) return false;
  if (!frame) return true;
  auto it = Watches().find(frame->GetIdentifier().ToString());
  if (it == Watches().end()) return true;
  CefRefPtr<CefListValue> args = message->GetArgumentList();
  if (fill) {
    if (args->GetSize() < 2 || args->GetType(0) != VTYPE_STRING || args->GetType(1) != VTYPE_STRING) {
      return true;
    }
    std::string username = args->GetString(0).ToString();
    std::string password = args->GetString(1).ToString();
    it->second->Fill(username, password);
    password.assign(password.size(), '\0');
  } else {
    if (args->GetSize() < 1 || args->GetType(0) != VTYPE_STRING) return true;
    std::string password = args->GetString(0).ToString();
    it->second->FillGenerated(password);
    password.assign(password.size(), '\0');
  }
  return true;
}

}  // namespace veyra
