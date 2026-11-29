#include "app/core/link_click_renderer.h"

#include <algorithm>
#include <map>
#include <string>
#include <vector>

#include "app/core/link_open_rules.h"
#include "include/cef_process_message.h"

namespace veyra {
namespace {

// The browser's own functions, captured before any page script runs (the
// order is Original's).
constexpr char kOriginalsScript[] = R"JS((() => {
  const g = (o, k) => Object.getOwnPropertyDescriptor(o, k).get;
  const M = MouseEvent.prototype, A = HTMLAnchorElement.prototype, R = HTMLAreaElement.prototype;
  return [EventTarget.prototype.addEventListener, Event.prototype.composedPath, Object.prototype.isPrototypeOf,
          M, g(M, 'button'), g(M, 'ctrlKey'), g(M, 'shiftKey'), g(M, 'altKey'), g(M, 'metaKey'),
          A, g(A, 'href'), g(A, 'target'), R, g(R, 'href'), g(R, 'target'), Element.prototype.hasAttribute];
})())JS";

enum Original {
  kAddEventListener,
  kComposedPath,
  kIsPrototypeOf,
  kMouseEventPrototype,
  kButton,
  kCtrlKey,
  kShiftKey,
  kAltKey,
  kMetaKey,
  kAnchorPrototype,
  kAnchorHref,
  kAnchorTarget,
  kAreaPrototype,
  kAreaHref,
  kAreaTarget,
  kHasAttribute,
  kOriginalCount
};

// Elements of a click's composed path looked at for the link.
constexpr int kMaxPathLength = 64;

class FrameLinkWatch : public CefV8Handler {
 public:
  FrameLinkWatch(CefRefPtr<CefFrame> frame, CefRefPtr<CefV8Context> context)
      : frame_(frame), context_(context) {}

  bool Install() {
    CefRefPtr<CefV8Value> list;
    CefRefPtr<CefV8Exception> exception;
    if (!context_->Eval(kOriginalsScript, CefString(), 0, list, exception) || !list || !list->IsArray() ||
        list->GetArrayLength() != kOriginalCount) {
      return false;
    }
    for (int i = 0; i < kOriginalCount; ++i) {
      CefRefPtr<CefV8Value> v = list->GetValue(i);
      if (!v || !v->IsObject()) return false;
      originals_.push_back(v);
    }
    capture_ = CefV8Value::CreateFunction("capture", this);
    bubble_ = CefV8Value::CreateFunction("bubble", this);
    CefRefPtr<CefV8Value> window = context_->GetGlobal();
    if (!capture_ || !bubble_ || !window || !window->IsObject()) return false;
    Call(kAddEventListener, window, {CefV8Value::CreateString("click"), capture_, CefV8Value::CreateBool(true)});
    Call(kAddEventListener, window, {CefV8Value::CreateString("click"), bubble_, CefV8Value::CreateBool(false)});
    return true;
  }

  bool IsFor(CefRefPtr<CefV8Context> context) const { return context_ && context_->IsSame(context); }

  // The document goes away: drop the references (the listener functions keep
  // this object; this breaks the cycle).
  void Detach() {
    originals_.clear();
    capture_ = bubble_ = nullptr;
    event_ = link_ = nullptr;
    context_ = nullptr;
    frame_ = nullptr;
  }

  bool Execute(const CefString& name, CefRefPtr<CefV8Value> object, const CefV8ValueList& arguments,
               CefRefPtr<CefV8Value>& retval, CefString& exception) override {
    if (!context_ || arguments.empty() || !arguments[0] || !arguments[0]->IsObject()) return true;
    if (name.ToString() == "capture") {
      OnCapture(arguments[0]);
    } else {
      OnBubble(arguments[0]);
    }
    return true;
  }

 private:
  CefRefPtr<CefV8Value> Call(int original, CefRefPtr<CefV8Value> self, const CefV8ValueList& args = {}) {
    return originals_[original]->ExecuteFunctionWithContext(context_, self, args);
  }

  bool IsTrue(CefRefPtr<CefV8Value> v) { return v && v->IsBool() && v->GetBoolValue(); }

  bool Is(int prototype, CefRefPtr<CefV8Value> value) {
    return IsTrue(Call(kIsPrototypeOf, originals_[prototype], {value}));
  }

  std::string String(int getter, CefRefPtr<CefV8Value> self) {
    CefRefPtr<CefV8Value> v = Call(getter, self);
    return v && v->IsString() ? v->GetStringValue().ToString() : std::string();
  }

