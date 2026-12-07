// Veyra Translation, page side (TRN-001, TRN-004..007, TRN-011). Installed by translate_renderer.cc into the main
// world of every http(s) top-level document when its script context is created, before any page script runs.
// The embedded script is `(function (send) { <content_pure.js> <this file> })`: |send(json)| posts a "veyra.trn"
// process message to the browser; the returned function receives the browser's messages.
//
// What it does:
//  - Quick translate (TRN-006): watches the user's selections (trusted pointer and key events only); the browser
//    decides whether the selection is in the chosen language and answers with what the bubble shows. The bubble
//    lives in a closed shadow root in the top layer (Popover API): page CSS cannot reach it, page scripts cannot
//    find its contents through the DOM, it never takes the focus or clears the selection (pointerdown on it is
//    prevented), and it is built with createElement/textContent only (Trusted Types and CSP safe; its style is a
//    constructed stylesheet).
//  - Page translation (TRN-001/004/005/007/011): splits the page into segments (runs of inline content inside a
//    block), sends what is on screen first, then the rest as it scrolls into view, and puts the translation back
//    into the same elements (links, styles and listeners kept: inline elements travel through the engine as
//    <span id=N>). The original nodes are kept, so "Show original" restores them at once. Translated blocks get
//    lang/dir of the target language (Arabic right to left).
//  - Page language sample (TRN-001): the document's lang attribute and some of its text, once loaded.
//
// The functions it relies on for anything the browser trusts (the selection, the shadow root,
// sending) are the browser's own, captured here before the page could replace them. The page can still see that
// a bubble host element exists and see the translated text it gets (it is the page's own text).
'use strict';

const W = window;
const D = document;
const R = Reflect.apply;
const gd = (o, k) => Object.getOwnPropertyDescriptor(o, k);
const N = {
  addEventListener: EventTarget.prototype.addEventListener,
  composedPath: Event.prototype.composedPath,
  getSelection: W.getSelection,
  selToString: Selection.prototype.toString,
  rangeCount: gd(Selection.prototype, 'rangeCount').get,
  getRangeAt: Selection.prototype.getRangeAt,
  isCollapsed: gd(Selection.prototype, 'isCollapsed').get,
  cloneRange: Range.prototype.cloneRange,
  rangeRect: Range.prototype.getBoundingClientRect,
  rangeRects: Range.prototype.getClientRects,
  createElement: Document.prototype.createElement,
  createTextNode: Document.prototype.createTextNode,
  appendChild: Node.prototype.appendChild,
  insertBefore: Node.prototype.insertBefore,
  removeChild: Node.prototype.removeChild,
  attachShadow: Element.prototype.attachShadow,
  setAttribute: Element.prototype.setAttribute,
  removeAttribute: Element.prototype.removeAttribute,
  getAttribute: Element.prototype.getAttribute,
  hasAttribute: Element.prototype.hasAttribute,
  textContentSet: gd(Node.prototype, 'textContent').set,
  showPopover: HTMLElement.prototype.showPopover,
  hidePopover: HTMLElement.prototype.hidePopover,
  documentElement: gd(Document.prototype, 'documentElement').get,
  adopted: gd(ShadowRoot.prototype, 'adoptedStyleSheets').set,
  setTimeout: W.setTimeout,
  clearTimeout: W.clearTimeout,
  matchMedia: W.matchMedia,
  contains: Node.prototype.contains,
  isConnected: gd(Node.prototype, 'isConnected').get,
  // Optional APIs (secure contexts only, or missing in this build): taken from the objects themselves, never from a
  // global interface name that may not exist.
  writeText: W.navigator.clipboard ? Object.getPrototypeOf(W.navigator.clipboard).writeText : null,
  clipboard: W.navigator.clipboard,
  speechSynthesis: W.speechSynthesis,
  speak: W.speechSynthesis ? Object.getPrototypeOf(W.speechSynthesis).speak : null,
  cancelSpeech: W.speechSynthesis ? Object.getPrototypeOf(W.speechSynthesis).cancel : null,
  Utterance: W.SpeechSynthesisUtterance,
  CSSStyleSheet: W.CSSStyleSheet,
  replaceSync: CSSStyleSheet.prototype.replaceSync,
  stringify: JSON.stringify,
  parse: JSON.parse,
};
const on = (target, type, fn, options) => R(N.addEventListener, target, [type, fn, options]);
// isTrusted is an unforgeable own property of every event (a page cannot redefine it).
const trusted = (e) => !!e && e.isTrusted === true;
const el = (tag, cls, text) => {
  const e = R(N.createElement, D, [tag]);
  if (cls) R(N.setAttribute, e, ['class', cls]);
  if (text !== undefined) R(N.textContentSet, e, [text]);
  return e;
};
const add = (parent, ...kids) => {
  for (const k of kids) if (k) R(N.appendChild, parent, [k]);
  return parent;
};
const setText = (e, t) => R(N.textContentSet, e, [t]);
const attr = (e, k, v) => R(N.setAttribute, e, [k, v]);
const post = (msg) => {
  try {
    send(R(N.stringify, JSON, [msg]));
  } catch {}
};
const later = (fn, ms) => R(N.setTimeout, W, [fn, ms]);
const cancel = (t) => R(N.clearTimeout, W, [t]);

let cfg = { mode: 'off', delay: 250, modifier: 'alt', speak: true, theme: 'light', page: true };

// ===================================================================================================== selection

let selTimer = 0;
let selSeq = 0;
let pending = null; // {id, range, text}
let pointerDown = false;

function modifierHeld(e) {
  if (!e) return false;
  return cfg.modifier === 'ctrl' ? !!e.ctrlKey || !!e.metaKey : cfg.modifier === 'shift' ? !!e.shiftKey : !!e.altKey;
}

function insideBubble(e) {
  if (!host) return false;
  const path = R(N.composedPath, e, []);
  for (let i = 0; i < path.length; i++) if (path[i] === host) return true;
  return false;
}

