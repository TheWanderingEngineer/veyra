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
//   defuse    {}                           a blocked pop-up came from the last press's overlay
//   popups    {on: false}                  pop-ups are allowed on this site: no pop-up guard
// Agent -> browser:
//   hello     {}                           at start: asks for the frame's cosmetic data
//   ids       {classes:[...], ids:[...], exceptions:[...]}   new classes/ids seen in the DOM
//   perf      {...}
//   click / open / overlay                 pop-up guard reports (SEC-023, see below)
//   undoPick  {selector}                   Undo on the "Hidden" placeholder (SHLD-007)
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
        if (typeof m.selector === 'string') picker.ghostFor(m.selector);
        break;
      case 'defuse':
        // The browser blocked a pop-up the last press caused, which hit a click-catcher.
        if (press && press.c.overlay) defuse(press.c.overlay.el);
        break;
      case 'popups':
        popupsOn = m.on !== false;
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

  // ---- pop-up guard (SEC-023) ----------------------------------------------------------------
  // The browser decides every new tab a page asks for (app/features/shields/core/popup_guard.h).
  // This part tells it what the user really pressed and what the page called:
  //   click  {seq, kind: link|control|plain|overlay, href, hrefPress, newTab}  on every trusted press,
  //          click and key activation (same seq for a press and its click)
  //   open   {url, delegated}  window.open() or a scripted click on a target=_blank link; delegated:
  //          the call came from a listener on window / document / <html> / <body>
  //   overlay {}  an invisible click-catcher (link or iframe over much of the page) was defused
  // and defuses invisible click-catchers: their click never reaches the page, and they stop taking
  // clicks (pointer-events: none).
  let popupsOn = true;
  const elementsFromPoint = D.elementsFromPoint;
  const getBCR = E.getBoundingClientRect;
  const anchorHrefGet = getter(W.HTMLAnchorElement.prototype, 'href');
  const areaHrefGet = getter(W.HTMLAreaElement.prototype, 'href');
  const tagNameGet = getter(E, 'tagName');
  const eventGet = getter(W, 'event');
  const currentTargetGet = getter(W.Event.prototype, 'currentTarget');
  const typeGet = getter(W.Event.prototype, 'type');
  const bodyGet = getter(D, 'body');
  const activeElementGet = getter(D, 'activeElement');
  const URLCtor = W.URL;
  const ProxyCtor = W.Proxy;
  const defineProperty = O.defineProperty;
  const parseFloatFn = W.parseFloat;
  const createElement = D.createElement;
  const appendChild = N.appendChild;
  const attachShadow = E.attachShadow;
  const clientWidthGet = getter(E, 'clientWidth');
  const clientHeightGet = getter(E, 'clientHeight');
  const top = W === W.top;
  const noclick = marker + 'p';
  let noclickCss = false;

  const trusted = (e) => {
    try {
      return e.isTrusted === true;
    } catch (x) {
      return false;
    }
  };
  const tag = (el) => {
    try {
      return apply(tagNameGet, el, []);
    } catch (e) {
      return '';
    }
  };
  const parentOf = (el) => {
    try {
      return apply(parentElementGet, el, []);
    } catch (e) {
      return null;
    }
  };
  const closest = (el, sel) => {
    try {
      return apply(elClosest, el, [sel]);
    } catch (e) {
      return null;
    }
  };
  const style = (el) => {
    try {
      return apply(getComputedStyle, W, [el]);
    } catch (e) {
      return null;
    }
  };
  const prop = (st, name) => (st ? apply(getPropertyValue, st, [name]) : '');
  const hrefOf = (a) => {
    try {
      return tag(a) === 'AREA' ? apply(areaHrefGet, a, []) : apply(anchorHrefGet, a, []);
    } catch (e) {
      return '';
    }
  };
  const resolve = (u) => {
    try {
      return new URLCtor(String(u), loc.href).href;
    } catch (e) {
      return '';
    }
  };
  const siteOf = (u) => {
    try {
      const h = new URLCtor(u).hostname.split('.');
      return h.slice(-2).join('.');
    } catch (e) {
      return '';
    }
  };
  const view = () => {
    const de = apply(documentElementGet, doc, []);
    return {
      w: (de && apply(clientWidthGet, de, [])) || W.innerWidth || 0,
      h: (de && apply(clientHeightGet, de, [])) || W.innerHeight || 0,
    };
  };
  const coverage = (el) => {
    let r;
    try {
      r = apply(getBCR, el, []);
    } catch (e) {
      return 0;
    }
    const v = view();
    if (!v.w || !v.h) return 0;
    const w = Math.max(0, Math.min(r.right, v.w) - Math.max(r.left, 0));
    const h = Math.max(0, Math.min(r.bottom, v.h) - Math.max(r.top, 0));
    return (w * h) / (v.w * v.h);
  };
  const opacity = (el) => {
    let o = 1;
    for (let n = el, i = 0; n && i < 40; n = parentOf(n), i++) {
      const v = parseFloatFn(prop(style(n), 'opacity'));
      if (v >= 0) o *= v;
      if (o < 0.1) break;
    }
    return o;
  };
  // Nothing to see: no background, no text, no media.
  const looksEmpty = (el) => {
    const st = style(el);
    if (!st) return false;
    const bg = prop(st, 'background-color');
    if (!(bg === 'transparent' || test(/rgba\([^)]*,\s*0\)$/, bg))) return false;
    if (prop(st, 'background-image') !== 'none') return false;
    if (prop(st, 'border-top-style') !== 'none' && parseFloatFn(prop(st, 'border-top-width')) > 0) return false;
    let text = '';
    try {
      text = apply(textContentGet, el, []) || '';
    } catch (e) {}
    if (apply(strTrim, text, []) !== '') return false;
    try {
      if (apply(elQsa, el, ['img,video,canvas,svg,picture,iframe,object,embed']).length) return false;
    } catch (e) {}
    return true;
  };
  // An invisible click-catcher at |el| (or up to 3 ancestors): {el, swallow}. swallow: an invisible
  // iframe or a link to another site over at least 30% of the page (never a real control); the
  // rest (an invisible fixed layer over 60%: also menu backdrops) only marks the click for the
  // browser, which blocks a pop-up it causes and then asks to defuse it.
  const overlayAt = (el) => {
    for (let n = el, i = 0; n && i < 4; n = parentOf(n), i++) {
      const t = tag(n);
      if (t === 'HTML' || t === 'BODY') break;
      const cov = coverage(n);
      if (cov < 0.3) continue;
      const st = style(n);
      const pos = prop(st, 'position');
      if (pos !== 'fixed' && pos !== 'absolute') continue;
      const faint = opacity(n) < 0.1;
      if (t === 'IFRAME') {
        if (faint) return { el: n, swallow: true };
        continue;
      }
      if (!faint && !looksEmpty(n)) continue;
      const link = t === 'A' || t === 'AREA' ? n : closest(n, 'a[href]');
      if (link) {
        const href = hrefOf(link);
        if (href && siteOf(href) !== siteOf(loc.href)) return { el: n, swallow: true };
      }
      if (pos === 'fixed' && cov >= 0.6) return { el: n, swallow: false };
    }
    return null;
  };
  const defuse = (el) => {
    if (!el) return;
    if (!noclickCss) {
      noclickCss = true;
      addCss('[' + noclick + ']{pointer-events:none!important}');
    }
    try {
      apply(setAttribute, el, [noclick, '']);
    } catch (e) {}
  };
  const CONTROL = 'button,input:not([type=hidden]),select,textarea,summary,label,option,video[controls],' +
    'audio[controls],[role=button],[role=link],[role=menuitem],[role=menuitemcheckbox],[role=menuitemradio],' +
    '[role=tab],[role=checkbox],[role=switch],[role=option],[role=radio],[role=combobox],[onclick],' +
    '[contenteditable]:not([contenteditable=false])';
  const isControl = (el) => {
    if (closest(el, CONTROL)) return true;
    for (let n = el, i = 0; n && i < 4; n = parentOf(n), i++) {
      if (prop(style(n), 'cursor') === 'pointer') return true;
    }
    return false;
  };
  const newTabLink = (a, e) => {
    const target = apply(getAttribute, a, ['target']) || '';
    if (target && !test(/^_(self|top|parent)$/i, target)) return true;
    return !!(e && (e.ctrlKey || e.metaKey || e.shiftKey || e.button === 1));
  };
  // What a press at |el| hit.
  const classify = (el, e) => {
    const o = overlayAt(el);
    if (o) return { kind: 'overlay', overlay: o };
    const a = closest(el, 'a[href],area[href]');
    if (a) return { kind: 'link', href: hrefOf(a), newTab: newTabLink(a, e) };
    return { kind: isControl(el) ? 'control' : 'plain' };
  };

  let seq = 0;
  let press = null;  // {seq, time, c, swallow}
  const report = (c, s, hrefPress) => {
    post({ t: 'click', seq: s, kind: c.kind, href: c.href || '', hrefPress: hrefPress || '', newTab: !!c.newTab });
  };
  const swallow = (e) => {
    apply(stopImmediatePropagation, e, []);
    if (e.cancelable) apply(preventDefault, e, []);
  };
  const onPress = (e) => {
    if (!popupsOn || off || gate || !trusted(e)) return;
    const path = apply(composedPath, e, []);
    const el = path && path[0];
    if (!el || apply(nodeTypeGet, el, []) !== 1) return;
    if (press && press.time > now() - 50 && e.type !== 'pointerdown') {
      if (press.swallow) swallow(e);  // mousedown after pointerdown: same press.
      return;
    }
    const c = classify(el, e);
    press = { seq: ++seq, time: now(), c, swallow: !!(c.overlay && c.overlay.swallow) };
    report(c, press.seq, c.href);
    if (press.swallow) {
      swallow(e);
      defuse(c.overlay.el);
      post({ t: 'overlay' });
    }
  };
  const onClick = (e) => {
    if (!popupsOn || off || gate || !trusted(e)) return;
    const path = apply(composedPath, e, []);
    const el = path && path[0];
    const samePress = press && e.detail !== 0 && now() - press.time < 3000;
    if (samePress && press.swallow) {
      swallow(e);
      return;
    }
    if (!el || apply(nodeTypeGet, el, []) !== 1) return;
    const c = samePress && press.c.kind === 'overlay' ? press.c : classify(el, e);
    const s = samePress ? press.seq : ++seq;
    report(c, s, samePress ? press.c.href : c.href);
    if (!samePress) press = { seq: s, time: now(), c, swallow: false };
  };
  let lastKey = -1e9;
  const onKey = (e) => {
    if (!popupsOn || off || gate || !trusted(e) || e.repeat) return;
    const k = e.key;
    let el = null;
    try {
      el = apply(activeElementGet, doc, []);
    } catch (x) {}
    const editable = el && (closest(el, 'input,textarea,select,[contenteditable]:not([contenteditable=false])') !== null);
    if (k !== 'Enter' && k !== ' ' && (editable || now() - lastKey < 300)) return;
    lastKey = now();
    const c = el && apply(nodeTypeGet, el, []) === 1 && (k === 'Enter' || k === ' ') ? classify(el, e) : { kind: 'plain' };
    if (c.kind === 'overlay') c.kind = 'plain';
    press = { seq: ++seq, time: now(), c, swallow: false };
    report(c, press.seq, c.href);
  };
  apply(addEventListener, W, ['pointerdown', onPress, true]);
  apply(addEventListener, W, ['mousedown', onPress, true]);
  apply(addEventListener, W, ['click', onClick, true]);
  apply(addEventListener, W, ['auxclick', onClick, true]);
  apply(addEventListener, W, ['keydown', onKey, true]);

  // window.open and scripted clicks on new-tab links: where did the call come from?
  const delegatedNow = () => {
    let ev = null;
    try {
      ev = eventGet ? apply(eventGet, W, []) : null;
    } catch (e) {}
    if (!ev || !trusted(ev)) return false;
    let ct = null;
    try {
      ct = apply(currentTargetGet, ev, []);
    } catch (e) {}
    return ct === W || ct === doc || ct === apply(documentElementGet, doc, []) || ct === apply(bodyGet, doc, []);
  };
  const hook = (owner, name, before) => {
    const orig = owner[name];
    if (typeof orig !== 'function') return;
    const d = gopd(owner, name);
    try {
      apply(defineProperty, O, [owner, name, {
        value: new ProxyCtor(orig, {
          apply(target, thisArg, args) {
            if (popupsOn && !off) {
              try {
                before(thisArg, args);
              } catch (e) {}
            }
            return apply(target, thisArg, args);
          },
        }),
        writable: d ? d.writable : true,
        enumerable: d ? d.enumerable : false,
        configurable: d ? d.configurable : true,
      }]);
    } catch (e) {}
  };
  hook(W, 'open', (thisArg, args) => {
    post({ t: 'open', url: resolve(args.length && args[0] !== undefined ? args[0] : ''), delegated: delegatedNow() });
  });
  const anchorOpen = (el) => {
    if (tag(el) !== 'A') return;
    const target = apply(getAttribute, el, ['target']) || '';
    if (!target || test(/^_(self|top|parent)$/i, target)) return;
    post({ t: 'open', url: hrefOf(el), delegated: delegatedNow() });
  };
  hook(W.HTMLElement.prototype, 'click', (thisArg) => anchorOpen(thisArg));
  hook(W.EventTarget.prototype, 'dispatchEvent', (thisArg, args) => {
    const ev = args[0];
    if (ev && apply(typeGet, ev, []) === 'click') anchorOpen(thisArg);
  });

  // Invisible iframes and links over the page, before anyone clicks them (top frame, after load and
  // after page changes, at most once a second).
  let lastScan = -1e9;
  let scanTimer = 0;
  const scan = () => {
    scanTimer = 0;
    if (!popupsOn || off || !top) return;
    lastScan = now();
    const v = view();
    if (!v.w || !v.h) return;
    for (const [fx, fy] of [[0.5, 0.5], [0.25, 0.25], [0.75, 0.25], [0.25, 0.75], [0.75, 0.75]]) {
      let list;
      try {
        list = apply(elementsFromPoint, doc, [v.w * fx, v.h * fy]);
      } catch (e) {
        return;
      }
      const el = list && list[0];
      if (!el) continue;
      const o = overlayAt(el);
      if (o && o.swallow && !apply(hasAttribute, o.el, [noclick])) {
        defuse(o.el);
        post({ t: 'overlay' });
      }
    }
  };
  const scheduleScan = () => {
    if (scanTimer || !top || !popupsOn || off) return;
    const wait = lastScan + 1000 - now();
    scanTimer = apply(setTimeout, W, [scan, wait > 0 ? wait : 0]);
  };
  apply(addEventListener, W, ['load', scheduleScan]);
  const scanObserver = new MO(() => scheduleScan());
  try {
    apply(moObserve, scanObserver, [doc, { childList: true, subtree: true }]);
  } catch (e) {}

  // ---- hidden by the picker: a placeholder where it was, with Undo (SHLD-007) ---------------
  let pendingGhost = null;  // {selector, rects, time} from picker.js, shown once the browser hid it
  const unhide = (selector) => {
    if (!apply(setHas, hidden, [selector])) return;
    hidden.delete(selector);
    sheetText = sheetText.split(hideCss(selector) + '\n').join('').split(hideCss(selector)).join('');
    rebuildSheet();
  };
  const showGhost = (selector, rects) => {
    const de = apply(documentElementGet, doc, []);
    if (!de || !rects.length) return;
    const host = apply(createElement, doc, ['veyra-hidden']);
    apply(setAttribute, host, ['style', 'all:initial!important;position:absolute!important;left:0!important;' +
      'top:0!important;width:0!important;height:0!important;overflow:visible!important;' +
      'z-index:2147483647!important;pointer-events:none!important;display:block!important;']);
    const root = apply(attachShadow, host, [{ mode: 'closed' }]);
    const rtl = prop(style(de), 'direction') === 'rtl';
    const n = (x) => (Number.isFinite(x) ? Math.round(x) : 0);
    let boxes = '';
    for (const r of rects.slice(0, 20)) {
      boxes += `<div class="g" style="left:${n(r.x)}px;top:${n(r.y)}px;width:${n(r.w)}px;height:${n(r.h)}px"></div>`;
    }
    const first = rects[0];
    const chipTop = Math.max(n(first.y) - 38, n(W.scrollY) + 8);
    const chipLeft = rtl ? n(first.x) : n(first.x + first.w);
    root.innerHTML = `<style>
:host { all: initial; }
.wrap { position: absolute; inset: 0 auto auto 0; opacity: 0; transition: opacity .18s ease-out; }
.wrap.in { opacity: 1; }
.wrap.out { opacity: 0; transition-duration: .35s; }
.g { position: absolute; box-sizing: border-box; border: 1.5px dashed rgba(61,123,253,.8); border-radius: 6px;
  background: repeating-linear-gradient(135deg, rgba(61,123,253,.12) 0 6px, rgba(61,123,253,.03) 6px 12px); }
.chip { position: absolute; display: flex; align-items: center; gap: 8px; padding: 4px 4px 4px 12px;
  border-radius: 999px; background: #1c1d21; color: #f4f5f7; pointer-events: auto; white-space: nowrap;
  font: 500 12.5px/1.2 system-ui, -apple-system, "Segoe UI", sans-serif; box-shadow: 0 6px 20px rgba(0,0,0,.22);
  transform: translateX(${rtl ? '0' : '-100%'}); }
.dot { opacity: .5; }
button { font: inherit; font-weight: 600; color: #fff; background: rgba(255,255,255,.14); border: 0;
  border-radius: 999px; padding: 5px 11px; cursor: pointer; }
button:hover { background: rgba(255,255,255,.24); }
button:focus-visible { outline: 2px solid #7aa5ff; outline-offset: 1px; }
@media (prefers-color-scheme: dark) {
  .chip { background: #f4f5f7; color: #1c1d21; box-shadow: 0 6px 20px rgba(0,0,0,.5); }
  button { color: #1c1d21; background: rgba(0,0,0,.08); }
  button:hover { background: rgba(0,0,0,.14); }
  button:focus-visible { outline-color: #3d7bfd; }
}
@media (prefers-reduced-motion: reduce) { .wrap, .wrap.out { transition: none; } }
</style><div class="wrap">${boxes}<div class="chip" role="status" style="left:${chipLeft}px;top:${chipTop}px">` +
      '<span>Hidden</span><span class="dot" aria-hidden="true">&middot;</span>' +
      '<button type="button" aria-label="Undo: show the hidden element again">Undo</button></div></div>';
    const wrap = root.querySelector('.wrap');
    const button = root.querySelector('button');
    let timer = 0;
    let gone = false;
    const remove = () => {
      if (gone) return;
      gone = true;
      wrap.classList.add('out');
      apply(setTimeout, W, [() => {
        try {
          host.remove();
        } catch (e) {}
      }, 400]);
    };
    const arm = (ms) => {
      clearTimeout(timer);
      timer = apply(setTimeout, W, [remove, ms]);
    };
    button.addEventListener('click', (e) => {
      e.stopPropagation();
      unhide(selector);
      post({ t: 'undoPick', selector });
      remove();
    });
    root.addEventListener('keydown', (e) => {
      if (e.key === 'Escape') {
        e.stopPropagation();
        remove();
      }
    });
    const chip = root.querySelector('.chip');
    chip.addEventListener('mouseenter', () => clearTimeout(timer));
    chip.addEventListener('mouseleave', () => arm(2000));
    chip.addEventListener('focusin', () => clearTimeout(timer));
    chip.addEventListener('focusout', () => arm(2000));
    apply(appendChild, de, [host]);
    W.requestAnimationFrame(() => wrap.classList.add('in'));
    try {
      button.focus({ preventScroll: true });
    } catch (e) {}
    arm(4500);
  };
  picker.ghost = (selector, rects) => {
    pendingGhost = { selector, rects, time: now() };
  };
  picker.ghostFor = (selector) => {
    if (!pendingGhost || pendingGhost.selector !== selector || now() - pendingGhost.time > 5000) return;
    const g = pendingGhost;
    pendingGhost = null;
    showGhost(g.selector, g.rects);
  };
  picker.unhide = unhide;

  startObserving();
  post({ t: 'hello' });
  return { receive, picker };
})
