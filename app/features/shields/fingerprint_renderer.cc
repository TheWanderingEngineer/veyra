#include "app/features/shields/fingerprint_renderer.h"

#include <cstdint>
#include <cstring>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "app/features/shields/core/fingerprint.h"
#include "app/features/shields/shields_renderer.h"
#include "include/base/cef_logging.h"
#include "veyra_build_config.h"

namespace veyra {
namespace {

// Runs in the page's main world at commit, before any page script, with
// native(kind, ...) (Helper below) as its argument. Captures every built-in
// it uses, then returns one entry per function it replaces:
//   [name, length, impl(receiver, args), install(nativeFunction)]
// impl does the work (the original call + the noise); install puts the native
// function the page will see in place of the original (same name, length and
// property flags). Nothing here is reachable from the page.
constexpr char kScript[] = R"JS((native) => {
  'use strict';
  const g = self, O = Object, apply = Reflect.apply, gopd = O.getOwnPropertyDescriptor, define = O.defineProperty;
  const isView = ArrayBuffer.isView, U8 = Uint8Array, then = Promise.prototype.then;
  const TA = O.getPrototypeOf(U8.prototype);
  const taBuffer = gopd(TA, 'buffer').get, taOffset = gopd(TA, 'byteOffset').get, taLength = gopd(TA, 'byteLength').get;
  const taTag = gopd(TA, Symbol.toStringTag).get, taSet = TA.set;
  const WS = WeakSet, wsHas = WS.prototype.has, wsAdd = WS.prototype.add;
  const out = [];
  const add = (name, length, impl, install) => { out[out.length] = [name, length, impl, install]; };
  const lengthOf = (f) => { const d = gopd(f, 'length'); return d && typeof d.value === 'number' ? d.value : 0; };
  const method = (C, key, impl) => {
    const proto = typeof C === 'function' ? C.prototype : null;
    const d = proto ? gopd(proto, key) : undefined;
    if (!d || typeof d.value !== 'function' || !d.configurable) return null;
    const orig = d.value, length = lengthOf(orig);
    add(key, length, (r, a) => impl(r, a, orig), (fn) => {
      define(fn, 'length', { value: length, writable: false, enumerable: false, configurable: true });
      define(proto, key, { value: fn, writable: d.writable, enumerable: d.enumerable, configurable: true });
    });
    return orig;
  };
  const getter = (C, key, impl) => {
    const proto = typeof C === 'function' ? C.prototype : null;
    const d = proto ? gopd(proto, key) : undefined;
    if (!d || typeof d.get !== 'function' || !d.configurable) return;
    const orig = d.get;
    add('get ' + key, 0, (r) => impl(r, orig), (fn) => {
      define(fn, 'length', { value: 0, writable: false, enumerable: false, configurable: true });
      define(proto, key, { get: fn, set: d.set, enumerable: d.enumerable, configurable: true });
    });
  };
  // Noise in place in the bytes [start, start + count) of a typed array (all of it by default).
  const noise = (kind, view, start, count) => {
    if (!isView(view)) return;
    const tag = apply(taTag, view, []);
    if (kind === 'f32' ? tag !== 'Float32Array' : tag !== 'Uint8Array' && tag !== 'Uint8ClampedArray') return;
    const length = apply(taLength, view, []);
    const from = start > 0 ? (start < length ? start : length) : 0;
    let n = length - from;
    if (count >= 0 && count < n) n = count;
    if (n <= 0) return;
    const buffer = apply(taBuffer, view, []), offset = apply(taOffset, view, []) + from;
    if (native(kind, buffer, offset, n)) return;
    // Not a plain ArrayBuffer (a SharedArrayBuffer): through a copy.
    const part = new U8(buffer, offset, n), copy = new U8(n);
    apply(taSet, copy, [part]);
    if (native(kind, apply(taBuffer, copy, []), 0, n)) apply(taSet, part, [copy]);
  };