// The selection now, as {range, text, before, selected, after}, or null.
function readSelection() {
  const sel = R(N.getSelection, W, []);
  if (!sel || R(N.rangeCount, sel, []) < 1 || R(N.isCollapsed, sel, [])) return null;
  const text = String(R(N.selToString, sel, [])).trim();
  if (!text || text.length > 2000 || !trnHasLetters(text)) return null;
  const range = R(N.cloneRange, R(N.getRangeAt, sel, [0]), []);
  // Not inside editable fields: the user is writing there.
  let node = range.commonAncestorContainer;
  if (node && node.nodeType === 3) node = node.parentNode;
  if (node && node.closest && node.closest('input, textarea, [contenteditable=""], [contenteditable=true]')) return null;
  // The sentence around it, from the text of its block.
  let block = node;
  while (block && block !== D.body && block.nodeType === 1 && isInlineEl(block)) block = block.parentNode;
  let before = '';
  let after = '';
  try {
    const full = block ? String(block.textContent || '') : '';
    const pre = R(N.cloneRange, range, []);
    pre.selectNodeContents(block);
    pre.setEnd(range.startContainer, range.startOffset);
    const startRaw = String(pre.toString()).length;
    const rawSel = String(range.toString());
    const lead = rawSel.length - rawSel.replace(/^\s+/, '').length;
    const start = startRaw + lead;
    const end = start + text.length;
    if (full.slice(start, end) === text) {
      const s = trnSentence(full, start, end);
      before = s.before;
      after = s.after;
    }
  } catch {}
  return { range, text, before, after };
}

function scheduleSelection(e, immediate) {
  cancel(selTimer);
  if (cfg.mode === 'off' && !immediate) return;
  const modifier = modifierHeld(e);
  selTimer = later(() => checkSelection(modifier), immediate ? 0 : cfg.mode === 'auto' ? cfg.delay : 120);
}

function checkSelection(modifier) {
  const s = readSelection();
  if (!s) return;
  if (bubbleShown() && current && current.text === s.text) return;
  let trigger = cfg.mode;
  if (cfg.mode === 'modifier' && !modifier) return;
  if (cfg.mode === 'button') trigger = 'probe';
  if (cfg.mode === 'off') return;
  request(s, trigger);
}

function request(s, trigger) {
  const id = ++selSeq;
  pending = { id, range: s.range, text: s.text, before: s.before, after: s.after };
  post({ t: 'sel', id, trigger, text: s.text, before: s.before, after: s.after, lang: docLang() });
}

function docLang() {
  const root = R(N.documentElement, D, []);
  return root ? String(R(N.getAttribute, root, ['lang']) || '') : '';
}

// ======================================================================================================== bubble

let host = null;
let shadow = null;
let card = null;
let fab = null;
let current = null; // what the bubble shows: {id, range, text, ...}
let anchorRange = null;
let shown = false;

