#include "app/features/wheel/core/wheel_hit_test.h"

#include <cmath>
#include <cstdio>

#include "app/services/update/json.h"

namespace veyra::wheel {
namespace {

constexpr size_t kMaxUrl = 8192;
constexpr size_t kMaxText = 5000;

// The page's own functions may be replaced by the page: that only changes the ring it gets, as a page can change
// what its right click shows. Everything is bounded and stringified here, then checked again by ParseHitTest.
constexpr char kScriptBody[] = R"JS(, r = {};
  try {
    let e = document.elementFromPoint(X, Y);
    for (let i = 0; e && e.shadowRoot && i < 16; i++) {
      const inner = e.shadowRoot.elementFromPoint(X, Y);
      if (!inner || inner === e) break;
      e = inner;
    }
    const up = (n, f) => { for (let i = 0; n && i < 64; i++, n = n.parentNode || n.host) if (n.nodeType === 1 && f(n)) return n; return null; };
    const tag = (n) => String(n.tagName || '').toUpperCase();
    const ed = up(e, (n) => n.isContentEditable || tag(n) === 'TEXTAREA' || tag(n) === 'SELECT' ||
      (tag(n) === 'INPUT' && !/^(button|submit|reset|checkbox|radio|image|range|color|file|hidden)$/i.test(n.type || '')));
    if (ed) r.editable = true;
    const a = up(e, (n) => (tag(n) === 'A' || tag(n) === 'AREA') && n.href);
    if (a) { r.link = String(a.href).slice(0, 8192); r.text = String(a.innerText || a.textContent || '').trim().slice(0, 300); }
    const img = up(e, (n) => tag(n) === 'IMG');
    const vid = img ? null : up(e, (n) => tag(n) === 'VIDEO');
    if (img) { r.media = 'image'; r.src = String(img.currentSrc || img.src || '').slice(0, 8192); r.pixels = !!(img.complete && img.naturalWidth > 0); }
    else if (vid) { r.media = 'video'; r.src = String(vid.currentSrc || vid.src || '').slice(0, 8192); r.error = !!vid.error; }
    const s = getSelection();
    if (s && !s.isCollapsed && s.rangeCount) {
      let on = false;
      for (let i = 0; i < s.rangeCount && !on; i++) for (const q of s.getRangeAt(i).getClientRects()) {
        if (X >= q.left && X <= q.right && Y >= q.top && Y <= q.bottom) { on = true; break; }
      }
      if (on) r.selection = String(s).slice(0, 5000);
    }
  } catch (err) {}
  return JSON.stringify(r);
})())JS";

std::string Str(const update::json::Value& o, std::string_view key, size_t max) {
  const update::json::Value* v = o.Find(key);
  if (!v || !v->is_string() || v->string.size() > max) return std::string();
  return v->string;
}
bool Bool(const update::json::Value& o, std::string_view key) {
  const update::json::Value* v = o.Find(key);
  return v && v->is_bool() && v->boolean;
}

std::string Number(double v) {
  if (!std::isfinite(v)) v = 0;
  char buf[48];
  std::snprintf(buf, sizeof(buf), "%.2f", v);
  return buf;
}

}  // namespace

std::string HitTestScript(double x, double y) {
  return "(() => {\n  const X = " + Number(x) + ", Y = " + Number(y) + kScriptBody;
}

bool ParseHitTest(std::string_view json, HitTest* out) {
  *out = HitTest();
  if (json.size() > 2 * (kMaxUrl + kMaxText) + 4096) return false;
  std::optional<update::json::Value> v = update::json::Parse(json);
  if (!v || !v->is_object()) return false;
  out->editable = Bool(*v, "editable");
  out->link = Str(*v, "link", kMaxUrl);
  if (!out->link.empty()) out->link_text = Str(*v, "text", 300 * 4);
  const std::string media = Str(*v, "media", 16);
  out->image = media == "image";
  out->video = media == "video";
  if (out->image || out->video) out->src = Str(*v, "src", kMaxUrl);
  out->image_pixels = out->image && Bool(*v, "pixels");
  out->media_error = out->video && Bool(*v, "error");
  out->selection = Str(*v, "selection", kMaxText * 4);
  return true;
}

}  // namespace veyra::wheel
