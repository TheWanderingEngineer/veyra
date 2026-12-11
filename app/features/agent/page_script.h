// The agent's page library (AGT-011): JavaScript that tools_page.cc runs in an isolated world of a tab's main
// frame (Page.createIsolatedWorld: the page's own scripts cannot see or change it; the DOM is shared). It
// defines globalThis.__va once per world: refs (ref_N -> element, kept while the document lives), the page
// snapshot, reading, finding, and the checks before input (password / card / one-time-code fields are never
// typed into; form submits, payment pages, downloads and outside-app links are reported so the tool can ask).
//
// Split into pieces below 16 KB (MSVC's limit for one string literal); concatenated by the compiler.

#pragma once

namespace veyra::agent {

inline constexpr char kPageLib[] =
    R"JS((() => {
if (globalThis.__va) return;
const refs = new Map(), ids = new WeakMap();
let next = 1;
const refOf = e => { let r = ids.get(e); if (!r) { r = 'ref_' + next++; ids.set(e, r); refs.set(r, new WeakRef(e)); } return r; };
const el = r => {
  const w = refs.get(String(r)); const e = w && w.deref();
  if (!e || !e.isConnected) throw new Error(r + ' is not on the page any more (or never was): call page_snapshot again for fresh refs.');
  return e;
};
const clean = (s, n) => { s = String(s == null ? '' : s).replace(/\s+/g, ' ').trim(); return n && s.length > n ? s.slice(0, n - 1) + '…' : s; };
const q = s => JSON.stringify(s);
const SKIP = new Set(['SCRIPT', 'STYLE', 'NOSCRIPT', 'TEMPLATE', 'HEAD', 'META', 'LINK', 'TITLE', 'BASE']);
const INPUT_ROLE = { button: 'button', submit: 'button', reset: 'button', image: 'button', file: 'button', color: 'button',
  checkbox: 'checkbox', radio: 'radio', range: 'slider', number: 'spinbutton', search: 'searchbox', hidden: null };
const INTERACTIVE = new Set(['link', 'button', 'textbox', 'searchbox', 'checkbox', 'radio', 'combobox', 'listbox', 'option',
  'slider', 'spinbutton', 'switch', 'tab', 'menuitem', 'menuitemcheckbox', 'menuitemradio', 'treeitem', 'clickable']);
const STRUCT = new Set(['heading', 'navigation', 'main', 'form', 'dialog', 'alertdialog', 'img', 'table', 'iframe', 'video',
  'audio', 'banner', 'contentinfo', 'complementary', 'region', 'alert', 'status', 'tablist', 'menu', 'menubar', 'search']);
// Roles whose name comes from their content (others: aria-label / labelledby / title only).
const FROM_CONTENT = new Set(['link', 'button', 'heading', 'tab', 'menuitem', 'menuitemcheckbox', 'menuitemradio', 'option',
  'treeitem', 'clickable', 'switch', 'checkbox', 'radio', 'cell', 'alert', 'status']);
const role = e => {
  const r = (e.getAttribute('role') || '').trim().split(/\s+/)[0];
  if (r && r !== 'none' && r !== 'presentation' && r !== 'generic') return r;
  switch (e.tagName) {
    case 'A': case 'AREA': return e.hasAttribute('href') ? 'link' : null;
    case 'BUTTON': case 'SUMMARY': return 'button';
    case 'INPUT': { const t = (e.getAttribute('type') || 'text').toLowerCase(); return t in INPUT_ROLE ? INPUT_ROLE[t] : 'textbox'; }
    case 'TEXTAREA': return 'textbox';
    case 'SELECT': return e.multiple || e.size > 1 ? 'listbox' : 'combobox';
    case 'OPTION': return 'option';
    case 'H1': case 'H2': case 'H3': case 'H4': case 'H5': case 'H6': return 'heading';
    case 'NAV': return 'navigation';
    case 'MAIN': return 'main';
    case 'FORM': return 'form';
    case 'DIALOG': return 'dialog';
    case 'IMG': return e.getAttribute('alt') ? 'img' : null;
    case 'TABLE': return 'table';
    case 'IFRAME': return 'iframe';
    case 'VIDEO': return 'video';
    case 'AUDIO': return 'audio';
    case 'HEADER': return e.closest('main,article,section') ? null : 'banner';
    case 'FOOTER': return e.closest('main,article,section') ? null : 'contentinfo';
    case 'ASIDE': return 'complementary';
    case 'SEARCH': return 'search';
  }
  if (e.isContentEditable && !(e.parentElement && e.parentElement.isContentEditable)) return 'textbox';
  return null;
};
const labelled = e => {
  let n = e.getAttribute('aria-label');
  if (clean(n)) return clean(n, 120);
  const lb = e.getAttribute('aria-labelledby');
  if (lb) {
    n = lb.split(/\s+/).map(id => { const x = e.ownerDocument.getElementById(id); return x ? x.innerText || x.textContent : ''; }).join(' ');
    if (clean(n)) return clean(n, 120);
  }
  return '';
};
// A label's own words, without the text of the controls inside it (a <select>'s options, a field's value).
const labelText = l => {
  let out = '';
  const go = n => {
    if (n.nodeType === 3) { out += n.data + ' '; return; }
    if (n.nodeType !== 1 || /^(SELECT|INPUT|TEXTAREA|BUTTON|SCRIPT|STYLE|OPTION)$/.test(n.tagName)) return;
    for (const c of n.childNodes) go(c);
  };
  go(l);
  return out;
};
const name = (e, r) => {
  const l = labelled(e);
  if (l) return l;
  const t = e.tagName;
  if (e.labels && e.labels.length && t !== 'BUTTON') {
    const s = clean(Array.from(e.labels).map(labelText).join(' '), 120);
    if (s) return s;
  }
  if (t === 'IMG' || (t === 'INPUT' && e.type === 'image') || t === 'AREA') return clean(e.getAttribute('alt') || e.title, 120);
  if (t === 'INPUT' && ['button', 'submit', 'reset'].includes(e.type)) return clean(e.value || (e.type === 'submit' ? 'Submit' : e.type === 'reset' ? 'Reset' : ''), 120);
  if (t === 'INPUT' || t === 'TEXTAREA' || t === 'SELECT') return clean(e.title || '', 120);
  if (t === 'IFRAME') return clean(e.title || e.name || '', 120);
  if (r && FROM_CONTENT.has(r)) {
    const s = clean(e.innerText || e.textContent, 120);
    if (s) return s;
    const inner = e.querySelector('img[alt],[aria-label],svg title');
    if (inner) return clean(inner.getAttribute('alt') || inner.getAttribute('aria-label') || inner.textContent, 120);
  }
  return clean(e.title || '', 120);
};
// 'password' | 'card' | 'otp' | '' : fields agents never type into.
const fieldKind = e => {
  if (!e || e.nodeType !== 1) return '';
  const ac = (e.getAttribute('autocomplete') || '').toLowerCase();
  const nm = ((e.getAttribute('name') || '') + ' ' + (e.id || '')).toLowerCase();
  if (e.tagName === 'INPUT' && (e.getAttribute('type') || '').toLowerCase() === 'password') return 'password';
  if (/(^|\s)(current-|new-)?password(\s|$)/.test(ac)) return 'password';
  if (/(^|\s)cc-(number|csc|exp|exp-month|exp-year)(\s|$)/.test(ac) || /card.?num|cardnumber|\bcvc\b|\bcvv\b|\bcsc\b|security.?code|\biban\b/.test(nm)) return 'card';
  if (/one-time-code/.test(ac)) return 'otp';
  return '';
};
// The element at (x, y) through open shadow roots and same-origin frames.
const deepAt = (x, y) => {
  let d = document, e = null;
  for (let i = 0; i < 12; i++) {
    const h = d.elementFromPoint(x, y);
    if (!h) break;
    e = h;
    let s = h;
    while (s.shadowRoot) { const inner = s.shadowRoot.elementFromPoint(x, y); if (!inner || inner === s) break; s = inner; e = s; }
    if (e.tagName === 'IFRAME') {
      let cd = null;
      try { cd = e.contentDocument; } catch (_) {}
      if (!cd) break;
      const fr = e.getBoundingClientRect();
      x -= fr.left + e.clientLeft; y -= fr.top + e.clientTop; d = cd;
      continue;
    }
    break;
  }
  return e;
};
// a contains b, across shadow roots and frames.
const holds = (a, b) => {
  for (let n = b; n; ) {
    if (n === a) return true;
    n = n.parentNode || n.host || (n.nodeType === 9 && n.defaultView && n.defaultView.frameElement) || null;
  }
  return false;
};
// The element's box in the top viewport (frame offsets added).
const box = e => {
  const r = e.getBoundingClientRect();
  let x = r.left, y = r.top;
  for (let w = e.ownerDocument.defaultView; w && w.frameElement; w = w.parent) {
    const f = w.frameElement, fr = f.getBoundingClientRect();
    x += fr.left + f.clientLeft; y += fr.top + f.clientTop;
  }
  return { x, y, w: r.width, h: r.height };
};
)JS"
    R"JS(const describe = e => {
  if (!e) return 'nothing';
  const r = role(e) || e.tagName.toLowerCase();
  const n = name(e, role(e) || 'clickable');
  return r + (n ? ' ' + q(clean(n, 80)) : '') + ' [ref=' + refOf(e) + ']';
};
const attrs = (e, r, st) => {
  const a = [];
  const kind = fieldKind(e);
  if (r === 'heading') a.push('level=' + (+e.tagName.slice(1) || +e.getAttribute('aria-level') || 2));
  if (r === 'textbox' || r === 'searchbox' || r === 'spinbutton' || r === 'slider') {
    const t = (e.getAttribute('type') || '').toLowerCase();
    if (kind) a.push(kind === 'password' ? 'password field: agents may not type here' : kind === 'card' ? 'payment card field: agents may not type here' : 'one-time code field: agents may not type here');
    else if (t && t !== 'text' && e.tagName === 'INPUT') a.push('type=' + t);
    if (!kind && 'value' in e && e.value) a.push('value=' + q(clean(e.value, 100)));
    else if (!kind && e.isContentEditable && e.innerText) a.push('value=' + q(clean(e.innerText, 100)));
    if (e.placeholder && !name(e, r)) a.push('placeholder=' + q(clean(e.placeholder, 60)));
    if (e.required) a.push('required');
    if (e.readOnly) a.push('readonly');
  }
  if (r === 'checkbox' || r === 'radio' || r === 'switch' || r === 'menuitemcheckbox' || r === 'menuitemradio') {
    const c = 'checked' in e && e.tagName === 'INPUT' ? e.checked : e.getAttribute('aria-checked') === 'true';
    a.push(c ? 'checked' : 'unchecked');
  }
  if (r === 'combobox' && e.tagName === 'SELECT') {
    const o = e.selectedOptions && e.selectedOptions[0];
    if (o) a.push('selected=' + q(clean(o.label || o.text, 60)));
    const all = Array.from(e.options).slice(0, 15).map(x => q(clean(x.label || x.text, 40)));
    a.push('options=[' + all.join(', ') + (e.options.length > 15 ? ', … ' + e.options.length + ' in all' : '') + ']');
  }
  if (r === 'listbox' && e.tagName === 'SELECT') a.push('selected=[' + Array.from(e.selectedOptions).slice(0, 10).map(x => q(clean(x.label || x.text, 40))).join(', ') + ']');
  if (r === 'link' && e.href) a.push('href=' + q(clean(e.href, 160)));
  if (e.disabled || e.getAttribute('aria-disabled') === 'true') a.push('disabled');
  const ex = e.getAttribute('aria-expanded'); if (ex) a.push(ex === 'true' ? 'expanded' : 'collapsed');
  const pr = e.getAttribute('aria-pressed'); if (pr) a.push(pr === 'true' ? 'pressed' : 'not pressed');
  if (e.getAttribute('aria-selected') === 'true' || (r === 'option' && e.selected)) a.push('selected');
  if (r === 'iframe') a.push('contents ' + (frameDoc(e) ? 'listed below' : 'from another site: not listed, use screenshot + click x,y'));
  return a.length ? ' (' + a.join(', ') + ')' : '';
};
const frameDoc = f => { try { const d = f.contentDocument; return d && d.body ? d : null; } catch (_) { return null; } };
const childrenOf = n => {
  if (n.shadowRoot) return n.shadowRoot.childNodes;
  if (n.tagName === 'SLOT') { const a = n.assignedNodes({ flatten: true }); return a.length ? a : n.childNodes; }
  if (n.tagName === 'IFRAME') { const d = frameDoc(n); return d ? [d.body] : []; }
  return n.childNodes;
};
const BLOCK = /^(block|flex|grid|list-item|table|table-row|table-cell|flow-root)/;
// Walks the rendered tree; |visit(kind, depth, e, data)| gets 'el' (an element with a role) and 'text'.
const walk = (root, opt, visit) => {
  let nodes = 0;
  const vw = innerWidth, vh = innerHeight;
  const go = (n, depth, quiet, onScreen) => {
    if (opt.stop() || ++nodes > 40000) return;
    if (n.nodeType === 3) {
      if (!quiet && onScreen) { const t = clean(n.data); if (t) visit('text', depth, n.parentElement, t); }
      return;
    }
    if (n.nodeType !== 1 && n.nodeType !== 11) return;
    if (n.nodeType === 11) { for (const c of n.childNodes) go(c, depth, quiet, onScreen); return; }
    const e = n;
    if (SKIP.has(e.tagName)) return;
    const st = getComputedStyle(e);
    if (st.display === 'none' || st.visibility === 'hidden' || st.visibility === 'collapse') return;
    if (e.getAttribute('aria-hidden') === 'true' || e.hidden) return;
    if (e.tagName === 'svg' || e.tagName === 'SVG') {
      const l = labelled(e) || clean(e.querySelector('title') && e.querySelector('title').textContent);
      if (l && !quiet) visit('text', depth, e, '[icon: ' + l + ']');
      return;
    }
    let r = role(e);
    const tab = e.getAttribute('tabindex');
    if (!r && !quiet && (e.hasAttribute('onclick') || (tab !== null && +tab >= 0 && e !== document.body) ||
        (st.cursor === 'pointer' && e.parentElement && getComputedStyle(e.parentElement).cursor !== 'pointer'))) r = 'clickable';
    const contents = st.display === 'contents';
    let here = onScreen;
    let sized = true;
    if (!contents) {
      const b = box(e);
      sized = b.w > 0 && b.h > 0;
      here = b.x < vw && b.y < vh && b.x + b.w > 0 && b.y + b.h > 0;
      if (!opt.viewport_only) here = true;
    }
    const interactive = r && INTERACTIVE.has(r);
    let emitted = false;
    if (r && !quiet && sized && here && (interactive || (!opt.interactive_only && STRUCT.has(r)))) {
      if (!(r === 'clickable' && !name(e, r))) {
        if (BLOCK.test(st.display)) visit('break', depth);
        visit('el', depth, e, r);
        emitted = true;
      }
    }
    if (r === 'img' || r === 'combobox' || r === 'listbox' || r === 'textbox' || r === 'searchbox' || r === 'slider' || r === 'spinbutton') return;
    const quietKids = quiet || (emitted && FROM_CONTENT.has(r) && r !== 'clickable');
    const block = BLOCK.test(st.display);
    if (block) visit('break', depth);
    for (const c of childrenOf(e)) go(c, depth + (emitted ? 1 : 0), quietKids, here);
    if (block) visit('break', depth);
  };
  go(root, 0, false, true);
};
)JS"
    R"JS(const head = () => {
  const se = document.scrollingElement || document.documentElement;
  return 'Page: ' + clean(document.title, 200) + '\nURL: ' + location.href + '\nViewport: ' + innerWidth + 'x' + innerHeight +
    ' CSS px, scrolled to ' + Math.round(scrollX) + ',' + Math.round(scrollY) + ' of ' + se.scrollWidth + 'x' + se.scrollHeight + '\n';
};
const snapshot = opt => {
  const max = opt.max_chars || 40000;
  const root = opt.ref ? el(opt.ref) : document.body || document.documentElement;
  const out = [];
  let size = 0, cut = false, lastText = -1, count = 0;
  const push = (depth, s) => {
    if (cut) return;
    const line = '  '.repeat(depth) + s;
    if (size + line.length + 1 > max) { cut = true; return; }
    out.push(line); size += line.length + 1;
  };
  walk(root, { interactive_only: opt.interactive_only, viewport_only: opt.viewport_only, stop: () => cut }, (kind, depth, e, data) => {
    if (kind === 'break') { lastText = -1; return; }
    if (kind === 'text') {
      if (opt.interactive_only) return;
      if (lastText === out.length - 1 && lastText >= 0 && out[lastText].length < 600) {
        const merged = out[lastText] + ' ' + clean(data, 300);
        size += merged.length - out[lastText].length;
        out[lastText] = merged;
        if (size > max) cut = true;
      } else {
        push(depth, '- text: ' + clean(data, 300));
        lastText = out.length - 1;
      }
      return;
    }
    lastText = -1;
    const r = data;
    const n = name(e, r);
    let line = '- ' + r + (n ? ' ' + q(n) : '') + attrs(e, r, null);
    if (INTERACTIVE.has(r)) { line += ' [ref=' + refOf(e) + ']'; count++; }
    push(depth, line);
  });
  let text = head() + (opt.ref ? 'Part of the page: ' + describe(root) + '\n' : '') + '\n' + out.join('\n');
  if (cut) text += '\n\n(Snapshot cut at ' + max + ' characters. Narrow it: interactive_only, viewport_only after scrolling, or ref of a section.)';
  if (!out.length) text += '(Nothing visible' + (opt.viewport_only ? ' in the viewport' : '') + '.)';
  return { text, refs: count, cut };
};
const readPage = opt => {
  const root = opt.ref ? el(opt.ref) : document.body || document.documentElement;
  let text = (root.innerText || '').replace(/[ \t]+\n/g, '\n').replace(/\n{3,}/g, '\n\n').trim();
  const total = text.length, off = Math.max(0, opt.offset || 0), max = opt.max_chars || 20000;
  text = text.slice(off, off + max);
  const r = { title: clean(document.title, 200), url: location.href, text, total_chars: total, offset: off };
  if (off + max < total) r.next_offset = off + max;
  if (opt.include_links) {
    const seen = new Set(), links = [];
    for (const a of root.querySelectorAll('a[href]')) {
      if (links.length >= 300) break;
      const h = a.href;
      if (!/^https?:/i.test(h) || seen.has(h)) continue;
      seen.add(h);
      links.push({ text: clean(a.innerText || a.getAttribute('aria-label') || a.title, 100), href: clean(h, 300), ref: refOf(a) });
    }
    r.links = links;
  }
  return r;
};
const find = opt => {
  const limit = opt.limit || 20, out = [];
  if (opt.selector) {
    let list;
    try { list = document.querySelectorAll(opt.selector); } catch (e) { throw new Error('Invalid CSS selector: ' + e.message); }
    for (const e of list) {
      if (out.length >= limit) break;
      const b = box(e);
      out.push(describe(e) + (b.w > 0 && b.h > 0 ? '' : ' (not visible)'));
    }
    return { matches: out, total: list.length };
  }
  const needle = String(opt.query || '').toLowerCase();
  let total = 0;
  walk(document.body || document.documentElement, { stop: () => false }, (kind, depth, e, data) => {
    if (kind === 'break' || !e) return;
    if (kind === 'el') {
      const n = name(e, data) + ' ' + (('value' in e && !fieldKind(e) && typeof e.value === 'string') ? e.value : '') + ' ' + (e.getAttribute('placeholder') || '');
      if (n.toLowerCase().includes(needle)) { total++; if (out.length < limit) out.push('- ' + data + ' ' + q(clean(name(e, data), 100)) + attrs(e, data) + ' [ref=' + refOf(e) + ']'); }
      return;
    }
    const t = String(data), i = t.toLowerCase().indexOf(needle);
    if (i >= 0) {
      total++;
      if (out.length < limit) out.push('- text: ' + q(clean(t.slice(Math.max(0, i - 60), i + needle.length + 60), 160)) + ' in ' + describe(e));
    }
  });
  return { matches: out, total };
};
const findText = opt => {
  const text = (document.body ? document.body.innerText : '') || '';
  const lower = text.toLowerCase(), needle = String(opt.text).toLowerCase(), out = [];
  let i = 0, count = 0;
  while ((i = lower.indexOf(needle, i)) >= 0) {
    count++;
    if (out.length < (opt.limit || 10)) out.push(clean(text.slice(Math.max(0, i - 80), i + needle.length + 80), 200));
    i += Math.max(1, needle.length);
  }
  return { count, matches: out };
};
)JS"
    R"JS(// What a click / Enter on |e| would do that needs the user's OK ('' if nothing).