const CSS = `
:host{all:initial}
.card,.fab{position:fixed;z-index:2147483647;box-sizing:border-box;font:13px/1.45 Inter,'Segoe UI Variable Text','Segoe UI',system-ui,-apple-system,BlinkMacSystemFont,'SF Pro Text','Helvetica Neue','Noto Sans Arabic','Geeza Pro','Segoe UI Historic',sans-serif;
  color:var(--t1);-webkit-font-smoothing:antialiased;letter-spacing:normal;text-align:start}
.card{--bg:#fff;--t1:#14131b;--t2:#5d5c6c;--t3:#7f7e8e;--line:rgb(19 18 26/.09);--hover:rgb(19 18 26/.05);--accent:#4b3fd1;--soft:color-mix(in srgb,var(--accent) 10%,transparent);--mark:color-mix(in srgb,var(--accent) 15%,transparent);--warn:#9a5b00;--sk:rgb(19 18 26/.07);
  width:max-content;min-width:220px;max-width:min(380px,calc(100vw - 16px));padding:12px 12px 8px;border-radius:12px;background:var(--bg);
  box-shadow:0 0 0 .5px rgb(19 18 26/.12),0 4px 12px -2px rgb(19 18 26/.08),0 18px 44px -12px rgb(19 18 26/.2);opacity:0;transform:translateY(-3px);
  transition:opacity .14s ease,transform .14s ease}
.card.dark{--bg:#24232f;--t1:#f1f1f6;--t2:#a3a2b3;--t3:#7d7c8c;--line:rgb(247 247 250/.08);--hover:rgb(247 247 250/.07);--accent:#a49bff;--soft:color-mix(in srgb,var(--accent) 16%,transparent);--mark:color-mix(in srgb,var(--accent) 24%,transparent);--warn:#e8b45c;--sk:rgb(247 247 250/.08);
  box-shadow:0 0 0 .5px rgb(0 0 0/.6),inset 0 .5px 0 rgb(255 255 255/.1),0 4px 12px -2px rgb(0 0 0/.35),0 18px 44px -12px rgb(0 0 0/.6)}
.card.in{opacity:1;transform:none}
.card[data-finish=glossy]{background-image:linear-gradient(180deg,rgb(255 255 255/.6),rgb(255 255 255/0) 46%);box-shadow:inset 0 1px 0 rgb(255 255 255/.9),0 0 0 .5px rgb(19 18 26/.12),0 4px 12px -2px rgb(19 18 26/.08),0 18px 44px -12px rgb(19 18 26/.22)}
.card.dark[data-finish=glossy]{background-image:linear-gradient(180deg,rgb(255 255 255/.08),rgb(255 255 255/0) 46%);box-shadow:inset 0 1px 0 rgb(255 255 255/.16),0 0 0 .5px rgb(0 0 0/.6),0 4px 12px -2px rgb(0 0 0/.35),0 18px 44px -12px rgb(0 0 0/.6)}
.card[data-finish=frosted]{background:color-mix(in srgb,var(--bg) 78%,transparent);-webkit-backdrop-filter:blur(22px) saturate(1.6);backdrop-filter:blur(22px) saturate(1.6)}
.card[data-finish=satin]{background-image:linear-gradient(160deg,rgb(255 255 255/.55),rgb(255 255 255/0) 55%,color-mix(in srgb,var(--accent) 5%,transparent));border-radius:14px}
.card.dark[data-finish=satin]{background-image:linear-gradient(160deg,rgb(255 255 255/.06),rgb(255 255 255/0) 55%,color-mix(in srgb,var(--accent) 7%,transparent))}
.card[data-finish=paper]{background:color-mix(in oklab,var(--bg),#fbf5e8 50%);border-radius:9px;box-shadow:0 0 0 1px rgb(70 48 16/.14),0 2px 4px rgb(70 48 16/.08),0 14px 30px -12px rgb(70 48 16/.2)}
.card.dark[data-finish=paper]{background:color-mix(in oklab,var(--bg),#36302a 50%);box-shadow:0 0 0 1px rgb(255 236 200/.09),0 2px 4px rgb(0 0 0/.3),0 14px 30px -12px rgb(0 0 0/.5)}
.card[data-finish=aurora]{background-image:radial-gradient(120% 90% at 0 0,color-mix(in srgb,var(--accent) 11%,transparent),transparent 62%),radial-gradient(90% 70% at 100% 100%,color-mix(in srgb,var(--accent2,var(--accent)) 8%,transparent),transparent 60%)}
.card[data-grad] .bar>i{background:linear-gradient(90deg,var(--accent),var(--accent2,var(--accent)))}
@media (prefers-reduced-transparency:reduce){.card[data-finish=frosted]{background:var(--bg);-webkit-backdrop-filter:none;backdrop-filter:none}}
@media (prefers-reduced-motion:reduce){.card,.bar>i{transition:none}.card{transform:none}.sk{animation:none}}
.head{display:flex;align-items:center;gap:6px;margin:0 0 8px;color:var(--t3);font-size:11px;line-height:16px}
.langs{flex:1;white-space:nowrap;overflow:hidden;text-overflow:ellipsis}
.badge{display:inline-flex;align-items:center;gap:4px;padding:0 6px;border-radius:999px;background:var(--hover);color:var(--t2);font-size:10.5px;line-height:16px}
.badge.remote{background:var(--soft);color:var(--accent)}
.x{all:unset;cursor:pointer;width:20px;height:20px;border-radius:6px;display:grid;place-items:center;color:var(--t3)}
.x:hover{background:var(--hover);color:var(--t1)}
.word{display:flex;align-items:baseline;flex-wrap:wrap;gap:4px 8px;margin:0 0 6px}
.src{color:var(--t2);font-size:13px}
.arrow{color:var(--t3);font-size:12px}
.mean{font-size:17px;line-height:1.35;font-weight:600;color:var(--t1)}
.pos{align-self:center;padding:0 6px;border-radius:999px;background:var(--soft);color:var(--accent);font-size:10.5px;line-height:16px;font-style:normal}
.sk.h{height:16px;width:45%;margin:2px 0 10px}
.alts{display:flex;flex-wrap:wrap;gap:4px;margin:0 0 8px}
.alt{padding:1px 8px;border-radius:999px;background:var(--hover);color:var(--t2);font-size:12px}
.tr{font-size:14px;line-height:1.55;color:var(--t1);white-space:pre-wrap;overflow-wrap:anywhere;max-height:40vh;overflow:auto}
.word + .tr,.alts + .tr{font-size:13px;color:var(--t2)}
mark{background:var(--mark);color:inherit;border-radius:3px;padding:0 1px}
[dir=rtl]{font-family:'Segoe UI','Noto Naskh Arabic','Noto Sans Arabic','Geeza Pro','SF Arabic',Tahoma,sans-serif}
[dir=rtl].mean{font-size:19px}
[dir=rtl].tr{font-size:15px;line-height:1.7}
.msg{color:var(--t2);font-size:12.5px}
.msg.err{color:var(--warn)}
.bar{height:4px;border-radius:2px;background:var(--hover);overflow:hidden;margin:8px 0 2px}
.bar>i{display:block;height:100%;background:var(--accent);width:0;transition:width .2s}
.sk{height:10px;border-radius:5px;background:var(--sk);margin:7px 0;animation:p 1.1s ease-in-out infinite}
.sk.s{width:55%}
@keyframes p{50%{opacity:.45}}
.foot{display:flex;align-items:center;gap:2px;margin:8px -4px 0;padding-top:6px;border-top:1px solid var(--line)}
.btn{all:unset;cursor:pointer;display:inline-flex;align-items:center;gap:5px;height:26px;padding:0 8px;border-radius:7px;color:var(--t2);font-size:12px}
.btn:hover{background:var(--hover);color:var(--t1)}
.btn.primary{color:var(--accent)}
.btn:focus-visible,.x:focus-visible,.fab:focus-visible{outline:2px solid var(--accent);outline-offset:1px}
.sp{flex:1}
svg{width:14px;height:14px;fill:none;stroke:currentColor;stroke-width:1.6;stroke-linecap:round;stroke-linejoin:round}
.fab{all:unset;position:fixed;z-index:2147483647;width:26px;height:26px;border-radius:999px;display:grid;place-items:center;cursor:pointer;
  background:var(--bg,#fff);color:var(--accent,#4b3fd1);box-shadow:0 0 0 .5px rgb(19 18 26/.14),0 3px 10px -2px rgb(19 18 26/.25)}
.fab.dark{background:var(--bg,#24232f);color:var(--accent,#a49bff);box-shadow:0 0 0 .5px rgb(0 0 0/.6),0 3px 10px -2px rgb(0 0 0/.5)}
.fab svg{width:15px;height:15px}
@media (prefers-reduced-motion:reduce){.card{transition:none;transform:none}.sk{animation:none}}
`;

const ICONS = {
  translate: 'M4 5h8M8 3v2M10.5 5c-.6 3-2.6 5.4-5.5 6.8M6 7.6c.9 1.6 2.3 2.9 4 3.6M12.5 17l3-7.5 3 7.5M13.4 15h4.2',
  copy: 'M7 7h8.5v8.5H7zM4.5 12.5V4.5h8',
  speak: 'M4 8v4h3l4 3V5L7 8zM13.5 7.5a3.5 3.5 0 0 1 0 5M15.5 5.5a6.5 6.5 0 0 1 0 9',
  page: 'M5 3.5h7l3 3v10H5zM12 3.5v3h3M7.5 10h5M7.5 13h3.5',
  close: 'M5.5 5.5l9 9M14.5 5.5l-9 9',
  check: 'M4.5 10.5l3.5 3.5 7.5-8',
  cloud: 'M6 15.5h8a3.5 3.5 0 0 0 .5-7 4.5 4.5 0 0 0-8.7 1A3 3 0 0 0 6 15.5z',
  device: 'M4 5h12v8H4zM8 16h4M10 13v3',
};