  // The link the click is on (closest <a>/<area> in the composed path), or
  // null. |area| tells which kind it is.
  CefRefPtr<CefV8Value> FindLink(CefRefPtr<CefV8Value> event, bool* area) {
    CefRefPtr<CefV8Value> path = Call(kComposedPath, event);
    if (!path || !path->IsArray()) return nullptr;
    const int n = std::min(path->GetArrayLength(), kMaxPathLength);
    for (int i = 0; i < n; ++i) {
      CefRefPtr<CefV8Value> el = path->GetValue(i);
      if (!el || !el->IsObject()) continue;
      if (Is(kAnchorPrototype, el)) {
        *area = false;
        return el;
      }
      if (Is(kAreaPrototype, el)) {
        *area = true;
        return el;
      }
    }
    return nullptr;
  }

  link_open::Click Describe(CefRefPtr<CefV8Value> event, CefRefPtr<CefV8Value> link, bool area) {
    link_open::Click c;
    // isTrusted is an own, unforgeable property of every event object.
    c.trusted = IsTrue(event->GetValue("isTrusted"));
    c.main_frame = true;  // Installed in top frames only.
    CefRefPtr<CefV8Value> button = Call(kButton, event);
    c.button = button && (button->IsInt() || button->IsUInt()) ? button->GetIntValue() : -1;
    c.ctrl = IsTrue(Call(kCtrlKey, event));
    c.shift = IsTrue(Call(kShiftKey, event));
    c.alt = IsTrue(Call(kAltKey, event));
    c.meta = IsTrue(Call(kMetaKey, event));
    c.href = String(area ? kAreaHref : kAnchorHref, link);
    c.target = String(area ? kAreaTarget : kAnchorTarget, link);
    c.download = IsTrue(Call(kHasAttribute, link, {CefV8Value::CreateString("download")}));
    return c;
  }

  void OnCapture(CefRefPtr<CefV8Value> event) {
    event_ = link_ = nullptr;
    sent_.clear();
    if (!Is(kMouseEventPrototype, event)) return;
    bool area = false;
    CefRefPtr<CefV8Value> link = FindLink(event, &area);
    if (!link) return;
    const link_open::Click c = Describe(event, link, area);
    if (!link_open::ShouldReport(c)) return;
    event_ = event;
    link_ = link;
    area_ = area;
    Send(c.href);
  }

  void OnBubble(CefRefPtr<CefV8Value> event) {
    if (!event_ || !link_ || !event_->IsSame(event)) return;
    const link_open::Click c = Describe(event, link_, area_);
    if (c.href != sent_ && link_open::ShouldReport(c)) Send(c.href);
    event_ = link_ = nullptr;
  }

  void Send(const std::string& url) {
    if (!frame_ || !frame_->IsValid()) return;
    sent_ = url;
    CefRefPtr<CefProcessMessage> message = CefProcessMessage::Create(link_open::kLinkClickMessage);
    message->GetArgumentList()->SetString(0, url);
    frame_->SendProcessMessage(PID_BROWSER, message);
  }

  CefRefPtr<CefFrame> frame_;
  CefRefPtr<CefV8Context> context_;
  std::vector<CefRefPtr<CefV8Value>> originals_;
  CefRefPtr<CefV8Value> capture_;
  CefRefPtr<CefV8Value> bubble_;
  // The click being dispatched and its link (between the two listeners).
  CefRefPtr<CefV8Value> event_;
  CefRefPtr<CefV8Value> link_;
  bool area_ = false;
  std::string sent_;
  IMPLEMENT_REFCOUNTING(FrameLinkWatch);
};

// The watches of this renderer process, by frame identifier.
std::map<std::string, CefRefPtr<FrameLinkWatch>>& Watches() {
  static std::map<std::string, CefRefPtr<FrameLinkWatch>> watches;
  return watches;
}

}  // namespace

void InstallLinkClickWatch(CefRefPtr<CefFrame> frame, CefRefPtr<CefV8Context> context) {
  if (!frame || !context || !frame->IsMain() || !link_open::IsWebUrl(frame->GetURL().ToString())) return;
  // Only the page's main world (not isolated worlds of DevTools or Chromium).
  CefRefPtr<CefV8Context> main_world = frame->GetV8Context();
  if (!main_world || !main_world->IsSame(context)) return;
  const std::string id = frame->GetIdentifier().ToString();
  auto& watches = Watches();
  if (auto it = watches.find(id); it != watches.end()) {
    it->second->Detach();  // The frame's previous document.
    watches.erase(it);
  }
  CefRefPtr<FrameLinkWatch> watch = new FrameLinkWatch(frame, context);
  if (watch->Install()) {
    watches[id] = watch;
  } else {
    watch->Detach();
  }
}

void ReleaseLinkClickWatch(CefRefPtr<CefFrame> frame, CefRefPtr<CefV8Context> context) {
  if (!frame) return;
  auto& watches = Watches();
  auto it = watches.find(frame->GetIdentifier().ToString());
  if (it == watches.end() || !it->second->IsFor(context)) return;
  it->second->Detach();
  watches.erase(it);
}

}  // namespace veyra
