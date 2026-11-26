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
  const I = HTMLInputElement.prototype, E = Element.prototype, Nd = Node.prototype;
  const C = HTMLCollection.prototype, N = NodeList.prototype, Ev = Event;
  return [EventTarget.prototype.addEventListener, g(Event.prototype, 'target'),
          g(KeyboardEvent.prototype, 'key'), I, Object.prototype.isPrototypeOf, g(I, 'type'),
          g(I, 'value'), d(I, 'value').set, g(I, 'form'), E.getAttribute,
          g(HTMLFormElement.prototype, 'elements'), g(C, 'length'), C.item,
          Document.prototype.querySelectorAll, g(N, 'length'), N.item, E.checkVisibility,
          g(I, 'disabled'), E.closest, g(Nd, 'isConnected'),
          EventTarget.prototype.dispatchEvent,
          (t) => new Ev(t, {bubbles: true, composed: t === 'input'}),
          HTMLFormElement.prototype, document, g(I, 'readOnly'),
          Event.prototype.composedPath, Nd.getRootNode, ShadowRoot.prototype,
          DocumentFragment.prototype.querySelectorAll, g(E, 'shadowRoot'), g(ShadowRoot.prototype, 'host'),
          g(E, 'tagName'), g(Nd, 'textContent'), E, E.querySelectorAll];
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
  kComposedPath,
  kGetRootNode,
  kShadowRootPrototype,
  kFragmentQuerySelectorAll,
  kShadowRootGet,
  kShadowHost,
  kTagName,
  kTextContent,
  kElementPrototype,
  kElementQuerySelectorAll,
  kOriginalCount,
};

