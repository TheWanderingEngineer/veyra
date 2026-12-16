#include "app/core/link_preview_renderer.h"

#include <map>
#include <string>

#include "include/cef_process_message.h"

namespace veyra {
namespace {

// The watch: |report(href)| and |mode()| are the browser's native functions,
// everything else the page's own built-ins captured before any page script
// runs (OnContextCreated), reached only through this closure.
constexpr char kWatchScript[] = R"JS(((report, mode) => {
  const apply = Reflect.apply;
  const g = (o, k) => Object.getOwnPropertyDescriptor(o, k).get;
  const add = EventTarget.prototype.addEventListener;
  const prevent = Event.prototype.preventDefault, stop = Event.prototype.stopImmediatePropagation;
  const path = Event.prototype.composedPath, isProto = Object.prototype.isPrototypeOf;
  const M = MouseEvent.prototype, A = HTMLAnchorElement.prototype, R = HTMLAreaElement.prototype;
  const button = g(M, 'button'), alt = g(M, 'altKey'), ctrl = g(M, 'ctrlKey'), meta = g(M, 'metaKey');
  const shift = g(M, 'shiftKey'), cx = g(M, 'clientX'), cy = g(M, 'clientY');
  const aHref = g(A, 'href'), rHref = g(R, 'href'), starts = String.prototype.startsWith;
  const later = setTimeout, cancelLater = clearTimeout, now = Date.now, w = window;
  const link = (e) => {
    const p = apply(path, e, []);
    for (let i = 0; i < p.length && i < 64; i++) {
      const el = p[i];
      if (apply(isProto, A, [el])) return apply(aHref, el, []);
      if (apply(isProto, R, [el])) return apply(rHref, el, []);
    }
    return '';
  };
  const web = (u) => typeof u === 'string' && (apply(starts, u, ['https://']) || apply(starts, u, ['http://']));
  const plain = (e) => apply(button, e, []) === 0 && !apply(ctrl, e, []) && !apply(meta, e, []) && !apply(shift, e, []);
  const swallow = (e) => { apply(prevent, e, []); apply(stop, e, []); };
  let timer = 0, at = null, fired = 0;
  const cancel = () => { if (timer) apply(cancelLater, w, [timer]); timer = 0; at = null; };
  apply(add, w, ['click', (e) => {
    if (!e.isTrusted) return;
    if (fired) {
      const held = apply(now, Date, []) - fired < 2000;
      fired = 0;
      if (held) return swallow(e);  // The click that ends a long press.
    }
    if (!apply(alt, e, []) || !plain(e) || mode() !== 'alt') return;
    const u = link(e);
    if (!web(u)) return;
    swallow(e);  // Blink would download the link.
    report(u);
  }, true]);
  apply(add, w, ['pointerdown', (e) => {
    cancel();
    if (!e.isTrusted || !plain(e) || apply(alt, e, []) || mode() !== 'longpress') return;
    const u = link(e);
    if (!web(u)) return;
    at = [apply(cx, e, []), apply(cy, e, []), u];
    timer = apply(later, w, [() => { const target = at && at[2]; timer = 0; at = null; if (!target) return; fired = apply(now, Date, []); report(target); }, LONG_PRESS_MS]);
  }, true]);
  apply(add, w, ['pointermove', (e) => {
    if (!at) return;
    const dx = apply(cx, e, []) - at[0], dy = apply(cy, e, []) - at[1];
    if (dx * dx + dy * dy > 64) cancel();
  }, true]);
  for (const type of ['pointerup', 'pointercancel', 'dragstart', 'wheel', 'blur']) apply(add, w, [type, cancel, true]);
}))JS";

std::map<int, std::string>& Modes() {
  static std::map<int, std::string> modes;
  return modes;
}

class Native : public CefV8Handler {
 public:
  Native(int browser_id, CefRefPtr<CefFrame> frame) : browser_id_(browser_id), frame_(frame) {}