  // ---- canvas
  const ID = g.ImageData, dataGet = typeof ID === 'function' ? gopd(ID.prototype, 'data') : undefined;
  const noiseImage = (img) => { if (dataGet && dataGet.get) noise('px', apply(dataGet.get, img, [])); };
  const readImage = (r, a, orig) => {
    const img = apply(orig, r, a);
    try { noiseImage(img); } catch (e) {}
    return img;
  };
  const dims = (r, w, h) => { try { return [apply(w.get, r, []), apply(h.get, r, [])]; } catch (e) { return null; } };
  const opts = O.create(null);
  opts.willReadFrequently = true;
  const MAX_PIXELS = 4096 * 4096;
  // A w x h copy of |src| (made by make()) with the noise in its pixels; null where that fails (an empty or
  // very large canvas, a tainted one): the original then gives the page its answer or its error.
  const copier = (make, getContext, cp) => {
    const draw = cp.drawImage, read = cp.getImageData, write = cp.putImageData;
    return (src, size) => {
      if (!size || !(size[0] > 0 && size[1] > 0) || size[0] * size[1] > MAX_PIXELS) return null;
      try {
        const c = make(size[0], size[1]);
        const ctx = apply(getContext, c, ['2d', opts]);
        apply(draw, ctx, [src, 0, 0]);
        const img = apply(read, ctx, [0, 0, size[0], size[1]]);
        noiseImage(img);
        apply(write, ctx, [img, 0, 0]);
        return c;
      } catch (e) {
        return null;
      }
    };
  };
  const HCE = g.HTMLCanvasElement, C2D = g.CanvasRenderingContext2D, doc = g.document;
  if (typeof HCE === 'function' && typeof C2D === 'function' && doc) {
    const P = HCE.prototype, w = gopd(P, 'width'), h = gopd(P, 'height');
    const create = g.Document.prototype.createElement;
    const copy = copier((x, y) => {
      const c = apply(create, doc, ['canvas']);
      apply(w.set, c, [x]);
      apply(h.set, c, [y]);
      return c;
    }, P.getContext, C2D.prototype);
    const encode = (r, a, orig) => apply(orig, copy(r, dims(r, w, h)) || r, a);
    method(HCE, 'toDataURL', encode);
    method(HCE, 'toBlob', encode);
    method(C2D, 'getImageData', readImage);
  }
  const OC = g.OffscreenCanvas, OC2D = g.OffscreenCanvasRenderingContext2D;
  if (typeof OC === 'function' && typeof OC2D === 'function') {
    const P = OC.prototype, w = gopd(P, 'width'), h = gopd(P, 'height');
    const copy = copier((x, y) => new OC(x, y), P.getContext, OC2D.prototype);
    method(OC, 'convertToBlob', (r, a, orig) => {
      const c = copy(r, dims(r, w, h));
      const p = apply(orig, r, a);  // The original's checks and errors.
      return c ? apply(then, p, [() => apply(orig, c, a)]) : p;
    });
    method(OC2D, 'getImageData', readImage);
  }

  // ---- WebGL
  const GL = [g.WebGLRenderingContext, g.WebGL2RenderingContext];
  for (let i = 0; i < GL.length; i++) {
    method(GL[i], 'readPixels', (r, a, orig) => {
      const res = apply(orig, r, a);
      try {
        const n = a.length, x = a[2], y = a[3];
        if (n >= 7 && a[4] === 0x1908 && a[5] === 0x1401 && isView(a[6]) && typeof x === 'number' &&
            typeof y === 'number' && x > 0 && y > 0) {
          noise('px', a[6], n > 7 && typeof a[7] === 'number' && a[7] > 0 ? a[7] : 0, x * y * 4);
        }
      } catch (e) {}
      return res;
    });
    method(GL[i], 'getParameter', (r, a, orig) => {
      const v = apply(orig, r, a);
      if (typeof v === 'string' && (a[0] === 0x9245 || a[0] === 0x9246)) {
        const s = native('gl', a[0], v);
        if (typeof s === 'string') return s;
      }
      return v;
    });
  }