function icon(name) {
  const NS = 'http://www.w3.org/2000/svg';
  const svg = D.createElementNS(NS, 'svg');
  attr(svg, 'viewBox', '0 0 20 20');
  attr(svg, 'aria-hidden', 'true');
  const p = D.createElementNS(NS, 'path');
  attr(p, 'd', ICONS[name]);
  add(svg, p);
  return svg;
}

function ensureHost() {
  if (host && R(N.isConnected, host, [])) return;
  host = R(N.createElement, D, ['veyra-translate']);
  attr(host, 'popover', 'manual');
  // The host itself: no box, nothing a page stylesheet can turn into one.
  const st = host.style;
  for (const [k, v] of [['all', 'initial'], ['position', 'fixed'], ['inset', '0'], ['width', '0'], ['height', '0'], ['margin', '0'],
    ['padding', '0'], ['border', '0'], ['background', 'transparent'], ['overflow', 'visible'], ['display', 'block'], ['pointer-events', 'none']]) {
    st.setProperty(k, v, 'important');
  }
  shadow = R(N.attachShadow, host, [{ mode: 'closed' }]);
  try {
    const sheet = new N.CSSStyleSheet();
    R(N.replaceSync, sheet, [CSS]);
    R(N.adopted, shadow, [[sheet]]);
  } catch {}
  // Clicks inside never move the focus or the selection.
  on(shadow, 'pointerdown', (e) => {
    e.preventDefault();
    e.stopPropagation();
  });
  on(shadow, 'mousedown', (e) => e.preventDefault());
  R(N.appendChild, R(N.documentElement, D, []), [host]);
}

function isDark() {
  if (cfg.theme === 'dark') return true;
  if (cfg.theme === 'light') return false;
  try {
    return R(N.matchMedia, W, ['(prefers-color-scheme: dark)']).matches;
  } catch {
    return false;
  }
}

// Veyra's look (TRN-006, 0.2.9): the palette's accent and card surface for this theme, the finish's treatment. Only
// #rrggbb values and known finish names are used (the browser sends them; nothing from the page).
const HEX = /^#[0-9a-f]{6}$/;
const FINISHES = ['matte', 'glossy', 'frosted', 'satin', 'paper', 'aurora'];
function applyLook(node, dark) {
  const look = cfg.look && typeof cfg.look === 'object' ? cfg.look : {};
  attr(node, 'data-finish', FINISHES.includes(look.finish) ? look.finish : 'matte');
  const set = (name, v) => {
    if (typeof v === 'string' && HEX.test(v)) node.style.setProperty(name, v);
  };
  set('--accent', dark ? look.accentDark : look.accent);
  set('--accent2', dark ? look.accent2Dark : look.accent2);
  set('--bg', dark ? look.cardDark : look.card);
  if (typeof look.accent2 === 'string' && HEX.test(look.accent2)) attr(node, 'data-grad', '');
}

function bubbleShown() {
  return shown;
}

function openTopLayer() {
  try {
    if (!host.matches(':popover-open')) R(N.showPopover, host, []);
  } catch {}
}

function hideBubble() {
  shown = false;
  current = null;
  anchorRange = null;
  if (card) {
    card.remove();
    card = null;
  }
  if (fab) {
    fab.remove();
    fab = null;
  }
  try {
    if (host && host.matches(':popover-open')) R(N.hidePopover, host, []);
  } catch {}
  try {
    if (N.speechSynthesis) R(N.cancelSpeech, N.speechSynthesis, []);
  } catch {}
}

function rectOf(range) {
  try {
    const rects = R(N.rangeRects, range, []);
    if (rects && rects.length) {
      // The last line of the selection: the bubble opens next to where the selection ends.
      let r = rects[rects.length - 1];
      for (let i = rects.length - 1; i >= 0 && (!r.width || !r.height); i--) r = rects[i];
      const all = R(N.rangeRect, range, []);
      return { left: all.left, right: all.right, top: all.top, bottom: all.bottom, endX: r.right, endY: r.bottom, endTop: r.top };
    }
  } catch {}
  return null;
}

function place(node, range, isFab) {
  const r = rectOf(range);
  if (!r) return;
  const vw = W.innerWidth;
  const vh = W.innerHeight;
  const w = node.offsetWidth;
  const h = node.offsetHeight;
  let x;
  let y;
  if (isFab) {
    x = Math.min(vw - w - 6, Math.max(6, r.endX + 4));
    y = Math.min(vh - h - 6, Math.max(6, r.endY + 4));
  } else {
    x = Math.min(vw - w - 8, Math.max(8, r.left + Math.min(r.right - r.left, 260) / 2 - w / 2));
    y = r.bottom + 8;
    if (y + h > vh - 8 && r.top - h - 8 >= 8) y = r.top - h - 8;
    y = Math.max(8, Math.min(vh - h - 8, y));
  }
  node.style.left = `${Math.round(x)}px`;
  node.style.top = `${Math.round(y)}px`;
}

function reposition() {
  if (!shown || !anchorRange) return;
  if (card) place(card, anchorRange, false);
  if (fab) place(fab, anchorRange, true);
}

function showFab(id) {
  if (!pending || pending.id !== id) return;
  ensureHost();
  hideBubble();
  current = pending;
  anchorRange = pending.range;
  fab = el('button', 'fab' + (isDark() ? ' dark' : ''));
  applyLook(fab, isDark());
  attr(fab, 'type', 'button');
  attr(fab, 'aria-label', cfg.labels?.translate || 'Translate');
  attr(fab, 'title', cfg.labels?.translate || 'Translate');
  add(fab, icon('translate'));
  fab.style.pointerEvents = 'auto';
  on(fab, 'click', (e) => {
    if (!trusted(e) || !current) return;
    const s = current;
    request({ range: s.range, text: s.text, before: s.before, after: s.after }, 'button');
  });
  add(shadow, fab);
  shown = true;
  openTopLayer();
  place(fab, anchorRange, true);
}

