// Veyra Shields element picker (SHLD-007). Veyra's own code.
//
// Evaluated by app/features/shields/shields_renderer.cc (CefV8Context::Eval, so a page's Content
// Security Policy cannot block it) when the user picks "Hide element..." and called with the
// content agent's picker API (agent.js): the agent's window capture listeners, registered before any
// page script, hand every mouse and keyboard event to this picker first, which stops it before the
// page sees it. The UI lives in a closed shadow root with inline styles: the page can neither read
// nor restyle it.
//
// Flow: hover highlights the element under the pointer; a click selects it (the element right-
// clicked for the menu is preselected). The panel shows an editable CSS selector, how many elements
// it matches, Wider / Narrower (parent / back to the child), Preview, Cancel and Hide. Hide sends
// {t:'pick', selector} to the browser, which checks it, saves "<site>##<selector>" and hides it;
// the agent then shows where it was for a few seconds, with Undo. Esc cancels.
(function veyraPicker(api) {
  'use strict';
  const W = self;
  const doc = W.document;
  const apply = W.Reflect.apply;
  const gopd = W.Object.getOwnPropertyDescriptor;
  const E = W.Element.prototype;
  const docQsa = W.Document.prototype.querySelectorAll;
  const elementsFromPoint = W.Document.prototype.elementsFromPoint;
  const rect = E.getBoundingClientRect;
  const attachShadow = E.attachShadow;
  const getAttribute = E.getAttribute;
  const parentElementGet = gopd(W.Node.prototype, 'parentElement').get;
  const tagNameGet = gopd(E, 'tagName').get;
  const appendChild = W.Node.prototype.appendChild;
  const documentElementGet = gopd(W.Document.prototype, 'documentElement').get;
  const createElement = W.Document.prototype.createElement;
  const cssEscape = W.CSS && W.CSS.escape ? W.CSS.escape : (s) => String(s).replace(/[^\w-]/g, '\\$&');
  const raf = W.requestAnimationFrame.bind(W);


  // ---- selectors -------------------------------------------------------------------------------
  const count = (sel) => {
    try {
      return apply(docQsa, doc, [sel]).length;
    } catch (e) {
      return -1;  // Invalid selector.
    }
  };
  const looksGenerated = (s) => /\d{3,}|[a-f0-9]{8,}|^[a-z]{1,2}\d|__|--[a-z0-9]{5,}$/i.test(s) || s.length > 40;
  const simple = (el) => {
    const tag = apply(tagNameGet, el, []).toLowerCase();
    const id = apply(getAttribute, el, ['id']);
    if (id && !looksGenerated(id)) return '#' + cssEscape(id);
    const cls = (apply(getAttribute, el, ['class']) || '').split(/\s+/).filter((c) => c && !looksGenerated(c));
    if (cls.length) return tag + cls.slice(0, 3).map((c) => '.' + cssEscape(c)).join('');
    for (const attr of ['src', 'href', 'data-ad', 'aria-label', 'name']) {
      const v = apply(getAttribute, el, [attr]);
      if (v && v.length < 120 && !/["\\\n]/.test(v)) {
        if ((attr === 'src' || attr === 'href') && /^https?:\/\//.test(v)) {
          return tag + '[' + attr + '^="' + v.replace(/[?#].*$/, '') + '"]';
        }
        return tag + '[' + attr + '="' + v + '"]';
      }
    }
    if (id) return '#' + cssEscape(id);
    return tag;
  };
  // A selector for |el|: its own simple selector, with up to three ancestors in front until it
  // matches few elements (generic tag-only selectors would hide too much).
  const selectorFor = (el) => {
    let sel = simple(el);
    let cur = el;
    for (let depth = 0; depth < 3; depth++) {
      const n = count(sel);
      if (n >= 1 && n <= 5 && /[.#[]/.test(sel)) break;
      const parent = apply(parentElementGet, cur, []);
      if (!parent || parent === apply(documentElementGet, doc, [])) break;
      sel = simple(parent) + ' > ' + sel;
      cur = parent;
    }
    return sel;
  };

  // ---- UI --------------------------------------------------------------------------------------
  const host = apply(createElement, doc, ['veyra-picker']);
  host.setAttribute('style', 'all:initial!important;position:fixed!important;inset:0!important;' +
    'z-index:2147483647!important;pointer-events:none!important;display:block!important;' +
    'contain:strict!important;');
  const root = apply(attachShadow, host, [{ mode: 'closed' }]);
  root.innerHTML = `
<style>
:host { all: initial; }
* { box-sizing: border-box; }
.layer { position: fixed; inset: 0; pointer-events: none; }
.box { position: fixed; border: 2px solid #3d7bfd; background: rgba(61,123,253,.14);
  border-radius: 3px; pointer-events: none; }
.box.sel { border-color: #e5484d; background: rgba(229,72,77,.16); }
.panel { position: fixed; inset-block-end: 20px; inset-inline-end: 20px; width: 380px; max-width: calc(100vw - 40px);
  pointer-events: auto; font: 13px/1.4 system-ui, -apple-system, "Segoe UI", sans-serif;
  color: #1c1d21; background: #ffffff; border: 1px solid rgba(0,0,0,.08); border-radius: 14px;
  box-shadow: 0 12px 40px rgba(0,0,0,.18), 0 2px 8px rgba(0,0,0,.08); padding: 14px 14px 12px;
  animation: in .16s ease-out; }
@keyframes in { from { opacity: 0; transform: translateY(6px); } }
@media (prefers-reduced-motion: reduce) { .panel { animation: none; } }
.head { display: flex; align-items: center; gap: 8px; margin-block-end: 10px; }
.title { font-weight: 600; font-size: 14px; flex: 1; }
.shield { width: 18px; height: 18px; color: #3d7bfd; }
textarea { width: 100%; min-height: 58px; resize: vertical; font: 12px/1.45 ui-monospace, "Cascadia Mono", Menlo, monospace;
  color: inherit; background: #f4f5f7; border: 1px solid transparent; border-radius: 8px; padding: 8px 9px; outline: none; }
textarea:focus { border-color: #3d7bfd; background: #fff; }
.meta { display: flex; justify-content: space-between; color: #6b6f7a; font-size: 12px; margin: 6px 2px 10px; }
.meta .bad { color: #e5484d; }
.row { display: flex; gap: 8px; align-items: center; }
.row + .row { margin-block-start: 8px; }
button { font: inherit; font-size: 12.5px; border-radius: 8px; border: 1px solid rgba(0,0,0,.1); background: #fff;
  color: inherit; padding: 6px 11px; cursor: pointer; }
button:hover { background: #f1f2f4; }
button:focus-visible, textarea:focus-visible { outline: 2px solid #3d7bfd; outline-offset: 1px; }
button.primary { background: #3d7bfd; border-color: #3d7bfd; color: #fff; font-weight: 600; }
button.primary:hover { background: #2f6af0; }
button[aria-pressed="true"] { background: #e8efff; border-color: #3d7bfd; }
button.icon { border: none; background: transparent; padding: 4px 6px; font-size: 16px; line-height: 1; color: #6b6f7a; }
.spacer { flex: 1; }
.hint { color: #8a8e98; font-size: 11.5px; margin-block-start: 10px; }
kbd { font: 11px ui-monospace, Menlo, monospace; background: #f1f2f4; border-radius: 4px; padding: 0 4px; }
@media (prefers-color-scheme: dark) {
  .panel { color: #e8e9ec; background: #202227; border-color: rgba(255,255,255,.08);
    box-shadow: 0 12px 40px rgba(0,0,0,.5); }
  textarea { background: #15171b; }
  textarea:focus { background: #111316; }
  button { background: #2a2d33; border-color: rgba(255,255,255,.1); }
  button:hover { background: #33363d; }
  button[aria-pressed="true"] { background: #23345c; }
  .meta, .hint { color: #9a9ea8; }
  kbd { background: #2a2d33; }
}
</style>
<div class="layer" part="layer"></div>
<div class="panel" role="dialog" aria-modal="true" aria-labelledby="t">
  <div class="head">
    <svg class="shield" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" aria-hidden="true"><path d="M12 3l7 3v6c0 4.2-2.9 7.7-7 9-4.1-1.3-7-4.8-7-9V6l7-3z"/></svg>
    <div class="title" id="t">Hide element</div>
    <button class="icon" data-act="cancel" aria-label="Cancel (Esc)" title="Cancel (Esc)">&#x2715;</button>
  </div>
  <textarea spellcheck="false" aria-label="CSS selector" placeholder="Click an element on the page"></textarea>
  <div class="meta"><span class="count" aria-live="polite">Click an element on the page</span><span class="site"></span></div>
  <div class="row">
    <button data-act="wider" title="Wider: the parent element (Up arrow)">Wider</button>
    <button data-act="narrower" title="Narrower: back to the child (Down arrow)">Narrower</button>
    <span class="spacer"></span>
    <button data-act="preview" aria-pressed="false" title="Preview: hide it for now (P)">Preview</button>
  </div>
  <div class="row">
    <span class="spacer"></span>
    <button data-act="cancel">Cancel</button>
    <button class="primary" data-act="hide">Hide</button>
  </div>
  <div class="hint"><kbd>Esc</kbd> cancel &middot; <kbd>Enter</kbd> hide &middot; <kbd>&uarr;</kbd><kbd>&darr;</kbd> wider / narrower</div>
</div>`;
  const layer = root.querySelector('.layer');
  const panel = root.querySelector('.panel');
  const input = root.querySelector('textarea');
  const countEl = root.querySelector('.count');
  root.querySelector('.site').textContent = W.location.hostname.replace(/^www\./, '');
  const previewBtn = root.querySelector('[data-act="preview"]');

  let hover = null;       // Element under the pointer (no selection yet).
  let chain = [];         // Selected element and the ancestors chosen with Wider.
  let previewing = false;
  let closed = false;

  const boxes = [];
  const drawBoxes = (els, cls) => {
    let i = 0;
    for (const el of els) {
      if (i >= 60) break;
      let r;
      try {
        r = apply(rect, el, []);
      } catch (e) {
        continue;
      }
      if (!r || (r.width === 0 && r.height === 0)) continue;
      let b = boxes[i];
      if (!b) {
        b = doc.createElement('div');
        apply(appendChild, layer, [b]);
        boxes.push(b);
      }
      b.className = 'box' + (cls ? ' ' + cls : '');
      b.style.cssText = `left:${r.left}px;top:${r.top}px;width:${r.width}px;height:${r.height}px;display:block`;
      i++;
    }
    for (; i < boxes.length; i++) boxes[i].style.display = 'none';
  };
  const matches = () => {
    const sel = input.value.trim();
    if (!sel) return [];
    try {
      return Array.from(apply(docQsa, doc, [sel])).filter((el) => el !== host);
    } catch (e) {
      return null;
    }
  };
  const refresh = () => {
    if (closed) return;
    const m = chain.length ? matches() : null;
    if (chain.length) {
      if (m === null) {
        countEl.innerHTML = '<span class="bad">Not a valid CSS selector</span>';
      } else {
        countEl.textContent = m.length === 1 ? 'Matches 1 element' : `Matches ${m.length} elements`;
      }
      drawBoxes(previewing || !m ? [] : m, 'sel');
      api.preview(previewing && m && m.length ? input.value.trim() : null);
    } else {
      drawBoxes(hover ? [hover] : [], '');
    }
  };
  const select = (el) => {
    chain = [el];
    input.value = selectorFor(el);
    refresh();
  };
  const wider = () => {
    if (!chain.length) return;
    const parent = apply(parentElementGet, chain[chain.length - 1], []);
    if (!parent || parent === doc.body || parent === apply(documentElementGet, doc, [])) return;
    chain.push(parent);
    input.value = selectorFor(parent);
    refresh();
  };
  const narrower = () => {
    if (chain.length < 2) return;
    chain.pop();
    input.value = selectorFor(chain[chain.length - 1]);
    refresh();
  };
  const close = (reason) => {
    if (closed) return;
    closed = true;
    api.preview(null);
    api.setGate(null);
    W.removeEventListener('scroll', onScroll, true);
    W.removeEventListener('resize', onScroll, true);
    try {
      host.remove();
    } catch (e) {}
    api.post({ t: 'pickerClosed', reason });
  };
  const hide = () => {
    const sel = input.value.trim();
    const m = matches();
    if (!sel || !m || !m.length) {
      input.focus();
      return;
    }
    // Where it was (page coordinates), for the placeholder the agent shows once it is hidden.
    api.preview(null);
    const rects = [];
    for (let i = 0; i < m.length && rects.length < 20; i++) {
      const r = apply(rect, m[i], []);
      if (r.width < 1 || r.height < 1) continue;
      rects.push({ x: r.left + W.scrollX, y: r.top + W.scrollY, w: r.width, h: r.height });
    }
    if (api.ghost) api.ghost(sel, rects);
    api.post({ t: 'pick', selector: sel, count: m.length });
    close('hidden');
  };
  const actions = {
    cancel: () => close('cancel'),
    wider,
    narrower,
    hide,
    preview: () => {
      previewing = !previewing;
      previewBtn.setAttribute('aria-pressed', previewing ? 'true' : 'false');
      refresh();
    },
  };
  input.addEventListener('input', () => {
    if (!chain.length && input.value.trim()) chain = [null];
    refresh();
  });

  const onScroll = () => raf(refresh);
  W.addEventListener('scroll', onScroll, true);
  W.addEventListener('resize', onScroll, true);

  const pageElementAt = (x, y) => {
    const list = apply(elementsFromPoint, doc, [x, y]);
    for (const el of list) {
      if (el !== host && el !== doc.documentElement && el !== doc.body) return el;
    }
    return null;
  };
  const inPanel = (e) => {
    const p = api.path(e);
    return p && p[0] === host;
  };
  const focusables = () => [input, ...root.querySelectorAll('button')];

  // Every mouse/keyboard event of the page comes here first (agent.js gate).
  const gate = (e) => {
    if (closed || !e.isTrusted) {
      if (!e.isTrusted && !closed) api.stop(e);  // Synthetic page events never reach the page either.
      return;
    }
    const type = e.type;
    const overPanel = inPanel(e);
    if (type.startsWith('key')) {
      // Typing in the selector field keeps its default action; the page never sees keys.
      W.Event.prototype.stopImmediatePropagation.call(e);
      if (type !== 'keydown') return;
      const k = e.key;
      const inInput = root.activeElement === input;
      if (k === 'Escape') {
        e.preventDefault();
        close('cancel');
      } else if (k === 'Enter' && !e.shiftKey) {
        e.preventDefault();
        const active = root.activeElement;
        if (active && active.dataset && active.dataset.act) actions[active.dataset.act]();
        else hide();
      } else if (k === ' ' && !inInput) {
        e.preventDefault();
        const active = root.activeElement;
        if (active && active.dataset && active.dataset.act) actions[active.dataset.act]();
      } else if (k === 'Tab') {
        e.preventDefault();
        const f = focusables();
        const i = f.indexOf(root.activeElement);
        const next = f[(i + (e.shiftKey ? -1 : 1) + f.length) % f.length];
        next.focus();
      } else if (!inInput && k === 'ArrowUp') {
        e.preventDefault();
        wider();
      } else if (!inInput && k === 'ArrowDown') {
        e.preventDefault();
        narrower();
      } else if (!inInput && (k === 'p' || k === 'P')) {
        e.preventDefault();
        actions.preview();
      }
      return;
    }
    if (overPanel) {
      // The panel itself: stop the page from seeing it, keep default actions (focus, text
      // selection) and run our buttons on click.
      W.Event.prototype.stopImmediatePropagation.call(e);
      if (type === 'click') {
        const el = root.elementFromPoint(e.clientX, e.clientY);
        const btn = el && el.closest && el.closest('button');
        if (btn && btn.dataset.act) actions[btn.dataset.act]();
      }
      if (type === 'mousemove' && !chain.length && hover) {
        hover = null;
        refresh();
      }
      return;
    }
    api.stop(e);
    if (type === 'mousemove' || type === 'pointermove') {
      if (chain.length) return;
      const el = pageElementAt(e.clientX, e.clientY);
      if (el !== hover) {
        hover = el;
        raf(refresh);
      }
    } else if (type === 'click') {
      const el = pageElementAt(e.clientX, e.clientY);
      if (el) select(el);
    }
  };

  apply(appendChild, apply(documentElementGet, doc, []), [host]);
  api.setGate(gate);
  const pre = api.lastContext();
  if (pre && pre.nodeType === 1 && pre !== host) select(pre);
  else refresh();
  input.focus({ preventScroll: true });
  return { close: () => close('closed') };
})
