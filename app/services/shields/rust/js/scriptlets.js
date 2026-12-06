// Veyra Shields scriptlet library (SHLD-006). Veyra's own implementations of the scriptlets that
// uBlock Origin-syntax filter lists call with `##+js(name, args...)`. Written for Veyra from the
// documented behaviour of each scriptlet (names and arguments are the filter syntax); no code is
// taken from uBlock Origin or AdGuard (GPL). Licence: the Veyra project's own.
//
// Format, read by app/services/shields/rust/src/scriptlets.rs: every resource starts with a line
//   // @resource <name> [aliases=a.js,b.js] [deps=x.fn,y.fn] [trusted]
// followed by exactly one top-level `function <identifier>(...) { ... }`. Names ending in ".fn"
// are helpers (adblock-rust "fn/javascript" dependencies); the others are scriptlets. "trusted"
// scriptlets run only from lists Veyra trusts (the uBlock lists), never from user rules.
//
// adblock-rust puts the helper definitions first, then one `try { name(args) } catch (e) {}` per
// rule; Veyra wraps the whole script in a function so nothing leaks into the page's globals. It
// runs in the page's main world before any page script (OnContextCreated in the renderer).

// @resource veyra-safe.fn
function veyraSafe() {
  if (veyraSafe.cache) return veyraSafe.cache;
  const w = self;
  const R = w.Reflect;
  const c = {
    w,
    apply: R.apply,
    construct: R.construct,
    Proxy: w.Proxy,
    Error: w.Error,
    RegExp: w.RegExp,
    JSON_parse: w.JSON.parse,
    JSON_stringify: w.JSON.stringify,
    defineProperty: w.Object.defineProperty,
    getOwnPropertyDescriptor: w.Object.getOwnPropertyDescriptor,
    getPrototypeOf: w.Object.getPrototypeOf,
    keys: w.Object.keys,
    isArray: w.Array.isArray,
    fnToString: w.Function.prototype.toString,
    setTimeout: w.setTimeout.bind(w),
    clearTimeout: w.clearTimeout.bind(w),
    MutationObserver: w.MutationObserver,
    addEventListener: w.EventTarget.prototype.addEventListener,
    Response: w.Response,
    Promise: w.Promise,
    escape(s) {
      return String(s).replace(/[.*+?^${}()|[\]\\]/g, '\\$&');
    },
    // A filter argument as a RegExp: "/re/flags" is a regular expression, anything else a
    // literal to find (verbatim: the whole string). "" matches everything.
    toRegex(pattern, flags, verbatim) {
      pattern = pattern === undefined ? '' : String(pattern);
      if (pattern === '') return new c.RegExp('^', flags || '');
      const m = /^\/(.+)\/([dgimsuvy]*)$/.exec(pattern);
      if (m !== null) {
        try {
          return new c.RegExp(m[1], flags === undefined ? m[2] : flags);
        } catch (e) {
          return /^\b\B$/;  // Never matches.
        }
      }
      const body = c.escape(pattern);
      return new c.RegExp(verbatim ? `^${body}$` : body, flags || '');
    },
    // A pattern that may start with "!" (match when the pattern does NOT match).
    matcher(pattern) {
      pattern = pattern === undefined ? '' : String(pattern);
      let expect = true;
      if (pattern.startsWith('!')) {
        expect = false;
        pattern = pattern.slice(1);
      }
      const re = c.toRegex(pattern);
      return { test: (s) => re.test(String(s)) === expect, any: pattern === '' && expect };
    },
    // The vararg tail of a call ("name, value" pairs) as an object.
    extra(args, from) {
      const out = {};
      for (let i = from; i + 1 < args.length; i += 2) out[args[i]] = args[i + 1];
      return out;
    },
    fnText(fn) {
      try {
        return typeof fn === 'function' ? c.apply(c.fnToString, fn, []) : String(fn);
      } catch (e) {
        return '';
      }
    },
    // Runs |fn| now, at DOMContentLoaded ("interactive"), or at load ("complete").
    runAt(fn, when) {
      const order = { loading: 1, asap: 1, interactive: 2, end: 2, complete: 3, idle: 3 };
      const want = order[when] || 1;
      const now = () => order[document.readyState] || 1;
      if (now() >= want) {
        fn();
        return;
      }
      const ev = want === 2 ? 'DOMContentLoaded' : 'load';
      c.apply(c.addEventListener, want === 2 ? document : w, [ev, () => fn(), { once: true, capture: true }]);
    },
    // Runs |fn| on the document now and whenever nodes are added, for |ms| (0: until unload).
    observe(fn, ms) {
      let timer = 0;
      const run = () => {
        timer = 0;
        try {
          fn();
        } catch (e) {}
      };
      const obs = new c.MutationObserver(() => {
        if (timer === 0) timer = c.setTimeout(run, 50);
      });
      const start = () => {
        run();
        obs.observe(document, { childList: true, subtree: true, attributes: true });
        if (ms > 0) c.setTimeout(() => obs.disconnect(), ms);
      };
      if (document.documentElement) start();
      else c.runAt(start, 'interactive');
    },
    // Filter-argument constants of set-constant and friends.
    constant(raw, trusted) {
      const known = {
        undefined: undefined, false: false, true: true, null: null, '': '', emptyStr: '',
        noopFunc: function () {}, trueFunc: function () { return true; },
        falseFunc: function () { return false; }, emptyObj: {}, emptyArr: [], '[]': [], '{}': {},
        yes: 'yes', no: 'no', NaN: NaN, Infinity: Infinity,
        throwFunc: function () { throw new c.Error(); },
        noopCallbackFunc: function () { return function () {}; },
      };
      if (Object.prototype.hasOwnProperty.call(known, raw)) {
        const v = known[raw];
        return { ok: true, value: raw === 'emptyObj' || raw === '{}' ? {} : raw === 'emptyArr' || raw === '[]' ? [] : v };
      }
      if (/^-?\d+(\.\d+)?$/.test(raw)) {
        const n = Number(raw);
        if (trusted || Math.abs(n) <= 0x7fff) return { ok: true, value: n };
        return { ok: false };
      }
      if (/^'.*'$/.test(raw) && (trusted || raw.length <= 34)) return { ok: true, value: raw.slice(1, -1) };
      if (trusted) {
        try {
          const v = c.JSON_parse(raw);
          return { ok: true, value: v !== null && typeof v === 'object' && 'value' in v ? v.value : v };
        } catch (e) {
          return { ok: true, value: raw };
        }
      }
      return { ok: false };
    },
    // Resolves "a.b.c" from |root|: {owner, prop} of the last part, or null.
    resolve(root, path) {
      const parts = String(path).split('.');
      let owner = root;
      for (let i = 0; i < parts.length - 1; i++) {
        if (owner === null || owner === undefined) return null;
        owner = owner[parts[i]];
      }
      if (owner === null || owner === undefined) return null;
      return { owner, prop: parts[parts.length - 1] };
    },
    // Request details of fetch()/XHR for propsToMatch ("url:/re/ method:POST" or a bare
    // pattern for the URL).
    propsMatcher(props) {
      props = props === undefined ? '' : String(props).trim();
      const tests = [];
      if (props !== '') {
        for (const part of props.split(/\s+/)) {
          const m = /^([a-zA-Z]+):(.*)$/.exec(part);
          const key = m !== null && m[1] !== 'http' && m[1] !== 'https' ? m[1] : 'url';
          const value = m !== null && key !== 'url' ? m[2] : m !== null && m[1] === 'url' ? m[2] : part;
          tests.push([key, c.matcher(value)]);
        }
      }
      return (details) => {
        for (const [key, t] of tests) {
          if (!t.test(details[key] === undefined ? '' : details[key])) return false;
        }
        return true;
      };
    },
    fetchDetails(args) {
      const d = { url: '', method: 'GET', body: '' };
      try {
        const r = args[0];
        if (r instanceof w.Request) {
          d.url = r.url;
          d.method = r.method;
        } else {
          d.url = String(r);
        }
        const o = args[1];
        if (o && typeof o === 'object') {
          if (o.method) d.method = String(o.method).toUpperCase();
          if (typeof o.body === 'string') d.body = o.body;
        }
        d.url = new URL(d.url, document.baseURI).href;
      } catch (e) {}
      return d;
    },
    // A Response with |text| as body that otherwise looks like |from|.
    responseLike(from, text) {
      const r = new c.Response(text, { status: from.status, statusText: from.statusText, headers: from.headers });
      try {
        c.defineProperty(r, 'url', { value: from.url });
        c.defineProperty(r, 'type', { value: from.type });
        c.defineProperty(r, 'redirected', { value: from.redirected });
      } catch (e) {}
      return r;
    },
    // Wraps window.fetch: |onResponse(details, response)| returns a Response or a Promise of one.
    hookFetch(matches, onResponse) {
      w.fetch = new c.Proxy(w.fetch, {
        apply(target, thisArg, args) {
          const p = c.apply(target, thisArg, args);
          const d = c.fetchDetails(args);
          if (!matches(d)) return p;
          return p.then((resp) => {
            try {
              return c.Promise.resolve(onResponse(d, resp)).catch(() => resp);
            } catch (e) {
              return resp;
            }
          });
        },
      });
    },
    // Hooks XMLHttpRequest: |transform(details, xhr, value, responseType)| changes a finished
    // response (text or parsed JSON); the result is cached per request.
    hookXhrResponse(matches, transform) {
      const P = w.XMLHttpRequest.prototype;
      const state = new w.WeakMap();
      P.open = new c.Proxy(P.open, {
        apply(target, xhr, args) {
          let url = '';
          try {
            url = new URL(String(args[1]), document.baseURI).href;
          } catch (e) {}
          const d = { url, method: String(args[0]).toUpperCase() };
          state.set(xhr, matches(d) ? { d, done: false, text: undefined, response: undefined } : null);
          return c.apply(target, xhr, args);
        },
      });
      const wrapGetter = (prop) => {
        const desc = c.getOwnPropertyDescriptor(P, prop);
        if (!desc || !desc.get) return;
        c.defineProperty(P, prop, {
          configurable: true,
          enumerable: desc.enumerable,
          get: new c.Proxy(desc.get, {
            apply(target, xhr, args) {
              const value = c.apply(target, xhr, args);
              const s = state.get(xhr);
              if (!s || xhr.readyState !== 4) return value;
              if (prop === 'responseText') {
                if (s.text === undefined) s.text = transform(s.d, xhr, value, 'text');
                return s.text;
              }
              if (s.response === undefined) {
                const t = xhr.responseType;
                s.response = t === '' || t === 'text' || t === 'json' ? transform(s.d, xhr, value, t || 'text') : value;
              }
              return s.response;
            },
          }),
        });
      };
      wrapGetter('response');
      wrapGetter('responseText');
    },
    // Hooks "Some.path.method": |onCall(target, thisArg, args)| decides what the call does.
    hookMethod(path, onCall) {
      const r = c.resolve(w, path);
      if (r === null) return false;
      const fn = r.owner[r.prop];
      if (typeof fn !== 'function') return false;
      r.owner[r.prop] = new c.Proxy(fn, {
        apply(target, thisArg, args) {
          return onCall(target, thisArg, args);
        },
      });
      return true;
    },
  };
  veyraSafe.cache = c;
  return c;
}