function button(iconName, label, onClick, primary) {
  const b = el('button', 'btn' + (primary ? ' primary' : ''));
  attr(b, 'type', 'button');
  add(b, icon(iconName), el('span', '', label));
  on(b, 'click', (e) => {
    if (trusted(e)) onClick(b);
  });
  return b;
}

function partsInto(container, parts, markClass) {
  for (const p of parts || []) {
    if (p.mark) add(container, el('mark', markClass || '', p.text));
    else add(container, R(N.createTextNode, D, [p.text]));
  }
}

// Speech synthesis may not exist yet when this script starts (before any page script): taken on first use then.
function speech() {
  if (!N.speechSynthesis) {
    try {
      const s = W.speechSynthesis;
      if (s) {
        const P = Object.getPrototypeOf(s);
        N.speak = P.speak;
        N.cancelSpeech = P.cancel;
        N.Utterance = N.Utterance || W.SpeechSynthesisUtterance;
        N.speechSynthesis = s;
      }
    } catch {}
  }
  return N.speechSynthesis;
}

function speak(text, lang) {
  try {
    if (!speech() || !N.Utterance) return;
    R(N.cancelSpeech, N.speechSynthesis, []);
    const u = new N.Utterance(text);
    u.lang = lang;
    u.rate = 0.95;
    R(N.speak, N.speechSynthesis, [u]);
  } catch {}
}

function copy(text, b) {
  const done = () => {
    const label = b.lastChild;
    const before = label.textContent;
    setText(label, cfg.labels?.copied || 'Copied');
    later(() => setText(label, before), 1200);
  };
  try {
    if (N.writeText && N.clipboard) {
      R(N.writeText, N.clipboard, [text]).then(done, () => post({ t: 'act', a: 'copy', text }));
      return;
    }
  } catch {}
  post({ t: 'act', a: 'copy', text });
  done();
}

// One state of the bubble from the browser: loading, done, error, models (the language pair must be downloaded),
// downloading.
function showBubble(m) {
  if (!pending || m.id !== pending.id) return;
  ensureHost();
  if (fab) {
    fab.remove();
    fab = null;
  }
  // A card already on screen changes its content without fading in again (loading -> done).
  const wasIn = !!(card && card.classList.contains('in'));
  if (card) card.remove();
  current = pending;
  anchorRange = pending.range;
  const L = cfg.labels || {};
  const dark = isDark();
  card = el('div', 'card' + (dark ? ' dark' : '') + (wasIn ? ' in' : ''));
  applyLook(card, dark);
  attr(card, 'role', 'dialog');
  attr(card, 'aria-label', L.title || 'Translation');
  attr(card, 'dir', 'ltr');
  attr(card, 'data-state', String(m.state || ''));
  if (m.ms) attr(card, 'data-ms', String(m.ms));
  card.style.pointerEvents = 'auto';
  const head = el('div', 'head');
  const langs = el('span', 'langs', `${m.fromName || ''}  →  ${m.toName || ''}`);
  add(head, langs);
  if (m.engine) {
    const badge = el('span', 'badge' + (m.remote ? ' remote' : ''));
    add(badge, icon(m.remote ? 'cloud' : 'device'), el('span', '', m.engineName || ''));
    attr(badge, 'title', m.remote ? L.remote || 'Sent to your AI provider' : L.local || 'Translated on this device');
    add(head, badge);
  }
  const x = el('button', 'x');
  attr(x, 'type', 'button');
  attr(x, 'aria-label', L.close || 'Close');
  add(x, icon('close'));
  on(x, 'click', (e) => {
    if (trusted(e)) hideBubble();
  });
  add(head, x);
  add(card, head);
  const fromDir = m.rtlFrom ? 'rtl' : 'ltr';
  const toDir = m.rtlTo ? 'rtl' : 'ltr';
  if (m.state === 'loading') {
    // Shaped like the answer (a headline, then the sentence): the card barely changes size when it arrives.
    add(card, el('div', 'sk h'), el('div', 'sk'), el('div', 'sk s'));
  } else if (m.state === 'error') {
    add(card, el('div', 'msg err', m.message || 'Translation failed'));
  } else if (m.state === 'models' || m.state === 'downloading') {
    const msg = el('div', 'msg', m.message || '');
    add(card, msg);
    if (m.state === 'downloading') {
      const bar = el('div', 'bar');
      const fill = el('i');
      fill.style.width = `${Math.max(2, Math.min(100, Math.round((m.progress || 0) * 100)))}%`;
      add(card, add(bar, fill));
    }
  } else {
    if (m.word) {
      const w = el('div', 'word');
      const src = el('span', 'src', m.word);
      attr(src, 'dir', fromDir);
      attr(src, 'lang', m.from || '');
      add(w, src, el('span', 'arrow', toDir === 'rtl' ? '←' : '→'));
      const mean = el('span', 'mean', m.meaning || '…');
      attr(mean, 'dir', toDir);
      attr(mean, 'lang', m.to || '');
      add(w, mean);
      if (m.pos) add(w, el('i', 'pos', String(m.pos)));
      add(card, w);
      if (m.alternatives && m.alternatives.length) {
        const alts = el('div', 'alts');
        attr(alts, 'dir', toDir);
        for (const a of m.alternatives) add(alts, el('span', 'alt', a));
        add(card, alts);
      }
    }
    const tr = el('div', 'tr');
    attr(tr, 'dir', toDir);
    attr(tr, 'lang', m.to || '');
    partsInto(tr, m.parts);
    add(card, tr);
  }
  // Actions.
  const foot = el('div', 'foot');
  if (m.state === 'done') {
    const text = m.plain || '';
    add(foot, button('copy', L.copy || 'Copy', (b) => copy(text, b)));
    if (cfg.speak && speech()) {
      add(foot, button('speak', L.listen || 'Listen', () => speak(m.word ? m.word : current?.text || '', m.from || '')));
    }
  }
  if (m.state === 'models') {
    add(foot, button('check', m.action || 'Download', () => post({ t: 'act', a: 'download', id: m.id, pair: m.pair || '' }), true));
  }
  add(foot, el('span', 'sp'));
  if (m.state !== 'models' && m.state !== 'downloading' && cfg.page) {
    add(foot, button('page', L.page || 'Translate page', () => {
      hideBubble();
      post({ t: 'act', a: 'translatePage' });
    }));
  }
  if (foot.childNodes.length > 1) add(card, foot);
  add(shadow, card);
  shown = true;
  openTopLayer();
  place(card, anchorRange, false);
  later(() => card && card.classList.add('in'), 0);
}