  // ---- audio
  const AB = g.AudioBuffer;
  if (typeof AB === 'function') {
    const seen = new WS();
    const once = (arr) => {
      if (!isView(arr) || apply(wsHas, seen, [arr])) return;
      apply(wsAdd, seen, [arr]);
      noise('f32', arr);
    };
    const channel = method(AB, 'getChannelData', (r, a, orig) => {
      const arr = apply(orig, r, a);
      try { once(arr); } catch (e) {}
      return arr;
    });
    if (channel) {
      method(AB, 'copyFromChannel', (r, a, orig) => {
        try { if (typeof a[1] === 'number') once(apply(channel, r, [a[1]])); } catch (e) {}
        return apply(orig, r, a);
      });
    }
  }
  const analyser = (key, kind) => method(g.AnalyserNode, key, (r, a, orig) => {
    const res = apply(orig, r, a);
    try { noise(kind, a[0]); } catch (e) {}
    return res;
  });
  analyser('getFloatFrequencyData', 'f32');
  analyser('getFloatTimeDomainData', 'f32');
  analyser('getByteFrequencyData', 'u8');
  analyser('getByteTimeDomainData', 'u8');

  // ---- navigator, battery
  getter(g.Navigator, 'hardwareConcurrency', (r, orig) => {
    const v = apply(orig, r, []);
    return typeof v === 'number' ? native('hc', v) : v;
  });
  getter(g.Navigator, 'deviceMemory', (r, orig) => {
    const v = apply(orig, r, []);
    return typeof v === 'number' ? native('dm', v) : v;
  });
  const BM = g.BatteryManager;
  getter(BM, 'charging', (r, orig) => (apply(orig, r, []), true));
  getter(BM, 'chargingTime', (r, orig) => (apply(orig, r, []), 0));
  getter(BM, 'dischargingTime', (r, orig) => (apply(orig, r, []), 1 / 0));
  getter(BM, 'level', (r, orig) => (apply(orig, r, []), 1));
  return out;
})JS";

bool IsProtectedUrl(const std::string& url) {
  for (const char* prefix : {"http://", "https://", "about:blank", "about:srcdoc", "data:", "blob:", "file:"}) {
    if (url.rfind(prefix, 0) == 0) return true;
  }
  return false;
}

double NumberOf(const CefRefPtr<CefV8Value>& v) {
  if (!v) return -1;
  if (v->IsInt()) return v->GetIntValue();
  if (v->IsUInt()) return v->GetUIntValue();
  if (v->IsDouble()) return v->GetDoubleValue();
  return -1;
}

// native(kind, ...): the noise on bytes the page reads (core/fingerprint.h)
// and the replaced values. Only the script above can call it.
class Helper : public CefV8Handler {
 public:
  explicit Helper(uint64_t seed) : seed_(seed) {}

  bool Execute(const CefString& name, CefRefPtr<CefV8Value> object, const CefV8ValueList& args,
               CefRefPtr<CefV8Value>& retval, CefString& exception) override {
    if (args.empty() || !args[0] || !args[0]->IsString()) return true;
    const std::string kind = args[0]->GetStringValue().ToString();
    if (kind == "px" || kind == "f32" || kind == "u8") {
      retval = CefV8Value::CreateBool(args.size() >= 4 && Bytes(kind, args[1], NumberOf(args[2]), NumberOf(args[3])));
    } else if (kind == "gl" && args.size() >= 3 && args[2] && args[2]->IsString()) {
      const std::string value = args[2]->GetStringValue().ToString();
      retval = CefV8Value::CreateString(NumberOf(args[1]) == 0x9245 ? fingerprint::GeneralizeWebGlVendor(value)
                                                                    : fingerprint::GeneralizeWebGlRenderer(value));
    } else if (kind == "hc" && args.size() >= 2) {
      const double real = NumberOf(args[1]);
      retval = CefV8Value::CreateInt(
          fingerprint::FarbledHardwareConcurrency(real >= 0 && real < 4096 ? static_cast<int>(real) : 0, seed_));
    } else if (kind == "dm" && args.size() >= 2) {
      retval = CefV8Value::CreateDouble(fingerprint::FarbledDeviceMemory(NumberOf(args[1]), seed_));
    }
    return true;
  }