// @resource veyra-chain.fn deps=veyra-safe.fn
function veyraChain(chain, onLeaf) {
  // Traps the property chain "a.b.c" of window: |onLeaf(owner, prop)| is called for the owner of
  // the last property as soon as it exists (now, or when the page assigns the parents later).
  const c = veyraSafe();
  const trap = (owner, path) => {
    const dot = path.indexOf('.');
    if (dot === -1) {
      onLeaf(owner, path);
      return;
    }
    const prop = path.slice(0, dot);
    const rest = path.slice(dot + 1);
    let desc;
    try {
      desc = c.getOwnPropertyDescriptor(owner, prop);
    } catch (e) {
      return;
    }
    if (desc !== undefined && desc.get === undefined && 'value' in desc) {
      const v = desc.value;
      if (v !== null && (typeof v === 'object' || typeof v === 'function')) {
        trap(v, rest);
        return;
      }
    }
    if (desc !== undefined && desc.configurable === false) return;
    let value = desc === undefined ? undefined : desc.get ? undefined : desc.value;
    const getter = desc && desc.get;
    const setter = desc && desc.set;
    try {
      c.defineProperty(owner, prop, {
        configurable: true,
        enumerable: desc ? desc.enumerable : true,
        get() {
          return getter ? c.apply(getter, this, []) : value;
        },
        set(v) {
          if (setter) c.apply(setter, this, [v]);
          else value = v;
          if (v !== null && (typeof v === 'object' || typeof v === 'function')) trap(v, rest);
        },
      });
    } catch (e) {}
  };
  trap(c.w, String(chain));
}

