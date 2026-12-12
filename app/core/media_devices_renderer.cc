#include "app/core/media_devices_renderer.h"

#include <map>
#include <string>

namespace veyra {
namespace {

// Runs in the page's main world when its context is created (before page
// scripts). Returns [call(receiver, args), install(fn)], or null where there
// is nothing to guard (insecure contexts have no MediaDevices). call() runs the
// original (so a wrong receiver gives the original's rejected promise and
// message) and filters what it resolves to. Everything the filter uses is captured here,
// so a page that later replaces Object.create or Array methods cannot change
// what it does. The filter keeps the first device of each kind and gives it
// Chrome's no-permission face: empty deviceId, label and groupId (own,
// non-enumerable properties over the prototype's getters, like the real
// objects' Object.keys() == []), toJSON() to match, and getCapabilities()
// answering {} as Chrome does without permission.
constexpr char kGuardScript[] = R"JS((() => {
  const MD = self.MediaDevices, MDI = self.MediaDeviceInfo;
  if (typeof MD !== 'function' || typeof MDI !== 'function') return null;
  const O = Object;
  const desc = O.getOwnPropertyDescriptor(MD.prototype, 'enumerateDevices');
  const kindDesc = O.getOwnPropertyDescriptor(MDI.prototype, 'kind');
  if (!desc || typeof desc.value !== 'function' || !desc.configurable || !kindDesc || !kindDesc.get) return null;
  const create = O.create, define = O.defineProperty, protoOf = O.getPrototypeOf;
  const apply = Reflect.apply, isArray = Array.isArray, kindGet = kindDesc.get;
  const hidden = (o, k, v) => define(o, k, { value: v, writable: false, enumerable: false, configurable: true });
  const face = (proto, kind) => {
    const d = create(proto);
    hidden(d, 'deviceId', '');
    hidden(d, 'kind', kind);
    hidden(d, 'label', '');
    hidden(d, 'groupId', '');
    hidden(d, 'toJSON', { toJSON() { return { deviceId: '', kind, label: '', groupId: '' }; } }.toJSON);
    if ('getCapabilities' in proto) hidden(d, 'getCapabilities', { getCapabilities() { return {}; } }.getCapabilities);
    return d;
  };
  const filter = (list) => {
    const out = [];
    if (!isArray(list)) return out;
    const kinds = [];
    for (let i = 0; i < list.length; i++) {
      let kind;
      try { kind = apply(kindGet, list[i], []); } catch (e) { continue; }
      let seen = false;
      for (let j = 0; j < kinds.length; j++) if (kinds[j] === kind) seen = true;
      if (seen) continue;
      kinds[kinds.length] = kind;
      out[out.length] = face(protoOf(list[i]), kind);
    }
    return out;
  };
  const install = (fn) => {
    define(MD.prototype, 'enumerateDevices',
           { value: fn, writable: desc.writable, enumerable: desc.enumerable, configurable: true });
    return true;
  };
  const original = desc.value, then = Promise.prototype.then;
  const call = (receiver, args) => apply(then, apply(original, receiver, args), [filter]);
  return [call, install];
})())JS";

bool IsWebFrameUrl(const std::string& url) {
  return url.rfind("http://", 0) == 0 || url.rfind("https://", 0) == 0 || url == "about:blank" ||
         url == "about:srcdoc";
}

// One document's guard; its native function is the page's enumerateDevices.
class MediaDevicesGuard : public CefV8Handler {
 public:
  explicit MediaDevicesGuard(CefRefPtr<CefV8Context> context) : context_(context) {}

  // From OnLoadStart no context is entered; CEF's value calls (array reads,
  // CreateFunction) need one.
  bool Install() {
    if (!context_->Enter()) return false;
    const bool ok = InstallInContext();
    context_->Exit();
    return ok;
  }