 private:
  bool Bytes(const std::string& kind, const CefRefPtr<CefV8Value>& buffer, double offset, double length) {
    if (!buffer || !buffer->IsArrayBuffer() || offset < 0 || length <= 0) return false;
    const size_t total = buffer->GetArrayBufferByteLength();
    uint8_t* data = static_cast<uint8_t*>(buffer->GetArrayBufferData());
    if (!data || offset + length > static_cast<double>(total)) return false;
    uint8_t* p = data + static_cast<size_t>(offset);
    const size_t n = static_cast<size_t>(length);
    if (kind == "px") {
      fingerprint::FarblePixels(p, n, seed_);
    } else if (kind == "u8") {
      fingerprint::FarbleBytes(p, n, seed_ ^ 0xb17eull);
    } else {
      if (reinterpret_cast<uintptr_t>(p) % alignof(float) != 0) return false;
      fingerprint::FarbleFloats(reinterpret_cast<float*>(p), n / sizeof(float), seed_ ^ 0xa0d10ull);
    }
    return true;
  }

  const uint64_t seed_;
  IMPLEMENT_REFCOUNTING(Helper);
};

// One replaced function of one document: runs the script's impl with the
// receiver and the arguments. Exceptions of the original (TypeError,
// SecurityError...) reach the caller as they are (re-thrown).
class Wrapper : public CefV8Handler {
 public:
  Wrapper(CefRefPtr<CefV8Context> context, CefRefPtr<CefV8Value> impl) : context_(context), impl_(impl) {
    impl_->SetRethrowExceptions(true);
  }

  // The document goes away: drop the references (the page's function keeps
  // this object; this breaks the cycle).
  void Detach() {
    impl_ = nullptr;
    context_ = nullptr;
  }

  bool Execute(const CefString& name, CefRefPtr<CefV8Value> object, const CefV8ValueList& arguments,
               CefRefPtr<CefV8Value>& retval, CefString& exception) override {
    if (!context_ || !impl_) {
      exception = "Illegal invocation";
      return true;
    }
    CefRefPtr<CefV8Value> args = CefV8Value::CreateArray(static_cast<int>(arguments.size()));
    if (!args) return true;
    for (size_t i = 0; i < arguments.size(); ++i) args->SetValue(static_cast<int>(i), arguments[i]);
    CefRefPtr<CefV8Value> receiver = object ? object : CefV8Value::CreateUndefined();
    CefRefPtr<CefV8Value> result = impl_->ExecuteFunctionWithContext(context_, nullptr, {receiver, args});
    if (result) retval = result;
    return true;
  }

 private:
  CefRefPtr<CefV8Context> context_;
  CefRefPtr<CefV8Value> impl_;
  IMPLEMENT_REFCOUNTING(Wrapper);
};

struct Guard {
  CefRefPtr<CefV8Context> context;
  std::vector<CefRefPtr<Wrapper>> wrappers;

  void Detach() {
    for (const CefRefPtr<Wrapper>& w : wrappers) w->Detach();
    wrappers.clear();
    context = nullptr;
  }
};

// The guards of this renderer process, by frame identifier.
std::map<std::string, Guard>& Guards() {
  static std::map<std::string, Guard> guards;
  return guards;
}