// @resource veyra-prune.fn deps=veyra-safe.fn
function veyraPrune(obj, prunePaths, needlePaths) {
  // Removes every path of |prunePaths| (space separated) from |obj| when all |needlePaths| exist.
  // Path parts: "key", "[]" or "*" (every element/property), "[-]" (remove the array elements in
  // which the rest of the path exists), "{-}" (the same for object properties).
  // Returns true if something was removed.
  const has = (node, parts, i) => {
    if (i >= parts.length) return true;
    if (node === null || typeof node !== 'object') return false;
    const k = parts[i];
    if (k === '[]' || k === '*' || k === '[-]' || k === '{-}') {
      for (const key of Object.keys(node)) {
        if (has(node[key], parts, i + 1)) return true;
      }
      return false;
    }
    if (!(k in node)) return false;
    return has(node[k], parts, i + 1);
  };
  const prune = (node, parts, i) => {
    if (node === null || typeof node !== 'object' || i >= parts.length) return false;
    const k = parts[i];
    const last = i === parts.length - 1;
    if (k === '[-]' || k === '{-}') {
      let changed = false;
      if (Array.isArray(node)) {
        for (let j = node.length - 1; j >= 0; j--) {
          if (has(node[j], parts, i + 1)) {
            node.splice(j, 1);
            changed = true;
          }
        }
      } else {
        for (const key of Object.keys(node)) {
          if (has(node[key], parts, i + 1)) {
            delete node[key];
            changed = true;
          }
        }
      }
      return changed;
    }
    if (k === '[]' || k === '*') {
      let changed = false;
      for (const key of Object.keys(node)) {
        if (last) {
          delete node[key];
          changed = true;
        } else if (prune(node[key], parts, i + 1)) {
          changed = true;
        }
      }
      return changed;
    }
    if (!(k in node)) return false;
    if (last) {
      delete node[k];
      return true;
    }
    return prune(node[k], parts, i + 1);
  };
  if (obj === null || typeof obj !== 'object') return false;
  const split = (s) => (s === undefined || s === '' ? [] : String(s).split(/ +/).filter((p) => p !== ''));
  for (const p of split(needlePaths)) {
    if (!has(obj, p.split('.'), 0)) return false;
  }
  let changed = false;
  for (const p of split(prunePaths)) {
    if (prune(obj, p.split('.'), 0)) changed = true;
  }
  return changed;
}