const risk = e => {
  if (!e) return '';
  const a = e.closest ? e.closest('a[href]') : null;
  if (a) {
    const p = (a.protocol || '').toLowerCase();
    if (p && p !== 'http:' && p !== 'https:' && p !== 'javascript:') return 'block:This link opens another app (' + p + '): agents may not follow it.';
    if (a.hasAttribute('download') || /\.(exe|msi|dmg|pkg|zip|7z|rar|apk|bat|cmd|ps1|sh|iso|jar|scr)(\?|#|$)/i.test(a.pathname)) return 'Download a file from ' + location.host + ' (' + clean(a.pathname.split('/').pop() || a.href, 80) + ')';
  }
  if (e.tagName === 'INPUT' && (e.getAttribute('type') || '').toLowerCase() === 'file') return 'block:File pickers are not available to agents.';
  if (e.tagName === 'LABEL' && e.control && (e.control.getAttribute('type') || '').toLowerCase() === 'file') return 'block:File pickers are not available to agents.';
  const label = clean(name(e, role(e) || 'clickable') + ' ' + (e.tagName === 'INPUT' ? e.value || '' : ''), 80);
  const form = e.form || (e.closest ? e.closest('form') : null);
  const t = (e.getAttribute('type') || '').toLowerCase();
  const submit = (e.tagName === 'BUTTON' && (t === 'submit' || t === '') && !!form) || (e.tagName === 'INPUT' && (t === 'submit' || t === 'image'));
  const pay = /checkout|payment|\/pay(\/|\b)|billing|purchase/i.test(location.pathname + location.search) ||
    !!document.querySelector('input[autocomplete^="cc-"],input[name*="cardnumber" i],input[name*="card_number" i]');
  if (/\b(buy|pay|purchase|place (your )?order|order now|complete order|checkout|check out|subscribe|donate|transfer|send money|confirm payment|delete (my |your )?account|close (my |your )?account)\b/i.test(label))
    return 'Click ' + q(label) + ' on ' + location.host;
  if (pay && (submit || /\b(pay|order|confirm|complete|submit|continue|next)\b/i.test(label))) return 'Click ' + q(label) + ' on a payment page (' + location.host + ')';
  if (submit && form && form.querySelector('input[type=password]')) return 'Submit a sign-in form on ' + location.host + ' (' + q(label) + ')';
  if (submit && form && (form.getAttribute('method') || 'get').toLowerCase() === 'post') return 'Submit a form on ' + location.host + ' (' + q(label) + ')';
  return '';
};
// A frame from another site (not readable): payment widgets (card fields, pay buttons) live in such frames.
const xframe = e => e && e.tagName === 'IFRAME' && !frameDoc(e);
const frameRisk = e => {
  const src = (e.getAttribute('src') || '') + ' ' + (e.title || '') + ' ' + (e.name || '');
  const pay = /stripe|paypal|braintree|adyen|checkout|klarna|square|apple ?pay|google ?pay|payment|card/i.test(src) ||
    /checkout|payment|\/pay(\/|\b)|billing|purchase/i.test(location.pathname + location.search);
  return pay ? 'Act inside a payment frame from another site on ' + location.host : '';
};
const active = () => { let a = document.activeElement; while (a && a.shadowRoot && a.shadowRoot.activeElement) a = a.shadowRoot.activeElement;
  while (a && a.tagName === 'IFRAME') { const d = frameDoc(a); if (!d || !d.activeElement) break; a = d.activeElement; } return a; };
const editable = e => e && ((e.tagName === 'INPUT' && !INPUT_ROLE.hasOwnProperty((e.getAttribute('type') || 'text').toLowerCase())) ||
  (e.tagName === 'INPUT' && ['search', 'number'].includes((e.getAttribute('type') || '').toLowerCase())) || e.tagName === 'TEXTAREA' || e.isContentEditable);
globalThis.__va = {
  snapshot, readPage, find, findText,
  head: () => head(),
  // Scrolls |ref| into view; its center in the viewport and what is on top there.
  target: opt => {
    let e;
    if (opt.ref) {
      e = el(opt.ref);
      e.scrollIntoView({ block: 'center', inline: 'center', behavior: 'instant' });
      const b = box(e);
      if (!(b.w > 0 && b.h > 0)) return { error: describe(e) + ' has no size on screen (hidden?). Take a new page_snapshot.' };
      const x = b.x + b.w / 2, y = b.y + b.h / 2;
      const top = deepAt(x, y);
      const covered = top && !holds(e, top) && !holds(top, e) ? describe(top) : '';
      return { x, y, what: describe(e), covered, risk: opt.check_risk ? (xframe(e) ? frameRisk(e) : risk(e)) : '' };
    }
    e = deepAt(opt.x, opt.y);
    if (!e) return { error: 'Nothing at ' + opt.x + ',' + opt.y + ' (outside the viewport ' + innerWidth + 'x' + innerHeight + '?)' };
    return { x: opt.x, y: opt.y, what: describe(e), covered: '', risk: opt.check_risk ? (xframe(e) ? frameRisk(e) : risk(e)) : '' };
  },
  // Focuses the field for typing (ref, or the focused element); refuses password / card / code fields.
  focus: opt => {
    const e = opt.ref ? el(opt.ref) : active();
    if (!e || e === document.body) return { error: 'No field is focused: pass ref (from page_snapshot) of the field to type into.' };
    const kind = fieldKind(e);
    if (kind) return { refused: kind, what: describe(e) };
    if (!editable(e)) return { error: describe(e) + ' is not a text field. Use click, select_option or press_key for it.' };
    if (e.disabled || e.readOnly) return { error: describe(e) + ' is disabled or read-only.' };
    e.scrollIntoView({ block: 'center', inline: 'nearest', behavior: 'instant' });
    e.focus({ preventScroll: true });
    if (opt.clear) {
      if (typeof e.select === 'function' && 'value' in e) e.select();
      else { const s = e.ownerDocument.getSelection(); s.selectAllChildren(e); }
    } else if ('value' in e && typeof e.setSelectionRange === 'function') {
      try { const n = e.value.length; e.setSelectionRange(n, n); } catch (_) {}
    }
    const ok = active() === e;
    return { what: describe(e), focused: ok, risk_enter: risk(e.form ? (e.form.querySelector('[type=submit],button:not([type])') || e) : e) };
  },
  // After typing: the field's value length (never the value of a protected field).
  typed: opt => { const e = opt.ref ? el(opt.ref) : active(); if (!e) return {}; const v = 'value' in e ? e.value : e.innerText || ''; return { length: v.length, what: describe(e), kind: fieldKind(e) }; },
  // The focused element (before keys): its kind and what Enter would do.
  focused: () => { const e = active(); if (!e || e === document.body) return { what: 'the page' };
    // Keys typed into a frame from another site land in a field Veyra cannot see: refused (it may be a card field).
    if (xframe(e)) return { what: describe(e), kind: 'frame from another site', risk_enter: frameRisk(e) || 'Press Enter inside a frame from another site on ' + location.host };
    return { what: describe(e), kind: fieldKind(e),
    risk_enter: (e.form ? risk(e.form.querySelector('[type=submit],button:not([type])') || e) : '') || ((e.tagName === 'BUTTON' || e.tagName === 'A') ? risk(e) : '') }; },
  select: opt => {
    const e = el(opt.ref);
    if (e.tagName !== 'SELECT') return { error: describe(e) + ' is not a <select>. For custom drop-downs: click it, then click the option.' };
    const want = opt.values.map(String), picked = [];
    for (const o of e.options) {
      const hit = want.includes(o.value) || want.includes(clean(o.label)) || want.includes(clean(o.text));
      if (e.multiple) o.selected = hit; else if (hit && !picked.length) o.selected = true;
      if (hit && (e.multiple || picked.length === 0)) picked.push(clean(o.label || o.text, 80));
    }
    if (!picked.length) return { error: 'No option of ' + describe(e) + ' matches ' + q(want) + '. Options: ' + Array.from(e.options).slice(0, 30).map(o => q(clean(o.label || o.text, 40))).join(', ') };
    e.dispatchEvent(new Event('input', { bubbles: true }));
    e.dispatchEvent(new Event('change', { bubbles: true }));
    return { selected: picked, what: describe(e) };
  },
  scrollInfo: () => { const se = document.scrollingElement || document.documentElement; return { scroll_x: Math.round(scrollX), scroll_y: Math.round(scrollY),
    page_width: se.scrollWidth, page_height: se.scrollHeight, viewport_width: innerWidth, viewport_height: innerHeight,
    at_bottom: Math.ceil(scrollY + innerHeight) >= se.scrollHeight - 2, dpr: devicePixelRatio }; },
  scrollTo: opt => { const e = el(opt.ref); e.scrollIntoView({ block: 'center', inline: 'nearest', behavior: 'instant' }); return { what: describe(e) }; },
  rect: opt => { const e = el(opt.ref); e.scrollIntoView({ block: 'center', inline: 'nearest', behavior: 'instant' }); const b = box(e);
    return { x: b.x + scrollX, y: b.y + scrollY, w: b.w, h: b.h, vx: b.x, vy: b.y, what: describe(e) }; },
  check: opt => {
    const body = (document.body && document.body.innerText || '').toLowerCase();
    if (opt.text && !body.includes(String(opt.text).toLowerCase())) return false;
    if (opt.text_gone && body.includes(String(opt.text_gone).toLowerCase())) return false;
    if (opt.selector) { let m = null; try { m = document.querySelector(opt.selector); } catch (e) { throw new Error('Invalid CSS selector: ' + e.message); } if (!m) return false; }
    if (opt.load && document.readyState !== 'complete') return false;
    return true;
  },
  info: () => {
    const f = active();
    return { title: clean(document.title, 200), url: location.href, ready_state: document.readyState,
      forms: document.forms.length, password_fields: document.querySelectorAll('input[type=password]').length,
      focused: f && f !== document.body ? describe(f) : '', selection: clean(String(getSelection() || ''), 300) };
  },
};
})();)JS";

}  // namespace veyra::agent