// ============================================================================================= page translation

const SKIP = new Set(['SCRIPT', 'STYLE', 'NOSCRIPT', 'TEMPLATE', 'CODE', 'PRE', 'KBD', 'SAMP', 'VAR', 'TEXTAREA', 'INPUT',
  'SELECT', 'OPTION', 'SVG', 'MATH', 'CANVAS', 'IFRAME', 'OBJECT', 'EMBED', 'VIDEO', 'AUDIO', 'VEYRA-TRANSLATE', 'HEAD', 'TITLE']);
const ATOMS = new Set(['IMG', 'BR', 'WBR', 'INPUT', 'BUTTON', 'SVG', 'CODE', 'KBD', 'SAMP', 'VAR', 'SELECT', 'TEXTAREA',
  'IFRAME', 'VIDEO', 'AUDIO', 'CANVAS', 'OBJECT', 'MATH', 'PICTURE', 'SUP']);
const INLINE = new Set(['A', 'ABBR', 'B', 'BDI', 'BDO', 'CITE', 'DATA', 'DFN', 'EM', 'FONT', 'I', 'LABEL', 'MARK', 'Q', 'S', 'SMALL',
  'SPAN', 'STRONG', 'SUB', 'SUP', 'TIME', 'U', 'INS', 'DEL', 'BIG', 'TT', 'STRIKE', 'NOBR', 'ACRONYM']);
const displayCache = new WeakMap();

function isInlineEl(e) {
  if (!e || e.nodeType !== 1) return false;
  let v = displayCache.get(e);
  if (v === undefined) {
    let d = '';
    try {
      d = W.getComputedStyle(e).display;
    } catch {}
    v = d ? d.startsWith('inline') && d !== 'inline-block' ? true : d === 'contents' : INLINE.has(e.tagName);
    if (d === 'inline-block' && INLINE.has(e.tagName)) v = true;
    displayCache.set(e, v);
  }
  return v;
}

function skipped(e) {
  if (SKIP.has(e.tagName)) return true;
  if (R(N.hasAttribute, e, ['translate']) && String(R(N.getAttribute, e, ['translate'])).toLowerCase() === 'no') return true;
  if (e.classList && e.classList.contains('notranslate')) return true;
  if (e.isContentEditable) return true;
  if (R(N.getAttribute, e, ['aria-hidden']) === 'true') return true;
  return false;
}

let page = null; // {job, from, to, rtl, segs: Map, nextSeg, queue, observer, mo, sent}
let applying = false;

// A segment: a run of inline content among the children of a block element.
function collect(root, out) {
  const walk = (block) => {
    if (block.nodeType !== 1 || skipped(block) || block.__veyraTrn) return;
    let run = [];
    const flush = () => {
      if (run.some((n) => (n.nodeType === 3 ? /\S/.test(n.data) && trnHasLetters(n.data) : hasText(n)))) out.push({ parent: block, nodes: run });
      run = [];
    };
    for (let c = block.firstChild; c; c = c.nextSibling) {
      if (c.nodeType === 3) run.push(c);
      else if (c.nodeType === 1) {
        if (skipped(c) && !ATOMS.has(c.tagName)) {
          flush();
        } else if (isInlineEl(c) || ATOMS.has(c.tagName)) {
          if (!ATOMS.has(c.tagName) && hasBlockInside(c)) {
            flush();
            walk(c);
          } else {
            run.push(c);
          }
        } else {
          flush();
          walk(c);
        }
      }
    }
    flush();
  };
  walk(root);
}

function hasText(e) {
  return !ATOMS.has(e.tagName) && /\S/.test(e.textContent || '') && trnHasLetters(e.textContent || '');
}

function hasBlockInside(e) {
  for (let c = e.firstElementChild; c; c = c.nextElementSibling) {
    if (!skipped(c) && !isInlineEl(c) && !ATOMS.has(c.tagName)) return true;
    if (hasBlockInside(c)) return true;
  }
  return false;
}

// Serializes a run: text escaped, inline elements as <span id=N>, atoms as <img id=N>.
function serialize(nodes, elements) {
  let out = '';
  for (const n of nodes) {
    if (n.nodeType === 3) out += trnEscape(n.data.replace(/\s+/g, ' '));
    else if (n.nodeType === 1) {
      const id = elements.length;
      elements.push(n);
      if (ATOMS.has(n.tagName) || skipped(n)) out += `<img id="${id}">`;
      else out += `<span id="${id}">${serialize(Array.from(n.childNodes), elements)}</span>`;
    }
  }
  return out;
}

function makeSegment(raw) {
  const elements = [];
  const html = serialize(raw.nodes, elements).trim();
  if (!html || html.length > 6000) return null;
  return { parent: raw.parent, nodes: raw.nodes, elements, html, state: 'new', translated: null, saved: null };
}

function build(tree, seg, used) {
  const out = [];
  for (const t of tree) {
    if (t.text !== undefined) out.push(R(N.createTextNode, D, [t.text]));
    else if (t.id >= 0 && t.id < seg.elements.length && !used.has(t.id)) {
      const e = seg.elements[t.id];
      used.add(t.id);
      if (!t.atom && !ATOMS.has(e.tagName)) {
        const kids = build(t.children || [], seg, used);
        seg.saved.kids.push([e, Array.from(e.childNodes)]);
        while (e.firstChild) R(N.removeChild, e, [e.firstChild]);
        for (const k of kids) R(N.appendChild, e, [k]);
      }
      out.push(e);
    } else if (t.children) {
      out.push(...build(t.children, seg, used));
    }
  }
  return out;
}