// In an entered |context|: installs the replaced functions; how many.
size_t Install(CefRefPtr<CefV8Context> context, uint64_t seed, Guard* guard) {
  CefRefPtr<CefV8Value> factory;
  CefRefPtr<CefV8Exception> exception;
  if (!context->Eval(kScript, CefString(), 0, factory, exception) || !factory || !factory->IsFunction()) {
#if VEYRA_TEST_HOOKS
    LOG(WARNING) << "FPTEST script failed: " << (exception ? exception->GetMessage().ToString() : "?");
#endif
    return 0;
  }
  CefRefPtr<CefV8Value> helper = CefV8Value::CreateFunction("farble", new Helper(seed));
  CefRefPtr<CefV8Value> list = helper ? factory->ExecuteFunctionWithContext(context, nullptr, {helper}) : nullptr;
  if (!list || !list->IsArray()) {
#if VEYRA_TEST_HOOKS
    LOG(WARNING) << "FPTEST factory failed";
#endif
    return 0;
  }
  size_t installed = 0;
  const int n = list->GetArrayLength();
  for (int i = 0; i < n; ++i) {
    CefRefPtr<CefV8Value> entry = list->GetValue(i);
    if (!entry || !entry->IsArray() || entry->GetArrayLength() != 4) continue;
    CefRefPtr<CefV8Value> name = entry->GetValue(0), impl = entry->GetValue(2), install = entry->GetValue(3);
    if (!name || !name->IsString() || !impl || !impl->IsFunction() || !install || !install->IsFunction()) continue;
    CefRefPtr<Wrapper> wrapper = new Wrapper(context, impl);
    CefRefPtr<CefV8Value> fn = CefV8Value::CreateFunction(name->GetStringValue(), wrapper);
    CefRefPtr<CefV8Value> ok = fn ? install->ExecuteFunctionWithContext(context, nullptr, {fn}) : nullptr;
    if (!ok) {  // Threw: the original stays.
#if VEYRA_TEST_HOOKS
      LOG(WARNING) << "FPTEST install failed: " << name->GetStringValue().ToString();
#endif
      wrapper->Detach();
      continue;
    }
    guard->wrappers.push_back(wrapper);
    ++installed;
  }
  return installed;
}

}  // namespace

void FingerprintOnLoadStart(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame) {
  if (!browser || !frame || !IsProtectedUrl(frame->GetURL().ToString())) return;
  // The document's main-world context, created now if needed (with its
  // secure-context interfaces), before the document's first script.
  CefRefPtr<CefV8Context> context = frame->GetV8Context();
  if (!context || !context->IsValid()) return;
  const std::string id = frame->GetIdentifier().ToString();
  auto& guards = Guards();
  if (auto it = guards.find(id); it != guards.end()) {
    // The same window again (an initial about:blank replaced by a same-origin
    // document keeps its window): already protected.
    if (it->second.context && it->second.context->IsSame(context)) return;
    it->second.Detach();
    guards.erase(it);
  }
  if (!context->Enter()) return;
  std::string key_hex;
  const std::string top = ShieldsTopUrl(frame, context);
  std::optional<fingerprint::SessionKey> key;
  if (ShieldsFingerprintKey(browser->GetIdentifier(), top, &key_hex)) key = fingerprint::KeyFromHex(key_hex);
  if (key) {
    Guard guard;
    guard.context = context;
    const uint64_t seed = fingerprint::SiteSeed(*key, fingerprint::SiteForUrl(top));
    if (Install(context, seed, &guard) > 0) {
      guards[id] = std::move(guard);
    } else {
      guard.Detach();
    }
  }
  context->Exit();
}

void ReleaseFingerprintGuard(CefRefPtr<CefFrame> frame, CefRefPtr<CefV8Context> context) {
  if (!frame) return;
  auto& guards = Guards();
  auto it = guards.find(frame->GetIdentifier().ToString());
  if (it == guards.end() || !it->second.context || !it->second.context->IsSame(context)) return;
  it->second.Detach();
  guards.erase(it);
}

}  // namespace veyra