  bool InstallInContext() {
    CefRefPtr<CefV8Value> list;
    CefRefPtr<CefV8Exception> exception;
    if (!context_->Eval(kGuardScript, CefString(), 0, list, exception) || !list || !list->IsArray() ||
        list->GetArrayLength() != 2) {
      return false;
    }
    call_ = list->GetValue(0);
    CefRefPtr<CefV8Value> install = list->GetValue(1);
    if (!call_ || !call_->IsFunction() || !install || !install->IsFunction()) return false;
    call_->SetRethrowException(true);  // The page gets the original exception object.
    CefRefPtr<CefV8Value> fn = CefV8Value::CreateFunction("enumerateDevices", this);
    CefRefPtr<CefV8Value> ok = fn ? install->ExecuteFunctionWithContext(context_, nullptr, {fn}) : nullptr;
    return ok && ok->IsBool() && ok->GetBoolValue();
  }

  bool IsFor(CefRefPtr<CefV8Context> context) const { return context_ && context_->IsSame(context); }

  // The document goes away: drop the references (the page's function keeps
  // this object; this breaks the cycle).
  void Detach() {
    call_ = nullptr;
    context_ = nullptr;
  }

  bool Execute(const CefString& name, CefRefPtr<CefV8Value> object, const CefV8ValueList& arguments,
               CefRefPtr<CefV8Value>& retval, CefString& exception) override {
    // Never the unfiltered answer: without the guard's function the call fails.
    if (!context_ || !call_) {
      exception = "Illegal invocation";
      return true;
    }
    CefRefPtr<CefV8Value> args = CefV8Value::CreateArray(static_cast<int>(arguments.size()));
    for (size_t i = 0; args && i < arguments.size(); ++i) args->SetValue(static_cast<int>(i), arguments[i]);
    CefRefPtr<CefV8Value> receiver = object ? object : CefV8Value::CreateUndefined();
    CefRefPtr<CefV8Value> result =
        args ? call_->ExecuteFunctionWithContext(context_, nullptr, {receiver, args}) : nullptr;
    if (!result) {  // Thrown (and rethrown to the page), or not run at all.
      if (call_->HasException()) {
        exception = call_->GetException()->GetMessage();
        call_->ClearException();
      }
      return true;
    }
    retval = result;
    return true;
  }

 private:
  CefRefPtr<CefV8Context> context_;
  CefRefPtr<CefV8Value> call_;  // The script's call(receiver, args).
  IMPLEMENT_REFCOUNTING(MediaDevicesGuard);
};

// The guards of this renderer process, by frame identifier.
std::map<std::string, CefRefPtr<MediaDevicesGuard>>& Guards() {
  static std::map<std::string, CefRefPtr<MediaDevicesGuard>> guards;
  return guards;
}

}  // namespace

void InstallMediaDevicesGuard(CefRefPtr<CefFrame> frame, CefRefPtr<CefV8Context> context) {
  if (!frame || !context || !IsWebFrameUrl(frame->GetURL().ToString())) return;
  // Only the page's main world (not isolated worlds of DevTools or Chromium).
  CefRefPtr<CefV8Context> main_world = frame->GetV8Context();
  if (!main_world || !main_world->IsSame(context)) return;
  const std::string id = frame->GetIdentifier().ToString();
  auto& guards = Guards();
  if (auto it = guards.find(id); it != guards.end()) {
    if (it->second->IsFor(context)) return;  // Already guarded.
    it->second->Detach();  // The frame's previous document.
    guards.erase(it);
  }
  CefRefPtr<MediaDevicesGuard> guard = new MediaDevicesGuard(context);
  if (guard->Install()) {
    guards[id] = guard;
  } else {
    guard->Detach();
  }
}

void GuardMediaDevicesOnLoadStart(CefRefPtr<CefFrame> frame) {
  if (!frame || !IsWebFrameUrl(frame->GetURL().ToString())) return;
  // Returns the document's context, or creates it now (with its secure-context
  // interfaces), before the document's first script.
  CefRefPtr<CefV8Context> context = frame->GetV8Context();
  if (context && context->IsValid()) InstallMediaDevicesGuard(frame, context);
}

void ReleaseMediaDevicesGuard(CefRefPtr<CefFrame> frame, CefRefPtr<CefV8Context> context) {
  if (!frame) return;
  auto& guards = Guards();
  auto it = guards.find(frame->GetIdentifier().ToString());
  if (it == guards.end() || !it->second->IsFor(context)) return;
  it->second->Detach();
  guards.erase(it);
}

}  // namespace veyra