// @resource veyra-jsonpath.fn deps=veyra-safe.fn
function veyraJsonPath(query) {
  // A small JSONPath for json-edit and friends: returns {apply(root) -> changed} or null.
  //   .key  ["key"]  ..key (any depth)  .*  [*]  [n] (negative: from the end)
  //   [?.path]  [?!.path]  [?.path==value]  *= ^= $= != (contains, starts, ends, differs)
  //   [?.path=/re/flags]  (filters keep the current nodes that pass)
  // and at the end, outside brackets:
  //   nothing: remove the matched nodes;  =value: set them (JSON, else a string);
  //   +={json}: merge the object into them;  =repl({"regex":"..","replacement":".."}).
  const c = veyraSafe();
  const src = String(query).trim();
  let i = 0;
  const steps = [];
  let op = null;
  let opValue;
  const readQuoted = (q) => {
    let s = '';
    i++;
    while (i < src.length && src[i] !== q) {
      if (src[i] === '\\' && i + 1 < src.length) i++;
      s += src[i++];
    }
    i++;
    return s;
  };
  const readBracket = () => {
    // From "[" to its matching "]", quotes respected.
    let depth = 0;
    const start = i;
    while (i < src.length) {
      const ch = src[i];
      if (ch === '"' || ch === "'") {
        readQuoted(ch);
        continue;
      }
      if (ch === '[') depth++;
      if (ch === ']') {
        depth--;
        if (depth === 0) {
          i++;
          return src.slice(start + 1, i - 1);
        }
      }
      i++;
    }
    return null;
  };
  const parseValue = (raw) => {
    try {
      return c.JSON_parse(raw);
    } catch (e) {
      return raw;
    }
  };
  const parseFilter = (body) => {
    let neg = false;
    let b = body.slice(1);
    if (b.startsWith('!')) {
      neg = true;
      b = b.slice(1);
    }
    const m = /^(\.\.?[^=!*^$]*?)(?:(==|!=|\*=|\^=|\$=|=)(.*))?$/s.exec(b);
    if (m === null) return null;
    const sub = veyraJsonPath(m[1].startsWith('..') ? m[1] : m[1].slice(1) === '' ? '' : m[1]);
    if (sub === null) return null;
    const fop = m[2];
    let fval = m[3];
    let re = null;
    if (fop === '=') {
      re = c.toRegex(fval);
    } else if (fop !== undefined) {
      fval = parseValue(fval);
    }
    return (node) => {
      const found = sub.select(node);
      let ok;
      if (fop === undefined) {
        ok = found.length > 0;
      } else {
        ok = found.some((r) => {
          const v = r.value;
          if (fop === '==') return v === fval;
          if (fop === '!=') return v !== fval;
          if (fop === '=') return re.test(typeof v === 'string' ? v : c.JSON_stringify(v));
          const s = typeof v === 'string' ? v : String(v);
          if (fop === '*=') return s.includes(fval);
          if (fop === '^=') return s.startsWith(fval);
          if (fop === '$=') return s.endsWith(fval);
          return false;
        });
      }
      return ok !== neg;
    };
  };
  if (src.startsWith('$')) i = 1;
  while (i < src.length) {
    const ch = src[i];
    if (ch === '.') {
      const deep = src[i + 1] === '.';
      i += deep ? 2 : 1;
      if (src[i] === '[') continue;  // "..[?..]" / ".[0]"
      let key = '';
      while (i < src.length && !'.[=+'.includes(src[i])) key += src[i++];
      steps.push({ kind: key === '*' ? 'all' : 'key', key, deep });
      continue;
    }
    if (ch === '[') {
      const body = readBracket();
      if (body === null) return null;
      if (body === '*') steps.push({ kind: 'all', deep: false });
      else if (body.startsWith('?')) {
        const f = parseFilter(body);
        if (f === null) return null;
        steps.push({ kind: 'filter', test: f });
      } else if (/^-?\d+$/.test(body)) steps.push({ kind: 'index', index: Number(body) });
      else if (/^(["']).*\1$/.test(body)) steps.push({ kind: 'key', key: body.slice(1, -1), deep: false });
      else return null;
      continue;
    }
    if (ch === '+' && src[i + 1] === '=') {
      op = 'merge';
      opValue = parseValue(src.slice(i + 2));
      break;
    }
    if (ch === '=') {
      const raw = src.slice(i + 1);
      const m = /^repl\((.*)\)$/s.exec(raw);
      if (m !== null) {
        const r = parseValue(m[1]);
        if (!r || typeof r !== 'object' || typeof r.regex !== 'string') return null;
        op = 'repl';
        opValue = { re: c.toRegex(r.regex.startsWith('/') ? r.regex : `/${r.regex}/`), to: String(r.replacement || '') };
      } else {
        op = 'set';
        opValue = parseValue(raw);
      }
      break;
    }
    // A bare first key ("a.b" without a leading dot).
    let key = '';
    while (i < src.length && !'.[=+'.includes(src[i])) key += src[i++];
    if (key === '') return null;
    steps.push({ kind: key === '*' ? 'all' : 'key', key, deep: false });
  }
  const children = (ref) => {
    const v = ref.value;
    if (v === null || typeof v !== 'object') return [];
    return Object.keys(v).map((k) => ({ parent: v, key: Array.isArray(v) ? Number(k) : k, value: v[k] }));
  };
  const descendants = (ref, out) => {
    for (const ch of children(ref)) {
      out.push(ch);
      descendants(ch, out);
    }
    return out;
  };
  const select = (root) => {
    let refs = [{ parent: null, key: null, value: root }];
    for (const s of steps) {
      const next = [];
      for (const ref of refs) {
        if (s.kind === 'filter') {
          if (s.test(ref.value)) next.push(ref);
          continue;
        }
        const pool = s.deep ? descendants(ref, []) : children(ref);
        if (s.kind === 'all') {
          for (const ch of pool) next.push(ch);
        } else if (s.kind === 'key') {
          for (const ch of pool) if (String(ch.key) === s.key) next.push(ch);
        } else if (s.kind === 'index') {
          const v = ref.value;
          if (Array.isArray(v)) {
            const k = s.index < 0 ? v.length + s.index : s.index;
            if (k >= 0 && k < v.length) next.push({ parent: v, key: k, value: v[k] });
          }
        }
      }
      refs = next;
      if (refs.length === 0) break;
    }
    return refs;
  };
  return {
    select,
    apply(root) {
      const refs = select(root);
      if (refs.length === 0) return false;
      let changed = false;
      // Removing array elements: from the highest index down.
      const ordered = refs.slice().sort((a, b) => (typeof b.key === 'number' && typeof a.key === 'number' ? b.key - a.key : 0));
      for (const ref of ordered) {
        if (op === null) {
          if (ref.parent === null) continue;
          if (Array.isArray(ref.parent)) ref.parent.splice(ref.key, 1);
          else delete ref.parent[ref.key];
          changed = true;
        } else if (op === 'set') {
          if (ref.parent === null) continue;
          ref.parent[ref.key] = opValue;
          changed = true;
        } else if (op === 'merge') {
          if (ref.value !== null && typeof ref.value === 'object' && opValue && typeof opValue === 'object') {
            Object.assign(ref.value, opValue);
            changed = true;
          }
        } else if (op === 'repl') {
          if (ref.parent !== null && typeof ref.value === 'string') {
            const nv = ref.value.replace(opValue.re, opValue.to);
            if (nv !== ref.value) {
              ref.parent[ref.key] = nv;
              changed = true;
            }
          }
        }
      }
      return changed;
    },
  };
}

// @resource veyra-scripttext.fn deps=veyra-safe.fn
function veyraNodeText(nodeName, onNode, stay) {
  // Watches nodes added to the document (scripts before they run): |onNode(node, text)|. Until
  // the load event, or forever with |stay|.
  const c = veyraSafe();
  const want = String(nodeName).toUpperCase();
  const check = (node) => {
    if (node.nodeName.toUpperCase() !== want) return;
    let text = '';
    try {
      text = node.textContent;
    } catch (e) {}
    onNode(node, text);
  };
  const obs = new c.MutationObserver((records) => {
    for (const r of records) {
      for (const n of r.addedNodes) {
        check(n);
        if (n.nodeType === 1 && want !== '#TEXT') {
          for (const d of n.getElementsByTagName(want)) check(d);
        }
      }
    }
  });
  obs.observe(document, { childList: true, subtree: true });
  if (!stay) c.runAt(() => c.setTimeout(() => obs.disconnect(), 1000), 'complete');
}