  bool Execute(const CefString& name, CefRefPtr<CefV8Value> object, const CefV8ValueList& arguments,
               CefRefPtr<CefV8Value>& retval, CefString& exception) override {
    if (name == "mode") {
      const auto it = Modes().find(browser_id_);
      retval = CefV8Value::CreateString(it == Modes().end() ? std::string("shift") : it->second);
      return true;
    }
    if (name == "report" && !arguments.empty() && arguments[0] && arguments[0]->IsString() && frame_ &&
        frame_->IsValid()) {
      const std::string href = arguments[0]->GetStringValue().ToString();
      if (href.size() > 8192) return true;
      CefRefPtr<CefProcessMessage> message = CefProcessMessage::Create(kLinkPreviewMessage);
      message->GetArgumentList()->SetString(0, href);
      frame_->SendProcessMessage(PID_BROWSER, message);
    }
    return true;
  }

  void Detach() { frame_ = nullptr; }

 private:
  const int browser_id_;
  CefRefPtr<CefFrame> frame_;
  IMPLEMENT_REFCOUNTING(Native);
};

// The natives of this renderer's top frames, by frame identifier (their
// frame reference goes with the document).
std::map<std::string, std::pair<CefRefPtr<CefV8Context>, CefRefPtr<Native>>>& Watches() {
  static std::map<std::string, std::pair<CefRefPtr<CefV8Context>, CefRefPtr<Native>>> watches;
  return watches;
}

bool IsWebUrl(const std::string& url) { return url.rfind("https://", 0) == 0 || url.rfind("http://", 0) == 0; }

}  // namespace

void LinkPreviewBrowserCreated(CefRefPtr<CefBrowser> browser, CefRefPtr<CefDictionaryValue> extra_info) {
  if (!browser || !extra_info || extra_info->GetType(kLinkPreviewModeKey) != VTYPE_STRING) return;
  Modes()[browser->GetIdentifier()] = extra_info->GetString(kLinkPreviewModeKey).ToString();
}

void LinkPreviewBrowserDestroyed(CefRefPtr<CefBrowser> browser) {
  if (browser) Modes().erase(browser->GetIdentifier());
}

void InstallLinkPreviewWatch(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame,
                             CefRefPtr<CefV8Context> context) {
  if (!browser || !frame || !context || !frame->IsMain() || !IsWebUrl(frame->GetURL().ToString())) return;
  // Tabs only (they carry the mode): not the sidebar, popups or the preview itself.
  if (!Modes().contains(browser->GetIdentifier())) return;
  CefRefPtr<CefV8Context> main_world = frame->GetV8Context();
  if (!main_world || !main_world->IsSame(context)) return;
  std::string script = kWatchScript;
  const std::string marker = "LONG_PRESS_MS";
  script.replace(script.find(marker), marker.size(), std::to_string(kLinkPreviewLongPressMs));
  CefRefPtr<CefV8Value> install;
  CefRefPtr<CefV8Exception> exception;
  if (!context->Eval(script, CefString(), 0, install, exception) || !install || !install->IsFunction()) return;
  CefRefPtr<Native> native = new Native(browser->GetIdentifier(), frame);
  CefRefPtr<CefV8Value> report = CefV8Value::CreateFunction("report", native);
  CefRefPtr<CefV8Value> mode = CefV8Value::CreateFunction("mode", native);
  install->ExecuteFunctionWithContext(context, nullptr, {report, mode});
  const std::string id = frame->GetIdentifier().ToString();
  auto& watches = Watches();
  if (auto it = watches.find(id); it != watches.end()) it->second.second->Detach();
  watches[id] = {context, native};
}

void ReleaseLinkPreviewWatch(CefRefPtr<CefFrame> frame, CefRefPtr<CefV8Context> context) {
  if (!frame) return;
  auto& watches = Watches();
  auto it = watches.find(frame->GetIdentifier().ToString());
  if (it == watches.end() || !it->second.first || !it->second.first->IsSame(context)) return;
  it->second.second->Detach();
  watches.erase(it);
}

bool HandleLinkPreviewMessage(CefRefPtr<CefBrowser> browser, CefRefPtr<CefProcessMessage> message) {
  if (!browser || !message || message->GetName() != kLinkPreviewModeMessage) return false;
  CefRefPtr<CefListValue> args = message->GetArgumentList();
  if (args && args->GetType(0) == VTYPE_STRING) Modes()[browser->GetIdentifier()] = args->GetString(0).ToString();
  return true;
}

}  // namespace veyra
