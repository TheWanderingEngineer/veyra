#include "app/core/page_canvas.h"

#include <cctype>
#include <string>

namespace veyra {
namespace {

// Kept small and self-contained: no globals, nothing the page can call.
constexpr char kScript[] = R"JS((() => {
  const doc = document;
  if (!('adoptedStyleSheets' in doc)) return;
  const dark = matchMedia('(prefers-color-scheme: dark)');
  let sheet;
  try {
    sheet = new CSSStyleSheet();
    sheet.replaceSync('@layer veyra-canvas{:root{background-color:Canvas}}');
  } catch (e) {
    return;
  }
  sheet.disabled = true;
  const bare = (el) => {
    const s = getComputedStyle(el);
    return s.backgroundImage === 'none' &&
        (s.backgroundColor === 'rgba(0, 0, 0, 0)' || s.backgroundColor === 'transparent');
  };
  let queued = false;
  let watchedBody = null;
  const attrFilter = { attributes: true, attributeFilter: ['class', 'style', 'bgcolor'] };
  const update = () => {
    queued = false;
    const root = doc.documentElement;
    const body = doc.body;
    if (!root || !body) return;
    if (!doc.adoptedStyleSheets.includes(sheet)) {
      doc.adoptedStyleSheets = [...doc.adoptedStyleSheets, sheet];
    }
    // Measure the page's own colors, without this rule.
    sheet.disabled = true;
    sheet.disabled = !(dark.matches && bare(root) && bare(body));
    if (body !== watchedBody) {
      watchedBody = body;
      attrs.observe(body, attrFilter);
    }
  };
  const schedule = () => {
    if (queued) return;
    queued = true;
    Promise.resolve().then(update);
  };
  const attrs = new MutationObserver(schedule);
  // New style sheets (<style>, <link>) and a new <body>.
  const isStyleOrBody = (n) => n.nodeName === 'STYLE' || n.nodeName === 'LINK' ||
      n.nodeName === 'BODY' || n.nodeName === 'HEAD';
  const nodes = new MutationObserver((records) => {
    for (const r of records) {
      for (const n of r.addedNodes) {
        if (isStyleOrBody(n)) {
          if (n.nodeName === 'HEAD') nodes.observe(n, { childList: true });
          schedule();
          return;
        }
      }
      for (const n of r.removedNodes) {
        if (isStyleOrBody(n)) { schedule(); return; }
      }
    }
  });
  // The script runs when the page's script context is created, usually
  // before the parser has made <html>: start watching once it exists.
  const start = () => {
    const root = doc.documentElement;
    if (!root) return false;
    attrs.observe(root, attrFilter);
    nodes.observe(root, { childList: true });
    if (doc.head) nodes.observe(doc.head, { childList: true });
    schedule();
    return true;
  };
  if (!start()) {
    const waitRoot = new MutationObserver(() => { if (start()) waitRoot.disconnect(); });
    waitRoot.observe(doc, { childList: true });
  }
  doc.addEventListener('load', (e) => { if (e.target && e.target.nodeName === 'LINK') schedule(); }, true);
  doc.addEventListener('DOMContentLoaded', schedule);
  addEventListener('load', schedule);
  dark.addEventListener('change', schedule);
})();)JS";

}  // namespace

bool WantsCanvasFallback(std::string_view url) {
  const size_t colon = url.find(':');
  if (colon == std::string_view::npos) return false;
  std::string scheme(url.substr(0, colon));
  for (char& c : scheme) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return scheme == "http" || scheme == "https" || scheme == "file" || scheme == "data" ||
         scheme == "chrome-extension";
}

const char* CanvasFallbackScript() { return kScript; }

}  // namespace veyra