function applySegment(seg, html) {
  const first = seg.nodes[0];
  if (!first || !R(N.isConnected, first, []) || first.parentNode !== seg.parent) return;
  applying = true;
  try {
    seg.saved = { nodes: seg.nodes.slice(), kids: [] };
    // A block's own dir/lang, saved once (it may hold several segments): restored by revertPage.
    if (!page.attrs.has(seg.parent)) {
      page.attrs.set(seg.parent, { dir: R(N.getAttribute, seg.parent, ['dir']), lang: R(N.getAttribute, seg.parent, ['lang']) });
    }
    const used = new Set();
    const tree = trnParse(html);
    // Leading/trailing spaces of the original run stay (they separate it from its neighbours).
    const lead = first.nodeType === 3 && /^\s/.test(first.data) ? ' ' : '';
    const lastN = seg.nodes[seg.nodes.length - 1];
    const trail = lastN.nodeType === 3 && /\s$/.test(lastN.data) ? ' ' : '';
    const fresh = build(tree, seg, used);
    // Elements the engine dropped are kept (at the end), so no link or image disappears.
    seg.elements.forEach((e, i) => {
      if (!used.has(i) && seg.nodes.includes(e)) fresh.push(e);
    });
    if (lead) fresh.unshift(R(N.createTextNode, D, [lead]));
    if (trail) fresh.push(R(N.createTextNode, D, [trail]));
    const anchor = first;
    for (const n of fresh) R(N.insertBefore, seg.parent, [n, anchor]);
    for (const n of seg.saved.nodes) if (n.parentNode === seg.parent && !fresh.includes(n)) R(N.removeChild, seg.parent, [n]);
    seg.translated = fresh;
    seg.state = 'done';
    seg.parent.__veyraTrn = true;
    if (onlySegments(seg.parent)) {
      attr(seg.parent, 'lang', page.to);
      attr(seg.parent, 'dir', page.rtl ? 'rtl' : 'ltr');
    }
  } finally {
    applying = false;
    // Mutation records are delivered later, when |applying| is false again: drop our own now.
    if (page && page.mo) page.mo.takeRecords();
  }
}

// The block holds nothing but text runs (its direction can follow the translation).
function onlySegments(e) {
  for (let c = e.firstElementChild; c; c = c.nextElementSibling) {
    if (!isInlineEl(c) && !ATOMS.has(c.tagName)) return false;
  }
  return e !== D.body && e !== R(N.documentElement, D, []);
}

function revertSegment(seg) {
  if (seg.state !== 'done' || !seg.saved) {
    seg.state = 'new';
    return;
  }
  applying = true;
  try {
    for (const [e, kids] of seg.saved.kids) {
      while (e.firstChild) R(N.removeChild, e, [e.firstChild]);
      for (const k of kids) R(N.appendChild, e, [k]);
    }
    const first = seg.translated.find((n) => n.parentNode === seg.parent);
    if (first) {
      for (const n of seg.saved.nodes) R(N.insertBefore, seg.parent, [n, first]);
      for (const n of seg.translated) if (n.parentNode === seg.parent && !seg.saved.nodes.includes(n)) R(N.removeChild, seg.parent, [n]);
    }
    delete seg.parent.__veyraTrn;
  } finally {
    applying = false;
    seg.state = 'new';
    seg.saved = null;
    seg.translated = null;
  }
}

function startPage(m) {
  if (page) stopPage();
  page = { job: m.job, from: m.from, to: m.to, rtl: !!m.rtl, segs: new Map(), byParent: new Map(), attrs: new Map(), next: 1, waiting: [],
    sentBatches: 0, done: 0, total: 0, title: null };
  page.observer = new IntersectionObserver(onIntersect, { rootMargin: '600px 0px 900px 0px' });
  page.mo = new MutationObserver(onMutation);
  scan(D.body);
  page.mo.observe(D.body, { childList: true, subtree: true, characterData: true });
  // The title too.
  if (D.title && trnHasLetters(D.title)) {
    page.title = { original: D.title };
    post({ t: 'seg', job: page.job, batch: 0, prio: 1, items: [trnEscape(D.title)] });
  }
}

function scan(root) {
  if (!root) return;
  const raws = [];
  collect(root, raws);
  for (const raw of raws) {
    const seg = makeSegment(raw);
    if (!seg) continue;
    const id = page.next++;
    seg.id = id;
    page.segs.set(id, seg);
    page.total++;
    let list = page.byParent.get(raw.parent);
    if (!list) {
      list = [];
      page.byParent.set(raw.parent, list);
      page.observer.observe(raw.parent);
    }
    list.push(id);
  }
  progress();
}

let flushTimer = 0;
function onIntersect(entries) {
  if (!page) return;
  for (const e of entries) {
    if (!e.isIntersecting) continue;
    const ids = page.byParent.get(e.target) || [];
    for (const id of ids) {
      const seg = page.segs.get(id);
      if (seg && seg.state === 'new') {
        seg.state = 'queued';
        seg.prio = e.intersectionRatio > 0 && inViewport(e.boundingClientRect) ? 1 : 2;
        page.waiting.push(id);
      }
    }
    page.observer.unobserve(e.target);
  }
  cancel(flushTimer);
  flushTimer = later(flush, 16);
}

function inViewport(r) {
  return r.bottom > 0 && r.top < W.innerHeight;
}

// Batches of up to 8 segments / 3000 characters, visible ones first.
function flush() {
  if (!page || !page.waiting.length) return;
  const ids = page.waiting.splice(0);
  ids.sort((a, b) => page.segs.get(a).prio - page.segs.get(b).prio || a - b);
  let batch = [];
  let size = 0;
  let prio = 1;
  const sendBatch = () => {
    if (!batch.length) return;
    const b = ++page.sentBatches;
    page[`b${b}`] = batch;
    post({ t: 'seg', job: page.job, batch: b, prio, items: batch.map((id) => page.segs.get(id).html) });
    batch = [];
    size = 0;
  };
  for (const id of ids) {
    const seg = page.segs.get(id);
    if (batch.length && (batch.length >= 8 || size + seg.html.length > 3000 || seg.prio !== prio)) sendBatch();
    prio = seg.prio;
    batch.push(id);
    size += seg.html.length;
  }
  sendBatch();
}

