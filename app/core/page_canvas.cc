#include "app/core/page_canvas.h"

#include <cctype>
#include <string>

namespace veyra {
namespace {

// Kept small and self-contained: no globals, nothing the page can call.
//
// Cost rules:
// - Light theme: nothing but the color-scheme change listener (no
//   observers, no adopted sheet, no style reads).
// - Dark theme: attribute changes on <html>/<body> only queue a check, run at
//   most once per animation frame (a timeout while the page is hidden). The
//   check compares a cheap key (inline style, class, bgcolor of html and
//   body, number of style sheets) with the last one and reuses earlier
//   results for keys it has seen (pages toggling a class on scroll), so the
//   style is measured only when something relevant is new. Ten seconds after
//   load without such changes the html/body attribute watch stops; style
//   sheets being added or removed are still watched.
// - A page that keeps replacing document.adoptedStyleSheets without this
//   sheet gets it back at most three times, then is left alone.
constexpr char kScript[] = R"JS((() => {
  const doc = document;
  if (!('adoptedStyleSheets' in doc)) return;
  const dark = matchMedia('(prefers-color-scheme: dark)');
  const ATTRS = { attributes: true, attributeFilter: ['class', 'style', 'bgcolor'] };
  const STABLE_MS = 10000;
  const MAX_READDS = 3;
  let sheet = null;
  let active = false;
  let added = false;
  let readds = 0;
  let gaveUp = false;
  let frame = 0;
  let timer = 0;
  let stableTimer = 0;
  let force = true;
  let lastKey = '';
  let cache = new Map();
  let watchedBody = null;
  let attrsOn = false;
  let listening = false;
  let attrs = null;
  let nodes = null;
  let waitRoot = null;

  const bare = (el) => {
    const s = getComputedStyle(el);
    return s.backgroundImage === 'none' &&
        (s.backgroundColor === 'rgba(0, 0, 0, 0)' || s.backgroundColor === 'transparent');
  };
  const attrKey = (el) => (el.getAttribute('class') || '') + '\u0001' +
      (el.getAttribute('style') || '') + '\u0001' + (el.getAttribute('bgcolor') || '');
  const ensureSheet = () => {
    if (gaveUp) return false;
    if (!sheet) {
      try {
        sheet = new CSSStyleSheet();
        sheet.replaceSync('@layer veyra-canvas{:root{background-color:Canvas}}');
      } catch (e) {
        gaveUp = true;
        return false;
      }
      sheet.disabled = true;
    }
    if (doc.adoptedStyleSheets.includes(sheet)) return true;
    if (added && ++readds > MAX_READDS) {
      gaveUp = true;
      return false;
    }
    added = true;
    doc.adoptedStyleSheets = [...doc.adoptedStyleSheets, sheet];
    return true;
  };
  const update = () => {
    frame = 0;
    timer = 0;
    if (!active) return;
    const root = doc.documentElement;
    const body = doc.body;
    if (!root || !body) return;
    if (!ensureSheet()) return;
    if (attrsOn && body !== watchedBody) {
      watchedBody = body;
      attrs.observe(body, ATTRS);
    }
    const key = attrKey(root) + '\u0002' + attrKey(body) + '\u0002' + doc.styleSheets.length +
        '\u0002' + doc.adoptedStyleSheets.length;
    if (force) {
      force = false;
      cache.clear();
    } else if (key === lastKey) {
      return;
    }
    lastKey = key;
    let on = cache.get(key);
    if (on === undefined) {
      // Measure the page's own colors, without this rule.
      sheet.disabled = true;
      on = bare(root) && bare(body);
      if (cache.size >= 32) cache.clear();
      cache.set(key, on);
    }
    sheet.disabled = !on;
  };
  const schedule = () => {
    if (!active || frame || timer) return;
    if (doc.hidden) timer = setTimeout(update, 100);
    else frame = requestAnimationFrame(update);
  };
  const recheck = () => { force = true; schedule(); };
  const stopAttrs = () => {
    stableTimer = 0;
    if (!attrsOn) return;
    attrsOn = false;
    attrs.disconnect();
    watchedBody = null;
  };
  const armStable = () => {
    if (stableTimer) clearTimeout(stableTimer);
    stableTimer = doc.readyState === 'complete' ? setTimeout(stopAttrs, STABLE_MS) : 0;
  };
  const onAttrs = () => { if (attrsOn) armStable(); schedule(); };
  const isStyleOrBody = (n) => n.nodeName === 'STYLE' || n.nodeName === 'LINK' ||
      n.nodeName === 'BODY' || n.nodeName === 'HEAD';
  const onNodes = (records) => {
    for (const r of records) {
      for (const list of [r.addedNodes, r.removedNodes]) {
        for (const n of list) {
          if (!isStyleOrBody(n)) continue;
          if (n.nodeName === 'HEAD' && n.isConnected) nodes.observe(n, { childList: true });
          recheck();
          return;
        }
      }
    }
  };
  const watchRoot = () => {
    const root = doc.documentElement;
    if (!root) return false;
    attrsOn = true;
    attrs.observe(root, ATTRS);
    nodes.observe(root, { childList: true });
    if (doc.head) nodes.observe(doc.head, { childList: true });
    armStable();
    recheck();
    return true;
  };
  const start = () => {
    if (active) return;
    active = true;
    attrs = attrs || new MutationObserver(onAttrs);
    nodes = nodes || new MutationObserver(onNodes);
    if (!listening) {
      listening = true;
      doc.addEventListener('load', (e) => {
        if (active && e.target && e.target.nodeName === 'LINK') recheck();
      }, true);
      doc.addEventListener('DOMContentLoaded', () => { if (active) recheck(); });
      addEventListener('load', () => { if (active) { if (attrsOn) armStable(); recheck(); } });
    }
    if (!watchRoot()) {
      waitRoot = new MutationObserver(() => {
        if (watchRoot()) { waitRoot.disconnect(); waitRoot = null; }
      });
      waitRoot.observe(doc, { childList: true });
    }
  };
  const stop = () => {
    if (!active) return;
    active = false;
    if (attrs) attrs.disconnect();
    if (nodes) nodes.disconnect();
    if (waitRoot) { waitRoot.disconnect(); waitRoot = null; }
    if (frame) cancelAnimationFrame(frame);
    if (timer) clearTimeout(timer);
    if (stableTimer) clearTimeout(stableTimer);
    frame = timer = stableTimer = 0;
    attrsOn = false;
    watchedBody = null;
    lastKey = '';
    cache.clear();
    if (sheet) sheet.disabled = true;
  };
  dark.addEventListener('change', () => { if (dark.matches) start(); else stop(); });
  if (dark.matches) start();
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