constexpr size_t kMaxInputs = 100;
// Elements visited when looking through open shadow roots (per walk).
constexpr int kMaxWalkElements = 4000;
constexpr int kMaxShadowDepth = 6;
// After a click / Enter in a password form: when to look whether the password field went away.
constexpr int kGoneChecksMs[] = {400, 1200, 2500, 5000};
// After the browser asks (veyra.pwd.scan): let custom elements render first.
constexpr int kDeepScanDelayMs = 600;
constexpr char kButtonSelector[] =
    "button, input[type=submit], input[type=image], input[type=button], [role=button], "
    "[role=link], a";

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
    focused_ = nullptr;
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
      // Only what the user did: a page cannot make the watch report by dispatching events.
      if (Trusted(event)) OnSubmit(Target(event));
    } else if (t == "click") {
      if (Trusted(event)) OnClick(Target(event));
    } else if (t == "keydown") {
      CefRefPtr<CefV8Value> key = Call(kEventKey, event);
      const std::string k =
          key && key->IsString() ? key->GetStringValue().ToString() : std::string();
      if ((k == "Enter" || k == " ") && Trusted(event)) OnKey(Target(event), k == "Enter");
    } else if (t == "DOMContentLoaded" || t == "load") {
      ReportForms(false);
    }
    return true;
  }

  // Browser -> renderer: one login for the form of the field focused last.
  void Fill(const std::string& username, const std::string& password) {
    if (!Enter()) return;
    if (roles_.kind != FormKind::kNone && Connected()) {
      // Never into a hidden or read-only username (the site's own copy on a password step).
      if (roles_.username >= 0 && !roles_.username_hidden && !username.empty()) {
        SetValue(fields_[roles_.username], username);
      }
      // An identifier step gets no password from the browser (empty): nothing to put anywhere.
      if (roles_.password >= 0 && !password.empty()) SetValue(fields_[roles_.password], password);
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

  // Browser -> renderer (veyra.pwd.scan): look for a password field in open shadow roots too.
  void ScheduleDeepReport() {
    CefRefPtr<FrameWatch> self(this);
    CefPostDelayedTask(TID_RENDERER,
                       base::BindOnce(
                           [](CefRefPtr<FrameWatch> w) {
                             if (w->Enter()) {
                               w->ReportForms(true);
                               w->context_->Exit();
                             }
                           },
                           self),
                       kDeepScanDelayMs);
  }

 private:
  CefRefPtr<CefV8Value> Call(int original, CefRefPtr<CefV8Value> self, const CefV8ValueList& args = {}) {
    if (original >= static_cast<int>(originals_.size())) return nullptr;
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

  static int Int(CefRefPtr<CefV8Value> v) {
    return v && (v->IsInt() || v->IsUInt()) ? v->GetIntValue() : 0;
  }

  // Event.isTrusted is an own, unforgeable property of every event object: a page can neither
  // redefine it nor shadow it from the prototype.
  static bool Trusted(CefRefPtr<CefV8Value> event) { return IsTrue(event->GetValue("isTrusted")); }

  void Listen(CefRefPtr<CefV8Value> target, const char* type, bool capture) {
    CefRefPtr<CefV8Value> fn = CefV8Value::CreateFunction(type, this);
    if (!fn) return;
    handlers_.push_back(fn);
    Call(kAddEventListener, target,
         {CefV8Value::CreateString(type), fn, CefV8Value::CreateBool(capture)});
  }

  // The element the event really happened on: the first node of its composed path, which is inside
  // an open shadow root when the event came from one (event.target is the shadow host there).
  // Closed shadow roots stay closed: their nodes are not in the path seen from the window.
  CefRefPtr<CefV8Value> Target(CefRefPtr<CefV8Value> event) {
    CefRefPtr<CefV8Value> path = Call(kComposedPath, event);
    if (path && path->IsArray() && path->GetArrayLength() > 0) {
      CefRefPtr<CefV8Value> first = path->GetValue(0);
      if (IsElement(first)) return first;
    }
    return Call(kEventTarget, event);
  }

  bool Is(int prototype, CefRefPtr<CefV8Value> el) {
    return el && el->IsObject() && IsTrue(Call(kIsPrototypeOf, originals_[prototype], {el}));
  }
  bool IsInput(CefRefPtr<CefV8Value> el) { return Is(kInputPrototype, el); }
  bool IsForm(CefRefPtr<CefV8Value> el) { return Is(kFormPrototype, el); }
  bool IsElement(CefRefPtr<CefV8Value> el) { return Is(kElementPrototype, el); }

  // The open shadow root |el| is in, or null (document tree, or not a node).
  CefRefPtr<CefV8Value> ShadowRootOf(CefRefPtr<CefV8Value> el) {
    if (!el || !el->IsObject()) return nullptr;
    CefRefPtr<CefV8Value> root = Call(kGetRootNode, el);
    return Is(kShadowRootPrototype, root) ? root : nullptr;
  }

  std::string Attr(CefRefPtr<CefV8Value> el, const char* name) {
    return Str(Call(kGetAttribute, el, {CefV8Value::CreateString(name)}));
  }

  // Whether the user can see |el|: not display:none (or in such a subtree), visibility:hidden or
  // opacity 0 (checkVisibility with those options), and not aria-hidden="true" (Google's identifier
  // page keeps such a password input for password managers).
  bool Visible(CefRefPtr<CefV8Value> el) {
    if (Lower(Attr(el, "aria-hidden")) == "true") return false;
    if (!originals_[kCheckVisibility] || !originals_[kCheckVisibility]->IsFunction()) return true;
    // Our own options object (own data properties: a page cannot intercept their reads).
    CefRefPtr<CefV8Value> options = CefV8Value::CreateObject(nullptr, nullptr);
    if (options) {
      options->SetValue("checkOpacity", CefV8Value::CreateBool(true), V8_PROPERTY_ATTRIBUTE_NONE);
      options->SetValue("checkVisibilityCSS", CefV8Value::CreateBool(true), V8_PROPERTY_ATTRIBUTE_NONE);
    }
    CefRefPtr<CefV8Value> v =
        options ? Call(kCheckVisibility, el, {options}) : Call(kCheckVisibility, el);
    return !v || !v->IsBool() || v->GetBoolValue();
  }

  // Whether |scope| (a form or the document) has a button or link labelled Next / Continue (the
  // first step of an identifier-first sign-in). Bounded.
  bool HasNextButton(CefRefPtr<CefV8Value> scope) {
    if (!scope) return false;
    const int qsa = scope->IsSame(originals_[kDocument]) ? kQuerySelectorAll
                    : IsElement(scope)                   ? kElementQuerySelectorAll
                    : Is(kShadowRootPrototype, scope)    ? kFragmentQuerySelectorAll
                                                         : -1;
    if (qsa < 0) return false;
    CefRefPtr<CefV8Value> list = Call(qsa, scope, {CefV8Value::CreateString(kButtonSelector)});
    const int n = list ? Int(Call(kNodeListLength, list)) : 0;
    for (int i = 0; i < n && i < 40; ++i) {
      CefRefPtr<CefV8Value> b = Call(kNodeListItem, list, {CefV8Value::CreateInt(i)});
      if (!IsElement(b) || !Visible(b)) continue;
      if (passwords::IsNextLabel(Lower(ControlLabel(b, true)))) return true;
    }
    return false;
  }

  bool Connected() {
    if (fields_.empty()) return false;
    for (const CefRefPtr<CefV8Value>& f : fields_) {
      if (!IsTrue(Call(kIsConnected, f))) return false;
    }
    return true;
  }

  // Every element under |root| (the document, an element or an open shadow root) in tree order,
  // each open shadow tree right after its host; |visit| returns false to stop. Bounded by
  // |*budget| elements and kMaxShadowDepth nested shadow trees.
  template <typename Visit>
  void Walk(CefRefPtr<CefV8Value> root, int depth, int* budget, Visit&& visit) {
    if (!root || depth > kMaxShadowDepth || *budget <= 0) return;
    const int qsa = root->IsSame(originals_[kDocument]) ? kQuerySelectorAll
                    : Is(kShadowRootPrototype, root)    ? kFragmentQuerySelectorAll
                    : IsElement(root)                   ? kElementQuerySelectorAll
                                                        : -1;
    if (qsa < 0) return;
    CefRefPtr<CefV8Value> list = Call(qsa, root, {CefV8Value::CreateString("*")});
    const int n = list ? Int(Call(kNodeListLength, list)) : 0;
    for (int i = 0; i < n && *budget > 0; ++i) {
      --*budget;
      CefRefPtr<CefV8Value> el = Call(kNodeListItem, list, {CefV8Value::CreateInt(i)});
      if (!el || !el->IsObject()) continue;
      if (!visit(el)) {
        *budget = 0;
        return;
      }
      CefRefPtr<CefV8Value> shadow = Call(kShadowRootGet, el);  // Open shadow roots only.
      if (Is(kShadowRootPrototype, shadow)) Walk(shadow, depth + 1, budget, visit);
    }
  }

  // The inputs of |el|'s form (or of the document's form-less inputs) in document order. Inside an
  // open shadow root: the closest form across shadow boundaries, or the document, and every input
  // in it through open shadow roots (web components whose inputs live in their own shadow trees).
  void Scope(CefRefPtr<CefV8Value> el,
             std::vector<CefRefPtr<CefV8Value>>* inputs,
             CefRefPtr<CefV8Value>* scope,
             bool* in_shadow) {
    inputs->clear();
    *in_shadow = false;
    CefRefPtr<CefV8Value> form;
    if (IsForm(el)) {
      form = el;
    } else if (IsInput(el)) {
      form = Call(kInputForm, el);
    } else if (IsElement(el)) {
      form = Call(kClosest, el, {CefV8Value::CreateString("form")});
    }
    *in_shadow = ShadowRootOf(el) != nullptr;
    if (*in_shadow && !(form && IsForm(form))) {
      // Up through the shadow hosts to the closest form (or the document).
      CefRefPtr<CefV8Value> node = el;
      CefRefPtr<CefV8Value> container = originals_[kDocument];
      for (int depth = 0; depth <= kMaxShadowDepth && node; ++depth) {
        CefRefPtr<CefV8Value> f =
            IsElement(node) ? Call(kClosest, node, {CefV8Value::CreateString("form")}) : nullptr;
        if (f && IsForm(f)) {
          container = f;
          break;
        }
        CefRefPtr<CefV8Value> root = ShadowRootOf(node);
        if (!root) break;
        node = Call(kShadowHost, root);
      }
      *scope = container;
      CollectComposed(container, inputs);
      return;
    }
    if (form && IsForm(form)) {
      *scope = form;
      CefRefPtr<CefV8Value> elements = Call(kFormElements, form);
      const int n = elements ? Int(Call(kCollectionLength, elements)) : 0;
      for (int i = 0; i < n && inputs->size() < kMaxInputs; ++i) {
        CefRefPtr<CefV8Value> item = Call(kCollectionItem, elements, {CefV8Value::CreateInt(i)});
        if (IsInput(item)) inputs->push_back(item);
      }
      return;
    }
    *scope = originals_[kDocument];
    CefRefPtr<CefV8Value> list =
        Call(kQuerySelectorAll, originals_[kDocument], {CefV8Value::CreateString("input")});
    const int n = list ? Int(Call(kNodeListLength, list)) : 0;
    for (int i = 0; i < n && inputs->size() < kMaxInputs; ++i) {
      CefRefPtr<CefV8Value> item = Call(kNodeListItem, list, {CefV8Value::CreateInt(i)});
      if (!IsInput(item)) continue;
      CefRefPtr<CefV8Value> owner = Call(kInputForm, item);
      if (owner && owner->IsObject()) continue;  // Belongs to a form: not this scope.
      inputs->push_back(item);
    }
  }

  // Inputs under |container| (a form or the document) including open shadow trees.
  void CollectComposed(CefRefPtr<CefV8Value> container,
                       std::vector<CefRefPtr<CefV8Value>>* inputs) {
    int budget = kMaxWalkElements;
    Walk(container, 0, &budget, [&](CefRefPtr<CefV8Value> el) {
      if (IsInput(el)) inputs->push_back(el);
      return inputs->size() < kMaxInputs;
    });
  }
  // Reads the inputs (password values only with |with_values|) and classifies them. Keeps the
  // candidate inputs in |fields_| (index-aligned with the classification).
  FormRoles Classify(CefRefPtr<CefV8Value> el, bool with_values, std::vector<FieldInfo>* infos) {
    std::vector<CefRefPtr<CefV8Value>> inputs;
    CefRefPtr<CefV8Value> scope;
    bool in_shadow = false;
    Scope(el, &inputs, &scope, &in_shadow);
    std::vector<CefRefPtr<CefV8Value>> kept;
    infos->clear();
    for (const CefRefPtr<CefV8Value>& in : inputs) {
      FieldInfo f;
      f.type = Lower(Str(Call(kInputType, in)));
      f.autocomplete = Lower(Attr(in, "autocomplete"));
      if (!passwords::IsCandidateField(f.type, f.autocomplete)) continue;
      f.hints = Lower(Attr(in, "name") + " " + Attr(in, "id") + " " + Attr(in, "placeholder") + " " +
                      Attr(in, "aria-label"));
      f.visible = f.type != "hidden" && Visible(in);
      f.disabled = IsTrue(Call(kInputDisabled, in));
      f.readonly = IsTrue(Call(kInputReadOnly, in));
      if (with_values && f.type == "password") f.value = Str(Call(kValueGet, in));
      infos->push_back(std::move(f));
      kept.push_back(in);
    }
    FormRoles roles = passwords::ClassifyForm(*infos);
    if (roles.kind == FormKind::kNone && !infos->empty()) {
      // Maybe the first step of an identifier-first sign-in: a lone field and a "Next" button.
      roles = passwords::ClassifyForm(*infos, HasNextButton(scope));
    }
    fields_ = std::move(kept);
    scope_ = scope;
    roles_ = roles;
    shadow_ = in_shadow;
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
    const std::string role = passwords::FocusRole(roles, IndexOf(el));
    if (role != "none") {
      focused_ = el;
      focused_shadow_ = shadow_;
      focused_identifier_ = roles.kind == FormKind::kUsernameOnly;
      armed_ = true;
    }
    SendFocus(role, role == "none" ? "" : passwords::FormStep(roles));
  }

  // [role, step]: step "identifier" (a username-only step: the browser sends it no password),
  // "password" (a login form) or "".
  void SendFocus(const std::string& role, const std::string& step = "") {
    sent_role_ = role;
    Send(passwords::kFocusMessage, {role, step});
  }

  // Values typed into the scope of |el|: sent as "submit" or "pending". Returns false when that
  // scope holds no login form with something typed.
  bool Capture(CefRefPtr<CefV8Value> el, const char* kind) {
    std::vector<FieldInfo> infos;
    FormRoles roles = Classify(el, true, &infos);
    if (roles.kind == FormKind::kNone && (focused_shadow_ || focused_identifier_) &&
        FocusedStillThere() && SameLoginForm(el)) {
      // A control outside the tree of a web component's login fields, or the "Next" button of an
      // identifier step placed outside its form (a page-level button, not part of another form):
      // the login form focused last, if it is still there.
      roles = Classify(focused_, true, &infos);
    }
    if (roles.kind == FormKind::kNone) return false;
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
      return false;
    }
    if (username.size() > passwords::kMaxFieldBytes || password.size() > passwords::kMaxFieldBytes ||
        new_password.size() > passwords::kMaxFieldBytes) {
      return false;
    }
    Send(passwords::kCaptureMessage,
         {kind, username, password, new_password, shadow_ ? "shadow" : ""});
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
    return true;
  }

  // The login field focused last is still in the document (the fallback scope of Capture).
  bool FocusedStillThere() { return focused_ && IsTrue(Call(kIsConnected, focused_)); }

  // |el| has no form, or its form holds the login field focused last (across shadow hosts): never
  // a control of another form.
  bool SameLoginForm(CefRefPtr<CefV8Value> el) {
    CefRefPtr<CefV8Value> form = IsForm(el) ? el
                                 : IsElement(el)
                                     ? Call(kClosest, el, {CefV8Value::CreateString("form")})
                                     : nullptr;
    if (!form || !IsForm(form)) return true;
    CefRefPtr<CefV8Value> node = focused_;
    for (int depth = 0; depth <= kMaxShadowDepth && node; ++depth) {
      CefRefPtr<CefV8Value> f = Call(kClosest, node, {CefV8Value::CreateString("form")});
      if (f && f->IsSame(form)) return true;
      CefRefPtr<CefV8Value> root = ShadowRootOf(node);
      node = root ? Call(kShadowHost, root) : nullptr;
    }
    return false;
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

  // What the click means (form_classifier.h, ClickMayCommit).
  std::string ControlLabel(CefRefPtr<CefV8Value> control, bool button_like) {
    std::string label = Attr(control, "aria-label") + " " + Attr(control, "title") + " " +
                        Attr(control, "value") + " " + Attr(control, "id") + " " +
                        Attr(control, "name");
    if (button_like) {
      // The text of a button or link (a big container's text says nothing).
      const std::string text = Str(Call(kTextContent, control));
      if (text.size() <= 60) label += " " + text;
    }
    return label;
  }

  bool MayCommit(CefRefPtr<CefV8Value> control, bool button_like) {
    const std::string tag =
        Lower(Attr(control, "role")) == "link" ? "a" : Lower(Str(Call(kTagName, control)));
    return passwords::ClickMayCommit(tag, Lower(Attr(control, "type")),
                                     Lower(ControlLabel(control, button_like)));
  }

  void OnClick(CefRefPtr<CefV8Value> el) {
    if (!IsElement(el)) return;
    CefRefPtr<CefV8Value> button = Call(kClosest, el, {CefV8Value::CreateString(kButtonSelector)});
    if (button && IsElement(button)) {
      // A real submit button fires "submit" as well: the form's submit handler reports that one.
      if (MayCommit(button, true)) Capture(button, "pending");
      return;
    }
    // Any other element: only once a login field of this document was focused (a script sign-in
    // with a <div> as its button), never form fields themselves.
    if (armed_ && MayCommit(el, false)) Capture(el, "pending");
  }

  void OnKey(CefRefPtr<CefV8Value> el, bool enter) {
    if (IsInput(el)) {
      if (enter) Capture(el, "pending");
      return;
    }
    // Enter / Space on the focused element itself when it is a script's button (role=button or a
    // tabindex), not a real button or link (those fire a click).
    if (!armed_ || !IsElement(el)) return;
    const std::string tag = Lower(Str(Call(kTagName, el)));
    if (tag == "button" || tag == "a" || tag == "select" || tag == "textarea") return;
    if (Lower(Attr(el, "role")) != "button" && Attr(el, "tabindex").empty()) return;
    if (MayCommit(el, true)) Capture(el, "pending");
  }

  // Whether a visible password field is in the document; |deep| also looks through open shadow
  // roots (asked by the browser after a sign-in in a shadow root). The first report of a document
  // and every change are sent; a deep report always is.
  void ReportForms(bool deep) {
    bool visible = false;
    CefRefPtr<CefV8Value> list = Call(kQuerySelectorAll, originals_[kDocument],
                                      {CefV8Value::CreateString("input[type=password]")});
    const int n = list ? Int(Call(kNodeListLength, list)) : 0;
    for (int i = 0; i < n && i < static_cast<int>(kMaxInputs) && !visible; ++i) {
      CefRefPtr<CefV8Value> item = Call(kNodeListItem, list, {CefV8Value::CreateInt(i)});
      if (item && item->IsObject() && Visible(item)) visible = true;
    }
    if (deep && !visible) {
      int budget = kMaxWalkElements;
      Walk(originals_[kDocument], 0, &budget, [&](CefRefPtr<CefV8Value> el) {
        if (IsInput(el) && Lower(Str(Call(kInputType, el))) == "password" && Visible(el))
          visible = true;
        return !visible;
      });
    }
    if (!deep && reported_forms_ == (visible ? 1 : 0)) return;
    if (!deep) reported_forms_ = visible ? 1 : 0;
    if (!frame_ || !frame_->IsValid()) return;
    CefRefPtr<CefProcessMessage> m = CefProcessMessage::Create(passwords::kFormsMessage);
    m->GetArgumentList()->SetBool(0, visible);
    m->GetArgumentList()->SetBool(1, deep);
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
  bool shadow_ = false;  // |fields_| came from a walk through shadow roots.
  // The login field focused last; set once one was (clicks on plain elements count from then on).
  CefRefPtr<CefV8Value> focused_;
  bool focused_shadow_ = false;
  bool focused_identifier_ = false;  // It was the username of an identifier-only step.
  bool armed_ = false;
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
  const bool scan = name == passwords::kScanMessage;
  if (!fill && !scan && name != passwords::kGeneratedMessage) return false;
  if (!frame) return true;
  auto it = Watches().find(frame->GetIdentifier().ToString());
  if (it == Watches().end()) return true;
  CefRefPtr<CefListValue> args = message->GetArgumentList();
  if (scan) {
    it->second->ScheduleDeepReport();
  } else if (fill) {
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
