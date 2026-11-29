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
  const M = MouseEvent.prototype, K = KeyboardEvent.prototype;
  const A = HTMLAnchorElement.prototype, R = HTMLAreaElement.prototype;
  return [EventTarget.prototype.addEventListener, Event.prototype.composedPath, Object.prototype.isPrototypeOf,
          g(Event.prototype, 'type'),
          M, g(M, 'button'), g(M, 'ctrlKey'), g(M, 'shiftKey'), g(M, 'altKey'), g(M, 'metaKey'),
          K, g(K, 'key'), g(K, 'ctrlKey'), g(K, 'shiftKey'), g(K, 'altKey'), g(K, 'metaKey'),
          A, g(A, 'href'), g(A, 'target'), R, g(R, 'href'), g(R, 'target'), Element.prototype.hasAttribute];
})())JS";

enum Original {
  kAddEventListener,
  kComposedPath,
  kIsPrototypeOf,
  kEventType,
  kMouseEventPrototype,
  kMouseButton,
  kMouseCtrl,
  kMouseShift,
  kMouseAlt,
  kMouseMeta,
  kKeyboardEventPrototype,
  kKey,
  kKeyCtrl,
  kKeyShift,
  kKeyAlt,
  kKeyMeta,
  kAnchorPrototype,
  kAnchorHref,
  kAnchorTarget,
  kAreaPrototype,
  kAreaHref,
  kAreaTarget,
  kHasAttribute,
  kOriginalCount
};

// Elements of an event's composed path looked at for the link.
constexpr int kMaxPathLength = 64;

// One top frame document's watch. The link is reported as early as possible:
// the browser may see the navigation's start before a message sent just
// before it (separate IPC channels, navigation tasks run first), so a report
// sent at the press of the button (or the Enter key) is the reliable one:
//   mousedown, capture phase   the link under the pointer (resets);
//   mousedown, bubble phase    again if a page handler changed its href
//                              (search result pages rewrite links on press);
//   keydown Enter, capture     the focused link (resets);
//   click, capture and bubble  again if the href differs from the last report
//                              (a change made while the click runs may come
//                              too late: such a link may stay in the tab).
// Renderer main thread only.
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
    for (const char* type : {"mousedown", "click"}) {
      Listen(window, type, capture_, true);
      Listen(window, type, bubble_, false);
    }
    Listen(window, "keydown", capture_, true);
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
    OnEvent(arguments[0], name.ToString() == "capture");
    return true;
  }

 private:
  CefRefPtr<CefV8Value> Call(int original, CefRefPtr<CefV8Value> self, const CefV8ValueList& args = {}) {
    return originals_[original]->ExecuteFunctionWithContext(context_, self, args);
  }

  void Listen(CefRefPtr<CefV8Value> target, const char* type, CefRefPtr<CefV8Value> fn, bool capture) {
    Call(kAddEventListener, target, {CefV8Value::CreateString(type), fn, CefV8Value::CreateBool(capture)});
  }

  static bool IsTrue(CefRefPtr<CefV8Value> v) { return v && v->IsBool() && v->GetBoolValue(); }

  bool Is(int prototype, CefRefPtr<CefV8Value> value) {
    return IsTrue(Call(kIsPrototypeOf, originals_[prototype], {value}));
  }

  std::string String(int getter, CefRefPtr<CefV8Value> self) {
    CefRefPtr<CefV8Value> v = Call(getter, self);
    return v && v->IsString() ? v->GetStringValue().ToString() : std::string();
  }

  // The link the event is on (closest <a>/<area> in the composed path), or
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

  // |keyboard|: a keydown (Enter), else a mouse event.
  link_open::Click Describe(CefRefPtr<CefV8Value> event, CefRefPtr<CefV8Value> link, bool area, bool keyboard) {
    link_open::Click c;
    // isTrusted is an own, unforgeable property of every event object.
    c.trusted = IsTrue(event->GetValue("isTrusted"));
    c.main_frame = true;  // Installed in top frames only.
    if (keyboard) {
      c.button = String(kKey, event) == "Enter" ? 0 : -1;
    } else {
      CefRefPtr<CefV8Value> button = Call(kMouseButton, event);
      c.button = button && (button->IsInt() || button->IsUInt()) ? button->GetIntValue() : -1;
    }
    c.ctrl = IsTrue(Call(keyboard ? kKeyCtrl : kMouseCtrl, event));
    c.shift = IsTrue(Call(keyboard ? kKeyShift : kMouseShift, event));
    c.alt = IsTrue(Call(keyboard ? kKeyAlt : kMouseAlt, event));
    c.meta = IsTrue(Call(keyboard ? kKeyMeta : kMouseMeta, event));
    c.href = String(area ? kAreaHref : kAnchorHref, link);
    c.target = String(area ? kAreaTarget : kAnchorTarget, link);
    c.download = IsTrue(Call(kHasAttribute, link, {CefV8Value::CreateString("download")}));
    return c;
  }

  void OnEvent(CefRefPtr<CefV8Value> event, bool capture) {
    const std::string type = String(kEventType, event);
    const bool keyboard = type == "keydown";
    if (keyboard ? !Is(kKeyboardEventPrototype, event) : !Is(kMouseEventPrototype, event)) return;
    const bool press = keyboard || type == "mousedown";
    if (!capture) {
      // Bubble phase: the same event's link again (its href may have changed).
      if (!event_ || !link_ || !event_->IsSame(event)) return;
      Report(Describe(event, link_, area_, keyboard));
      event_ = link_ = nullptr;
      return;
    }
    event_ = link_ = nullptr;
    if (press) sent_.clear();
    // Cheap checks first: most key presses and many clicks are not on links.
    if (keyboard && String(kKey, event) != "Enter") return;
    if (!keyboard) {
      CefRefPtr<CefV8Value> button = Call(kMouseButton, event);
      if (!button || !(button->IsInt() || button->IsUInt()) || button->GetIntValue() != 0) return;
    }
    bool area = false;
    CefRefPtr<CefV8Value> link = FindLink(event, &area);
    if (!link) return;
    const link_open::Click c = Describe(event, link, area, keyboard);
    if (!link_open::ShouldReport(c)) return;
    event_ = event;
    link_ = link;
    area_ = area;
    Report(c);
  }

  void Report(const link_open::Click& c) {
    if (c.href == sent_ || !link_open::ShouldReport(c) || !frame_ || !frame_->IsValid()) return;
    sent_ = c.href;
    CefRefPtr<CefProcessMessage> message = CefProcessMessage::Create(link_open::kLinkClickMessage);
    message->GetArgumentList()->SetString(0, c.href);
    frame_->SendProcessMessage(PID_BROWSER, message);
  }

  CefRefPtr<CefFrame> frame_;
  CefRefPtr<CefV8Context> context_;
  std::vector<CefRefPtr<CefV8Value>> originals_;
  CefRefPtr<CefV8Value> capture_;
  CefRefPtr<CefV8Value> bubble_;
  // The event being dispatched and its link (between its two listeners).
  CefRefPtr<CefV8Value> event_;
  CefRefPtr<CefV8Value> link_;
  bool area_ = false;
  std::string sent_;  // The last URL reported for the current press.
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
