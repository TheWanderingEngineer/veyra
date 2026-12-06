// Veyra Shields content agent (SHLD-001 cosmetic filtering, SHLD-006 procedural and generic
// filters, SHLD-007 element picker support). Veyra's own code.
//
// app/features/shields/shields_renderer.cc evaluates this file in the page's main world at
// document start (CefRenderProcessHandler::OnContextCreated), before any page script, and calls the
// resulting function with:
//   send(json)  native function: posts one message to the browser process (this frame only)
// It returns { receive(json), picker } for the C++ side; nothing is put on page globals. Every
// built-in it uses is captured here, before the page can replace it.
//
// Browser -> agent messages ({t: ...}):
//   cosmetic  {hide:[selectors], procedural:[filters], exceptions:[...], generichide, rules:[...]}
//   hide      {selectors:[...]}            generic class/id rules matching what the agent sent
//   off       {}                           Shields are off here: stop
//   addHide / removeHide {selector}       picker rules added or undone
//   perf      {}                           report timing stats (tests)
// Agent -> browser:
//   hello     {}                           at start: asks for the frame's cosmetic data
//   ids       {classes:[...], ids:[...], exceptions:[...]}   new classes/ids seen in the DOM
//   perf      {...}
(function veyraShieldsAgent(send) {
  'use strict';
  const W = self;
  const doc = W.document;
  const R = W.Reflect;
  const apply = R.apply;
  const O = W.Object;
  const gopd = O.getOwnPropertyDescriptor;
  const getter = (proto, name) => {
    const d = gopd(proto, name);
    return d && d.get;
  };
  const JSONstringify = W.JSON.stringify;
  const JSONparse = W.JSON.parse;
  const MO = W.MutationObserver;
  const moObserve = MO.prototype.observe;
  const moTake = MO.prototype.takeRecords;
  const D = W.Document.prototype;
  const E = W.Element.prototype;
  const N = W.Node.prototype;
  const docQsa = D.querySelectorAll;
  const elQsa = E.querySelectorAll;
  const elMatches = E.matches;
  const elClosest = E.closest;
  const getAttribute = E.getAttribute;
  const setAttribute = E.setAttribute;
  const removeAttribute = E.removeAttribute;
  const hasAttribute = E.hasAttribute;
  const getAttributeNames = E.getAttributeNames;
  const elRemove = E.remove;
  const parentElementGet = getter(N, 'parentElement');
  const firstElementChildGet = getter(E, 'firstElementChild');
  const textContentGet = getter(N, 'textContent');
  const nodeTypeGet = getter(N, 'nodeType');
  const isConnectedGet = getter(N, 'isConnected');
  const documentElementGet = getter(D, 'documentElement');
  const readyStateGet = getter(D, 'readyState');
  const adopted = gopd(D, 'adoptedStyleSheets');
  const Sheet = W.CSSStyleSheet;
  const replaceSync = Sheet.prototype.replaceSync;
  const insertRule = Sheet.prototype.insertRule;
  const cssRulesGet = getter(Sheet.prototype, 'cssRules');
  const getComputedStyle = W.getComputedStyle;
  const getPropertyValue = W.CSSStyleDeclaration.prototype.getPropertyValue;
  const evaluate = D.evaluate;
  const snapshotItem = W.XPathResult.prototype.snapshotItem;
  const snapshotLengthGet = getter(W.XPathResult.prototype, 'snapshotLength');
  const addEventListener = W.EventTarget.prototype.addEventListener;
  const composedPath = W.Event.prototype.composedPath;
  const stopImmediatePropagation = W.Event.prototype.stopImmediatePropagation;
  const preventDefault = W.Event.prototype.preventDefault;
  const setTimeout = W.setTimeout;
  const clearTimeout = W.clearTimeout;
  const perfNow = W.Performance.prototype.now;
  const perf = W.performance;
  const now = () => apply(perfNow, perf, []);
  const RegExpCtor = W.RegExp;
  const reTest = RegExpCtor.prototype.test;
  const ArrayFrom = W.Array.from;
  const Sett = W.Set;
  const setHas = Sett.prototype.has;
  const setAdd = Sett.prototype.add;
  const Mapp = W.Map;
  const strSplit = W.String.prototype.split;
  const strTrim = W.String.prototype.trim;
  const strIndexOf = W.String.prototype.indexOf;
  const strSlice = W.String.prototype.slice;
  const mathRandom = W.Math.random;
  const locationHrefGet = getter(W.Location.prototype, 'href') || null;
  const loc = W.location;
  const pathOf = () => {
    try {
      return loc.pathname + loc.search;
    } catch (e) {
      return '';
    }
  };

  const post = (msg) => {
    try {
      send(apply(JSONstringify, W.JSON, [msg]));
    } catch (e) {}
  };

  // ---- one stylesheet (constructed, adopted by the document) -------------------------------
  const sheet = new Sheet();
  let sheetText = '';
  // Marker attribute for procedural matches: random per document, so a page cannot style or
  // target it by a fixed name.
  const marker = 'data-v' + apply(strSlice, (apply(mathRandom, W.Math, []) * 1e9 + 1e9).toString(36), [0, 6]);
  let styleRules = 0;
  const ensureAdopted = () => {
    if (!adopted || !adopted.get) return;
    try {
      const list = apply(adopted.get, doc, []);
      for (let i = 0; i < list.length; i++) if (list[i] === sheet) return;
      apply(adopted.set, doc, [[...list, sheet]]);
    } catch (e) {}
  };
  const addCss = (css) => {
    sheetText += css;
    // Rules one by one: an invalid selector drops only its own rule.
    try {
      const rules = apply(cssRulesGet, sheet, []);
      apply(insertRule, sheet, [css, rules.length]);
    } catch (e) {}
    ensureAdopted();
  };
  const hideCss = (sel) => sel + '{display:none!important}';
  // Hide selectors, many at once (replaceSync drops invalid rules one by one).
  const addHideList = (selectors) => {
    if (!selectors.length) return;
    let css = '';
    for (const s of selectors) css += hideCss(s) + '\n';
    sheetText += css;
    try {
      apply(replaceSync, sheet, [sheetText]);
    } catch (e) {}
    ensureAdopted();
  };
  const rebuildSheet = () => {
    try {
      apply(replaceSync, sheet, [sheetText]);
    } catch (e) {}
    ensureAdopted();
  };

  // ---- state ---------------------------------------------------------------------------------
  let off = false;
  let ready = false;            // The browser's cosmetic data arrived.
  let generichide = false;
  let exceptions = [];
  let procedural = [];          // Compiled procedural filters.
  const hidden = new Sett();    // Hide selectors applied (strings).
  const seenClasses = new Sett();
  const seenIds = new Sett();
  let pendingClasses = [];
  let pendingIds = [];
  let queue = [];               // Elements added since the last flush.
  let flushTimer = 0;
  let lastFlush = -1e9;
  let mutated = false;
  const stats = { batches: 0, totalMs: 0, maxMs: 0, durations: [], procMs: 0, procHidden: 0,
                  procRemoved: 0, genericSelectors: 0, idsSent: 0, elements: 0 };
  const THROTTLE_MS = 100;
  const MAX_ELEMENTS_PER_FLUSH = 4000;
  const PROCEDURAL_BUDGET_MS = 50;  // Per flush; the rest waits for the next one.

  const collect = (el) => {
    const cls = apply(getAttribute, el, ['class']);
    if (cls) {
      const parts = apply(strSplit, cls, [/\s+/]);
      for (const c of parts) {
        if (c && !apply(setHas, seenClasses, [c])) {
          apply(setAdd, seenClasses, [c]);
          pendingClasses.push(c);
        }
      }
    }
    const id = apply(getAttribute, el, ['id']);
    if (id && !apply(setHas, seenIds, [id])) {
      apply(setAdd, seenIds, [id]);
      pendingIds.push(id);
    }
  };

  const flush = () => {
    flushTimer = 0;
    if (off) return;
    const start = now();
    lastFlush = start;
    let n = 0;
    if (!generichide) {
      while (queue.length && n < MAX_ELEMENTS_PER_FLUSH) {
        const el = queue.pop();
        n++;
        collect(el);
        if (apply(firstElementChildGet, el, [])) {
          const list = apply(elQsa, el, ['[class],[id]']);
          for (let i = 0; i < list.length && n < MAX_ELEMENTS_PER_FLUSH * 4; i++, n++) collect(list[i]);
        }
      }
      if (pendingClasses.length || pendingIds.length) {
        stats.idsSent += pendingClasses.length + pendingIds.length;
        if (ready) {
          post({ t: 'ids', classes: pendingClasses, ids: pendingIds, exceptions });
          pendingClasses = [];
          pendingIds = [];
        }
      }
    } else {
      queue = [];
    }
    stats.elements += n;
    if (procedural.length && mutated) {
      mutated = false;
      runProcedural();
    }
    ensureAdopted();
    const ms = now() - start;
    stats.batches++;
    stats.totalMs += ms;
    if (ms > stats.maxMs) stats.maxMs = ms;
    if (stats.durations.length < 2000) stats.durations.push(ms);
    if (queue.length) schedule();
  };
  const schedule = () => {
    if (flushTimer || off) return;
    const wait = lastFlush + THROTTLE_MS - now();
    flushTimer = apply(setTimeout, W, [flush, wait > 0 ? wait : 0]);
  };

  const observer = new MO((records) => {
    if (off) return;
    for (const r of records) {
      if (r.type === 'childList') {
        const added = r.addedNodes;
        for (let i = 0; i < added.length; i++) {
          const node = added[i];
          if (apply(nodeTypeGet, node, []) === 1) queue.push(node);
        }
      } else if (r.type === 'attributes') {
        queue.push(r.target);
      }
    }
    mutated = true;
    schedule();
  });
  const startObserving = () => {
    try {
      apply(moObserve, observer, [doc, { childList: true, subtree: true, attributes: true,
                                         attributeFilter: ['class', 'id'] }]);
    } catch (e) {}
  };

  // ---- procedural filters (adblock-rust's procedural JSON) -------------------------------------
  const toRegex = (arg) => {
    const m = /^\/(.+)\/([imsu]*)$/.exec(arg);
    if (m) {
      try {
        return new RegExpCtor(m[1], m[2]);
      } catch (e) {
        return null;
      }
    }
    return new RegExpCtor(arg.replace(/[.*+?^${}()|[\]\\]/g, '\\$&'));
  };
  const test = (re, s) => apply(reTest, re, [s]);
  // "name"="value" / name="value" / "/re/"="/re/"
  const parseAttr = (arg) => {
    const m = /^\s*("?)(.+?)\1\s*(?:=\s*"(.*)")?\s*$/.exec(arg);
    if (!m) return null;
    return { name: toRegex(m[2]), value: m[3] === undefined ? null : toRegex(m[3]) };
  };
  const parseCss = (arg) => {
    const i = apply(strIndexOf, arg, [':']);
    if (i < 0) return null;
    const prop = apply(strTrim, apply(strSlice, arg, [0, i]), []);
    const value = apply(strTrim, apply(strSlice, arg, [i + 1]), []);
    return { prop, value: toRegex(value) };
  };
  const compileOp = (op) => {
    const arg = String(op.arg);
    switch (op.type) {
      case 'css-selector':
        return { k: 'css', arg: apply(strTrim, arg, []) };
      case 'has-text': {
        const re = toRegex(arg);
        return re && { k: 'text', re };
      }
      case 'min-text-length':
        return { k: 'minlen', n: +arg || 0 };
      case 'matches-attr': {
        const a = parseAttr(arg);
        return a && { k: 'attr', a };
      }
      case 'matches-css':
      case 'matches-css-before':
      case 'matches-css-after': {
        const c = parseCss(arg);
        const pseudo = op.type === 'matches-css' ? null : op.type === 'matches-css-before' ? '::before' : '::after';
        return c && { k: 'mcss', c, pseudo };
      }
      case 'matches-path': {
        const re = toRegex(arg);
        return re && { k: 'path', re };
      }
      case 'upward': {
        const n = +arg;
        return n >= 1 && n < 256 && (n | 0) === n ? { k: 'up', n } : { k: 'upsel', sel: arg };
      }
      case 'xpath':
        return { k: 'xpath', arg };
      default:
        return null;  // Unknown operator: the filter is dropped.
    }
  };
  const compile = (f) => {
    if (!f || !f.selector || !f.selector.length) return null;
    const ops = [];
    for (const op of f.selector) {
      const c = compileOp(op);
      if (!c) return null;
      ops.push(c);
    }
    let action = { k: 'hide' };
    if (f.action) {
      const a = f.action;
      if (a.type === 'remove') action = { k: 'remove' };
      else if (a.type === 'style') action = { k: 'style', css: String(a.arg) };
      else if (a.type === 'remove-attr') action = { k: 'rmattr', re: toRegex(String(a.arg)) };
      else if (a.type === 'remove-class') action = { k: 'rmclass', re: toRegex(String(a.arg)) };
      else return null;
    }
    return { ops, action, applied: new W.WeakSet(), styleToken: '' };
  };
  const qsaFrom = (root, sel) => {
    try {
      return root === doc ? apply(docQsa, doc, [sel]) : apply(elQsa, root, [sel]);
    } catch (e) {
      return [];
    }
  };
  const runOps = (ops) => {
    let nodes = null;  // null: the document.
    for (let i = 0; i < ops.length; i++) {
      const op = ops[i];
      const out = [];
      const input = nodes === null ? [doc] : nodes;
      for (const node of input) {
        switch (op.k) {
          case 'css': {
            let list;
            if (node === doc) {
              list = qsaFrom(doc, op.arg);
            } else {
              const c = op.arg[0];
              if (c === '+' || c === '~') {
                const parent = apply(parentElementGet, node, []);
                if (!parent) break;
                const idx = ArrayFrom(parent.children).indexOf(node) + 1;
                list = qsaFrom(parent, ':scope > :nth-child(' + idx + ') ' + op.arg);
              } else {
                list = qsaFrom(node, ':scope ' + op.arg);
              }
            }
            for (let j = 0; j < list.length; j++) out.push(list[j]);
            break;
          }
          case 'text':
            if (node !== doc && test(op.re, apply(textContentGet, node, []) || '')) out.push(node);
            break;
          case 'minlen':
            if (node !== doc && (apply(textContentGet, node, []) || '').length >= op.n) out.push(node);
            break;
          case 'attr':
            if (node !== doc) {
              for (const name of apply(getAttributeNames, node, [])) {
                if (!test(op.a.name, name)) continue;
                if (op.a.value === null || test(op.a.value, apply(getAttribute, node, [name]) || '')) {
                  out.push(node);
                  break;
                }
              }
            }
            break;
          case 'mcss':
            if (node !== doc) {
              const st = apply(getComputedStyle, W, [node, op.pseudo]);
              if (test(op.c.value, apply(getPropertyValue, st, [op.c.prop]))) out.push(node);
            }
            break;
          case 'path':
            if (test(op.re, pathOf())) out.push(node);
            break;
          case 'up': {
            let p = node === doc ? null : node;
            for (let k = 0; p && k < op.n; k++) p = apply(parentElementGet, p, []);
            if (p) out.push(p);
            break;
          }
          case 'upsel': {
            const parent = node === doc ? null : apply(parentElementGet, node, []);
            let p = null;
            try {
              p = parent && apply(elClosest, parent, [op.sel]);
            } catch (e) {}
            if (p) out.push(p);
            break;
          }
          case 'xpath': {
            try {
              const r = apply(evaluate, doc, [op.arg, node, null, 7 /* ORDERED_NODE_SNAPSHOT_TYPE */, null]);
              const len = apply(snapshotLengthGet, r, []);
              for (let j = 0; j < len; j++) {
                const n2 = apply(snapshotItem, r, [j]);
                if (apply(nodeTypeGet, n2, []) === 1) out.push(n2);
              }
            } catch (e) {}
            break;
          }
        }
      }
      nodes = out;
      if (!nodes.length) return nodes;
    }
    return nodes === null ? [] : nodes;
  };
  let styleCounter = 0;
  const withImportant = (css) => {
    let out = '';
    for (const decl of apply(strSplit, css, [';'])) {
      const d = apply(strTrim, decl, []);
      if (!d) continue;
      out += /!\s*important$/i.test(d) ? d + ';' : d + '!important;';
    }
    return out;
  };
  const runProcedural = () => {
    const start = now();
    for (const f of procedural) {
      if (now() - start > PROCEDURAL_BUDGET_MS) {
        mutated = true;  // Continue next flush.
        break;
      }
      let nodes;
      try {
        nodes = runOps(f.ops);
      } catch (e) {
        continue;
      }
      for (const node of nodes) {
        if (f.applied.has(node) && f.action.k !== 'rmattr' && f.action.k !== 'rmclass') continue;
        f.applied.add(node);
        try {
          switch (f.action.k) {
            case 'hide':
              apply(setAttribute, node, [marker, '']);
              stats.procHidden++;
              break;
            case 'remove':
              apply(elRemove, node, []);
              stats.procRemoved++;
              break;
            case 'style': {
              if (!f.styleToken) {
                f.styleToken = 's' + ++styleCounter;
                addCss('[' + marker + '~="' + f.styleToken + '"]{' + withImportant(f.action.css) + '}');
              }
              const cur = apply(getAttribute, node, [marker]) || '';
              apply(setAttribute, node, [marker, cur ? cur + ' ' + f.styleToken : f.styleToken]);
              break;
            }
            case 'rmattr':
              for (const name of apply(getAttributeNames, node, [])) {
                if (name !== marker && test(f.action.re, name)) apply(removeAttribute, node, [name]);
              }
              break;
            case 'rmclass': {
              const cls = apply(getAttribute, node, ['class']);
              if (!cls) break;
              const keep = [];
              for (const c of apply(strSplit, cls, [/\s+/])) if (c && !test(f.action.re, c)) keep.push(c);
              apply(setAttribute, node, ['class', keep.join(' ')]);
              break;
            }
          }
        } catch (e) {}
      }
    }
    stats.procMs += now() - start;
  };

  // ---- browser messages ----------------------------------------------------------------------
  const onCosmetic = (m) => {
    ready = true;
    generichide = !!m.generichide;
    exceptions = m.exceptions || [];
    const fresh = [];
    for (const s of m.hide || []) {
      if (!apply(setHas, hidden, [s])) {
        apply(setAdd, hidden, [s]);
        fresh.push(s);
      }
    }
    addHideList(fresh);
    addCss('[' + marker + '=""]{display:none!important}');
    for (const raw of m.procedural || []) {
      let f = raw;
      if (typeof raw === 'string') {
        try {
          f = apply(JSONparse, W.JSON, [raw]);
        } catch (e) {
          continue;
        }
      }
      const c = compile(f);
      if (c) procedural.push(c);
    }
    mutated = true;
    if (!generichide && apply(documentElementGet, doc, [])) queue.push(apply(documentElementGet, doc, []));
    schedule();
  };
  const receive = (json) => {
    let m;
    try {
      m = apply(JSONparse, W.JSON, [json]);
    } catch (e) {
      return;
    }
    if (!m || typeof m.t !== 'string') return;
    switch (m.t) {
      case 'cosmetic':
        onCosmetic(m);
        break;
      case 'hide': {
        const fresh = [];
        for (const s of m.selectors || []) {
          if (!apply(setHas, hidden, [s])) {
            apply(setAdd, hidden, [s]);
            fresh.push(s);
          }
        }
        stats.genericSelectors += fresh.length;
        for (const s of fresh) addCss(hideCss(s));
        break;
      }
      case 'addHide':
        if (typeof m.selector === 'string' && !apply(setHas, hidden, [m.selector])) {
          apply(setAdd, hidden, [m.selector]);
          addCss(hideCss(m.selector));
        }
        break;
      case 'removeHide':
        if (typeof m.selector === 'string' && apply(setHas, hidden, [m.selector])) {
          hidden.delete(m.selector);
          sheetText = sheetText.split(hideCss(m.selector) + '\n').join('').split(hideCss(m.selector)).join('');
          rebuildSheet();
        }
        break;
      case 'off':
        off = true;
        try {
          observer.disconnect();
        } catch (e) {}
        try {
          apply(replaceSync, sheet, ['']);
        } catch (e) {}
        break;
      case 'perf': {
        const d = stats.durations.slice().sort((a, b) => a - b);
        const pct = (p) => (d.length ? d[Math.min(d.length - 1, Math.floor(d.length * p))] : 0);
        post({ t: 'perf', batches: stats.batches, totalMs: stats.totalMs, maxMs: stats.maxMs,
               p50: pct(0.5), p95: pct(0.95), procMs: stats.procMs, procHidden: stats.procHidden,
               procRemoved: stats.procRemoved, genericSelectors: stats.genericSelectors,
               idsSent: stats.idsSent, elements: stats.elements, hideRules: hidden.size,
               procedural: procedural.length });
        break;
      }
    }
  };

  // ---- event gate for the element picker -------------------------------------------------
  // Registered before any page script, so these window capture listeners run first: while the
  // picker is active they stop the event before the page sees it. Otherwise they do nothing.
  let gate = null;          // Picker handler (set by picker.js through `picker.setGate`).
  let lastContext = null;   // { el, time } of the last real right click (the picker preselects it).
  const gateTypes = ['mousemove', 'mouseover', 'mouseout', 'mousedown', 'mouseup', 'click', 'dblclick',
                     'auxclick', 'contextmenu', 'pointerdown', 'pointerup', 'pointermove', 'keydown',
                     'keyup', 'keypress'];
  for (const type of gateTypes) {
    apply(addEventListener, W, [type, (e) => {
      if (type === 'contextmenu' && e.isTrusted) {
        const path = apply(composedPath, e, []);
        lastContext = { el: path && path[0], time: now() };
      }
      if (gate) {
        try {
          gate(e);
        } catch (x) {}
      }
    }, true]);
  }

  const picker = {
    marker,
    now,
    post,
    lastContext: () => (lastContext && now() - lastContext.time < 10000 ? lastContext.el : null),
    setGate: (fn) => {
      gate = typeof fn === 'function' ? fn : null;
    },
    stop: (e) => {
      apply(stopImmediatePropagation, e, []);
      if (e.cancelable) apply(preventDefault, e, []);
    },
    path: (e) => apply(composedPath, e, []),
    // Preview: a temporary hide rule (string) or null.
    preview: (() => {
      let sel = null;
      return (selector) => {
        if (sel !== null) {
          sheetText = sheetText.split(hideCss(sel) + '\n').join('');
          sel = null;
        }
        if (selector) {
          sel = selector;
          sheetText += hideCss(selector) + '\n';
        }
        rebuildSheet();
      };
    })(),
    hidden: () => ArrayFrom(hidden),
  };

  startObserving();
  post({ t: 'hello' });
  return { receive, picker };
})
