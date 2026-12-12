#include "app/core/media_devices_renderer.h"

#include <map>
#include <string>

namespace veyra {
namespace {

// Runs in the page's main world when its context is created (before page
// scripts). Returns [original enumerateDevices, Promise.prototype.then, the
// filter, install(fn)], or null where there is nothing to guard (insecure
// contexts have no MediaDevices). Everything the filter uses is captured here,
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
  return [desc.value, Promise.prototype.then, filter, install];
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
        list->GetArrayLength() != 4) {
      return false;
    }
    original_ = list->GetValue(0);
    then_ = list->GetValue(1);
    filter_ = list->GetValue(2);
    CefRefPtr<CefV8Value> install = list->GetValue(3);
    if (!original_ || !original_->IsFunction() || !then_ || !then_->IsFunction() || !filter_ ||
        !filter_->IsFunction() || !install || !install->IsFunction()) {
      return false;
    }
    CefRefPtr<CefV8Value> fn = CefV8Value::CreateFunction("enumerateDevices", this);
    CefRefPtr<CefV8Value> ok = fn ? install->ExecuteFunctionWithContext(context_, nullptr, {fn}) : nullptr;
    return ok && ok->IsBool() && ok->GetBoolValue();
  }

  bool IsFor(CefRefPtr<CefV8Context> context) const { return context_ && context_->IsSame(context); }

  // The document goes away: drop the references (the page's function keeps
  // this object; this breaks the cycle).
  void Detach() {
    original_ = then_ = filter_ = nullptr;
    context_ = nullptr;
  }

  bool Execute(const CefString& name, CefRefPtr<CefV8Value> object, const CefV8ValueList& arguments,
               CefRefPtr<CefV8Value>& retval, CefString& exception) override {
    if (!context_ || !original_) {
      exception = "Illegal invocation";
      return true;
    }
    // The original checks its receiver (a TypeError for anything but a
    // MediaDevices) and answers with a promise.
    CefRefPtr<CefV8Value> promise = original_->ExecuteFunctionWithContext(context_, object, arguments);
    if (!promise) {
      CefRefPtr<CefV8Exception> e = original_->GetException();
      exception = e ? e->GetMessage() : CefString("Illegal invocation");
      original_->ClearException();
      return true;
    }
    CefRefPtr<CefV8Value> filtered = then_->ExecuteFunctionWithContext(context_, promise, {filter_});
    retval = filtered ? filtered : promise;
    return true;
  }

 private:
  CefRefPtr<CefV8Context> context_;
  CefRefPtr<CefV8Value> original_;
  CefRefPtr<CefV8Value> then_;
  CefRefPtr<CefV8Value> filter_;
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