function onDone(m) {
  if (!page || m.job !== page.job) return;
  if (m.batch === 0) {
    if (page.title && m.items && m.items[0]) {
      page.title.translated = trnParse(m.items[0]).map((t) => t.text || '').join('');
      applying = true;
      D.title = page.title.translated;
      applying = false;
    }
    return;
  }
  const ids = page[`b${m.batch}`];
  delete page[`b${m.batch}`];
  if (!ids) return;
  ids.forEach((id, i) => {
    const seg = page.segs.get(id);
    if (!seg || seg.state !== 'queued') return;
    if (m.error || !m.items || typeof m.items[i] !== 'string') {
      seg.state = 'failed';
      page.failed = (page.failed || 0) + 1;
      return;
    }
    applySegment(seg, m.items[i]);
    page.done++;
  });
  progress();
}

let progressTimer = 0;
function progress() {
  cancel(progressTimer);
  progressTimer = later(() => {
    if (page) post({ t: 'pstate', job: page.job, total: page.total, done: page.done, failed: page.failed || 0 });
  }, 150);
}

let mutTimer = 0;
const added = new Set();
function onMutation(records) {
  if (applying || !page) return;
  for (const r of records) {
    if (r.type === 'childList') {
      for (const n of r.addedNodes) {
        if (n.nodeType === 1 && n !== host) added.add(n);
        else if (n.nodeType === 3 && n.parentNode) added.add(n.parentNode);
      }
    }
  }
  if (!added.size) return;
  cancel(mutTimer);
  mutTimer = later(() => {
    if (!page) return;
    const roots = Array.from(added).filter((n) => n.isConnected && !n.__veyraTrn);
    added.clear();
    // Only new content: elements inside an already translated block are left alone.
    for (const r of roots) {
      if (roots.some((o) => o !== r && o.contains(r))) continue;
      let inside = false;
      for (let p = r.parentNode; p; p = p.parentNode) if (p.__veyraTrn || page.byParent.has(p)) inside = true;
      if (!inside) scan(r);
    }
  }, 400);
}

function stopPage() {
  if (!page) return;
  page.observer.disconnect();
  page.mo.disconnect();
  cancel(flushTimer);
  page = null;
}

function revertPage() {
  if (!page) return;
  const p = page;
  stopPage();
  for (const seg of p.segs.values()) revertSegment(seg);
  applying = true;
  for (const [e, a] of p.attrs) {
    for (const k of ['dir', 'lang']) {
      if (a[k] === null) R(N.removeAttribute, e, [k]);
      else attr(e, k, a[k]);
    }
  }
  applying = false;
  if (p.title) {
    applying = true;
    D.title = p.title.original;
    applying = false;
  }
  post({ t: 'pstate', job: p.job, total: 0, done: 0, failed: 0, reverted: true });
}

// ======================================================================================================= sample

function sample() {
  try {
    const body = D.body;
    if (!body) return;
    const main = D.querySelector('main, article, [role=main]') || body;
    const text = String(main.innerText || '').slice(0, 2400);
    post({ t: 'sample', lang: docLang(), text, title: String(D.title || '').slice(0, 200) });
  } catch {}
}

// ===================================================================================================== messages

function receive(json) {
  let m;
  try {
    m = R(N.parse, JSON, [json]);
  } catch {
    return;
  }
  if (!m || typeof m !== 'object') return;
  switch (m.t) {
    case 'cfg':
      cfg = Object.assign({}, cfg, m.cfg || {});
      if (cfg.mode === 'off' && fab) hideBubble();
      break;
    case 'probe':
      if (m.ok) showFab(m.id);
      break;
    case 'bubble':
      showBubble(m);
      break;
    case 'hide':
      hideBubble();
      break;
    case 'menu': {
      // The context menu or the shortcut: translate the selection now, whatever its language.
      const s = readSelection();
      if (s) request(s, 'menu');
      break;
    }
    case 'page':
      if (m.cmd === 'start') startPage(m);
      else if (m.cmd === 'revert') revertPage();
      break;
    case 'done':
      onDone(m);
      break;
    case 'sample':
      sample();
      break;
  }
}

// ======================================================================================================= wiring

on(W, 'pointerdown', (e) => {
  if (!trusted(e)) return;
  pointerDown = true;
  if (shown && !insideBubble(e)) hideBubble();
}, true);
on(W, 'pointerup', (e) => {
  if (!trusted(e)) return;
  pointerDown = false;
  if (insideBubble(e)) return;
  if (e.button === 0) scheduleSelection(e, false);
}, true);
on(W, 'keyup', (e) => {
  if (!trusted(e)) return;
  // Keyboard selections (Shift + arrows, Ctrl+A).
  if (e.key === 'Shift' || (e.shiftKey && e.key && e.key.startsWith('Arrow')) || ((e.ctrlKey || e.metaKey) && (e.key === 'a' || e.key === 'A'))) {
    scheduleSelection(e, false);
  }
}, true);
on(W, 'keydown', (e) => {
  if (!trusted(e)) return;
  if (e.key === 'Escape' && shown) hideBubble();
}, true);
on(D, 'selectionchange', () => {
  // The pending check (selTimer) stays: selectionchange of a double click arrives after pointerup, and the check
  // reads the selection as it is when it runs.
  if (pointerDown || !shown) return;
  const sel = R(N.getSelection, W, []);
  if (!sel || R(N.isCollapsed, sel, [])) {
    // Keep the bubble while the user uses it (a click inside does not move the selection).
    if (fab) hideBubble();
  }
});
on(W, 'scroll', reposition, { capture: true, passive: true });
on(W, 'resize', reposition, { passive: true });
on(W, 'load', () => later(sample, 600), { once: true });
on(W, 'pagehide', () => {
  hideBubble();
});

post({ t: 'hello' });
return receive;
