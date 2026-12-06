// Veyra Shields scriptlets, part 3: fetch/XMLHttpRequest, JSON and function arguments. Format and
// licence: see scriptlets.js.

// @resource veyra-nofetch.fn deps=veyra-safe.fn
function veyraNoFetch(props, body, trusted) {
  const c = veyraSafe();
  const matches = c.propsMatcher(props === '' ? '/./' : props);
  const bodies = { '': '', emptyObj: '{}', emptyArr: '[]', emptyStr: '', true: 'true', false: 'false' };
  const known = Object.prototype.hasOwnProperty.call(bodies, body);
  if (!known && !trusted) return;
  const text = known ? bodies[body] : body;
  self.fetch = new c.Proxy(self.fetch, {
    apply(target, thisArg, args) {
      const d = c.fetchDetails(args);
      if (!matches(d)) return c.apply(target, thisArg, args);
      const json = body === 'emptyObj' || body === 'emptyArr';
      const r = new c.Response(text, { status: 200, statusText: 'OK', headers: { 'Content-Type': json ? 'application/json' : 'text/plain' } });
      try {
        c.defineProperty(r, 'url', { value: d.url });
      } catch (e) {}
      return c.Promise.resolve(r);
    },
  });
}

// @resource no-fetch-if.js aliases=prevent-fetch.js deps=veyra-safe.fn,veyra-nofetch.fn
function noFetchIf(props = '', body = '') {
  veyraNoFetch(props, body, false);
}

// @resource trusted-prevent-fetch.js deps=veyra-safe.fn,veyra-nofetch.fn trusted
function trustedPreventFetch(props = '', body = '') {
  veyraNoFetch(props, body, true);
}

// @resource veyra-noxhr.fn deps=veyra-safe.fn
function veyraNoXhr(props, body, trusted) {
  // Matching requests are not sent; they "finish" with an empty 200 response.
  const c = veyraSafe();
  const matches = c.propsMatcher(props === '' ? '/./' : props);
  const bodies = { '': '', emptyObj: '{}', emptyArr: '[]', true: 'true' };
  const text = Object.prototype.hasOwnProperty.call(bodies, body) ? bodies[body] : trusted ? body : '';
  const P = self.XMLHttpRequest.prototype;
  const blocked = new self.WeakMap();
  P.open = new c.Proxy(P.open, {
    apply(target, xhr, args) {
      let url = '';
      try {
        url = new URL(String(args[1]), document.baseURI).href;
      } catch (e) {}
      blocked.set(xhr, matches({ url, method: String(args[0]).toUpperCase() }) ? url : null);
      return c.apply(target, xhr, args);
    },
  });
  P.send = new c.Proxy(P.send, {
    apply(target, xhr, args) {
      const url = blocked.get(xhr);
      if (!url) return c.apply(target, xhr, args);
      const define = (k, v) => c.defineProperty(xhr, k, { value: v, configurable: true });
      let response = text;
      if (xhr.responseType === 'json') {
        try {
          response = c.JSON_parse(text || 'null');
        } catch (e) {
          response = null;
        }
      }
      define('readyState', 4);
      define('status', 200);
      define('statusText', 'OK');
      define('responseURL', url);
      define('responseText', text);
      define('response', response);
      c.setTimeout(() => {
        for (const t of ['readystatechange', 'load', 'loadend']) xhr.dispatchEvent(new Event(t));
      }, 1);
      return undefined;
    },
  });
}

// @resource no-xhr-if.js aliases=prevent-xhr.js deps=veyra-safe.fn,veyra-noxhr.fn
function noXhrIf(props = '', body = '') {
  veyraNoXhr(props, body, false);
}

// @resource trusted-prevent-xhr.js deps=veyra-safe.fn,veyra-noxhr.fn trusted
function trustedPreventXhr(props = '', body = '') {
  veyraNoXhr(props, body, true);
}

// @resource json-prune.js deps=veyra-safe.fn,veyra-prune.fn
function jsonPrune(prunePaths = '', needlePaths = '', ...rest) {
  // Removes properties from objects made by JSON.parse() and Response.json().
  const c = veyraSafe();
  const extra = c.extra(rest, 0);
  const stack = extra.stackToMatch ? c.toRegex(extra.stackToMatch) : null;
  const prune = (obj) => {
    if (stack === null || stack.test(new c.Error().stack || '')) veyraPrune(obj, prunePaths, needlePaths);
    return obj;
  };
  self.JSON.parse = new c.Proxy(self.JSON.parse, {
    apply(target, thisArg, args) {
      return prune(c.apply(target, thisArg, args));
    },
  });
  const R = self.Response.prototype;
  R.json = new c.Proxy(R.json, {
    apply(target, thisArg, args) {
      return c.apply(target, thisArg, args).then(prune);
    },
  });
}

// @resource json-prune-fetch-response.js deps=veyra-safe.fn,veyra-prune.fn
function jsonPruneFetchResponse(prunePaths = '', needlePaths = '', ...rest) {
  const c = veyraSafe();
  const extra = c.extra(rest, 0);
  c.hookFetch(c.propsMatcher(extra.propsToMatch || ''), (d, resp) =>
    resp.clone().text().then((text) => {
      let obj;
      try {
        obj = c.JSON_parse(text);
      } catch (e) {
        return resp;
      }
      return veyraPrune(obj, prunePaths, needlePaths) ? c.responseLike(resp, c.JSON_stringify(obj)) : resp;
    }));
}

// @resource json-prune-xhr-response.js deps=veyra-safe.fn,veyra-prune.fn
function jsonPruneXhrResponse(prunePaths = '', needlePaths = '', ...rest) {
  const c = veyraSafe();
  const extra = c.extra(rest, 0);
  c.hookXhrResponse(c.propsMatcher(extra.propsToMatch || ''), (d, xhr, value, type) => {
    if (type === 'json') {
      veyraPrune(value, prunePaths, needlePaths);
      return value;
    }
    let obj;
    try {
      obj = c.JSON_parse(value);
    } catch (e) {
      return value;
    }
    return veyraPrune(obj, prunePaths, needlePaths) ? c.JSON_stringify(obj) : value;
  });
}

// @resource trusted-replace-fetch-response.js aliases=trusted-rpfr.js deps=veyra-safe.fn trusted
function trustedReplaceFetchResponse(pattern = '', replacement = '', props = '') {
  const c = veyraSafe();
  if (pattern === '') return;
  const re = pattern === '*' ? /^[\s\S]*$/ : c.toRegex(pattern, pattern.startsWith('/') ? undefined : 'g');
  c.hookFetch(c.propsMatcher(props), (d, resp) =>
    resp.clone().text().then((text) => {
      re.lastIndex = 0;
      const out = text.replace(re, replacement);
      return out === text ? resp : c.responseLike(resp, out);
    }));
}

// @resource trusted-replace-xhr-response.js deps=veyra-safe.fn trusted
function trustedReplaceXhrResponse(pattern = '', replacement = '', props = '') {
  const c = veyraSafe();
  if (pattern === '') return;
  const re = pattern === '*' ? /^[\s\S]*$/ : c.toRegex(pattern, pattern.startsWith('/') ? undefined : 'g');
  c.hookXhrResponse(c.propsMatcher(props), (d, xhr, value) => {
    if (typeof value !== 'string') return value;
    re.lastIndex = 0;
    return value.replace(re, replacement);
  });
}

// @resource veyra-jsoneditparse.fn deps=veyra-safe.fn,veyra-jsonpath.fn
function veyraJsonEditParse(query, rest) {
  const c = veyraSafe();
  const jp = veyraJsonPath(query);
  if (jp === null) return;
  const extra = c.extra(rest, 0);
  const stack = extra.stackToMatch ? c.toRegex(extra.stackToMatch) : null;
  const edit = (o) => {
    if (stack === null || stack.test(new c.Error().stack || '')) jp.apply(o);
    return o;
  };
  self.JSON.parse = new c.Proxy(self.JSON.parse, {
    apply(target, thisArg, args) {
      return edit(c.apply(target, thisArg, args));
    },
  });
  const R = self.Response.prototype;
  R.json = new c.Proxy(R.json, {
    apply(target, thisArg, args) {
      return c.apply(target, thisArg, args).then(edit);
    },
  });
}

// @resource json-edit.js deps=veyra-safe.fn,veyra-jsonpath.fn,veyra-jsoneditparse.fn
function jsonEdit(query = '', ...rest) {
  veyraJsonEditParse(query, rest);
}

// @resource trusted-json-edit.js deps=veyra-safe.fn,veyra-jsonpath.fn,veyra-jsoneditparse.fn trusted
function trustedJsonEdit(query = '', ...rest) {
  veyraJsonEditParse(query, rest);
}

// @resource veyra-jsonfetch.fn deps=veyra-safe.fn,veyra-jsonpath.fn
function veyraJsonEditFetch(query, rest) {
  const c = veyraSafe();
  const jp = veyraJsonPath(query);
  if (jp === null) return;
  const extra = c.extra(rest, 0);
  c.hookFetch(c.propsMatcher(extra.propsToMatch || ''), (d, resp) =>
    resp.clone().text().then((text) => {
      let obj;
      try {
        obj = c.JSON_parse(text);
      } catch (e) {
        return resp;
      }
      return jp.apply(obj) ? c.responseLike(resp, c.JSON_stringify(obj)) : resp;
    }));
}

// @resource json-edit-fetch-response.js deps=veyra-safe.fn,veyra-jsonpath.fn,veyra-jsonfetch.fn
function jsonEditFetchResponse(query = '', ...rest) {
  veyraJsonEditFetch(query, rest);
}

// @resource trusted-json-edit-fetch-response.js deps=veyra-safe.fn,veyra-jsonpath.fn,veyra-jsonfetch.fn trusted
function trustedJsonEditFetchResponse(query = '', ...rest) {
  veyraJsonEditFetch(query, rest);
}

// @resource veyra-jsonxhr.fn deps=veyra-safe.fn,veyra-jsonpath.fn
function veyraJsonEditXhr(query, rest, lines) {
  const c = veyraSafe();
  const jp = veyraJsonPath(query);
  if (jp === null) return;
  const extra = c.extra(rest, 0);
  const one = (text) => {
    let obj;
    try {
      obj = c.JSON_parse(text);
    } catch (e) {
      return text;
    }
    return jp.apply(obj) ? c.JSON_stringify(obj) : text;
  };
  c.hookXhrResponse(c.propsMatcher(extra.propsToMatch || ''), (d, xhr, value, type) => {
    if (type === 'json') {
      jp.apply(value);
      return value;
    }
    if (typeof value !== 'string') return value;
    return lines ? value.split('\n').map((l) => (l.trim() === '' ? l : one(l))).join('\n') : one(value);
  });
}

// @resource json-edit-xhr-response.js deps=veyra-safe.fn,veyra-jsonpath.fn,veyra-jsonxhr.fn
function jsonEditXhrResponse(query = '', ...rest) {
  veyraJsonEditXhr(query, rest, false);
}

// @resource trusted-json-edit-xhr-response.js deps=veyra-safe.fn,veyra-jsonpath.fn,veyra-jsonxhr.fn trusted
function trustedJsonEditXhrResponse(query = '', ...rest) {
  veyraJsonEditXhr(query, rest, false);
}

// @resource jsonl-edit-xhr-response.js deps=veyra-safe.fn,veyra-jsonpath.fn,veyra-jsonxhr.fn
function jsonlEditXhrResponse(query = '', ...rest) {
  veyraJsonEditXhr(query, rest, true);
}

// @resource xml-prune.js deps=veyra-safe.fn
function xmlPrune(selector = '', selectorCheck = '', urlPattern = '') {
  // Removes nodes (CSS selector, or "xpath(...)") from XML responses (VAST/VMAP ad playlists).
  const c = veyraSafe();
  if (selector === '') return;
  const url = c.matcher(urlPattern);
  const prune = (text) => {
    if (typeof text !== 'string' || !/^\s*</.test(text)) return text;
    let doc;
    try {
      doc = new DOMParser().parseFromString(text, 'text/xml');
    } catch (e) {
      return text;
    }
    if (doc.querySelector('parsererror') !== null) return text;
    if (selectorCheck !== '' && doc.querySelector(selectorCheck) === null) return text;
    const nodes = [];
    const xp = /^xpath\((.+)\)$/.exec(selector);
    if (xp) {
      const r = doc.evaluate(xp[1], doc, null, XPathResult.UNORDERED_NODE_SNAPSHOT_TYPE, null);
      for (let i = 0; i < r.snapshotLength; i++) nodes.push(r.snapshotItem(i));
    } else {
      nodes.push(...doc.querySelectorAll(selector));
    }
    if (nodes.length === 0) return text;
    for (const n of nodes) {
      if (n.nodeType === 2) n.ownerElement.removeAttribute(n.nodeName);
      else n.remove();
    }
    return new XMLSerializer().serializeToString(doc);
  };
  c.hookFetch((d) => url.test(d.url), (d, resp) =>
    resp.clone().text().then((t) => {
      const out = prune(t);
      return out === t ? resp : c.responseLike(resp, out);
    }));
  c.hookXhrResponse((d) => url.test(d.url), (d, xhr, value) => prune(value));
}

// @resource m3u-prune.js deps=veyra-safe.fn
function m3uPrune(pattern = '', urlPattern = '') {
  // Removes matching lines (ad segments) from HLS playlists.
  const c = veyraSafe();
  if (pattern === '') return;
  const re = c.toRegex(pattern);
  const url = c.matcher(urlPattern);
  const prune = (text) => {
    if (typeof text !== 'string' || !text.startsWith('#EXTM3U')) return text;
    const lines = text.split(/\r?\n/);
    const out = [];
    for (let i = 0; i < lines.length; i++) {
      if (re.test(lines[i])) {
        if (lines[i].startsWith('#EXTINF') && i + 1 < lines.length && !lines[i + 1].startsWith('#')) i++;
        continue;
      }
      out.push(lines[i]);
    }
    return out.join('\n');
  };
  c.hookFetch((d) => url.test(d.url), (d, resp) =>
    resp.clone().text().then((t) => {
      const out = prune(t);
      return out === t ? resp : c.responseLike(resp, out);
    }));
  c.hookXhrResponse((d) => url.test(d.url), (d, xhr, value) => prune(value));
}

// @resource trusted-replace-argument.js deps=veyra-safe.fn trusted
function trustedReplaceArgument(fnPath = '', argPos = '', argValue = '', ...rest) {
  // Replaces one argument (or "this") of each call of |fnPath| whose original argument matches
  // the optional "condition". |argValue|: a constant, or "repl:/regex/replacement/".
  const c = veyraSafe();
  if (fnPath === '' || argPos === '') return;
  const extra = c.extra(rest, 0);
  const cond = extra.condition ? c.toRegex(extra.condition) : null;
  const repl = /^repl:\/(.+)\/(.*)\/([gimsu]*)$/s.exec(argValue);
  let re = null;
  let to = '';
  let constant;
  if (repl) {
    try {
      re = new c.RegExp(repl[1], repl[3]);
    } catch (e) {
      return;
    }
    to = repl[2];
  } else {
    const k = c.constant(argValue, true);
    if (!k.ok) return;
    constant = k.value;
  }
  const pos = argPos === 'this' ? -1 : Number(argPos);
  c.hookMethod(fnPath, (target, thisArg, args) => {
    const index = pos < -1 ? args.length + pos : pos;
    const original = pos === -1 ? thisArg : args[index];
    if (cond !== null && !cond.test(String(original))) return c.apply(target, thisArg, args);
    const value = re !== null ? String(original).replace(re, to) : constant;
    if (pos === -1) return c.apply(target, value, args);
    const a = Array.from(args);
    a[index] = value;
    return c.apply(target, thisArg, a);
  });
}

// @resource trusted-replace-outbound-text.js deps=veyra-safe.fn trusted
function trustedReplaceOutboundText(fnPath = '', pattern = '', replacement = '', ...rest) {
  // Replaces |pattern| in the string |fnPath| returns (e.g. JSON.stringify) when "condition"
  // matches; "encoding", "base64" decodes/encodes around the replacement.
  const c = veyraSafe();
  if (fnPath === '' || pattern === '') return;
  const extra = c.extra(rest, 0);
  const cond = extra.condition ? c.toRegex(extra.condition) : null;
  const re = c.toRegex(pattern, pattern.startsWith('/') ? undefined : 'g');
  const b64 = extra.encoding === 'base64';
  c.hookMethod(fnPath, (target, thisArg, args) => {
    const out = c.apply(target, thisArg, args);
    if (typeof out !== 'string') return out;
    let text = out;
    if (b64) {
      try {
        text = atob(out);
      } catch (e) {
        return out;
      }
    }
    if (cond !== null && !cond.test(text)) return out;
    re.lastIndex = 0;
    const replaced = text.replace(re, replacement);
    if (replaced === text) return out;
    return b64 ? btoa(replaced) : replaced;
  });
}

// @resource trusted-edit-inbound-object.js deps=veyra-safe.fn,veyra-jsonpath.fn trusted
function trustedEditInboundObject(fnPath = '', argPos = '', query = '') {
  // Edits the object passed as argument |argPos| to |fnPath| (e.g. JSON.stringify) with a
  // JSONPath edit before the call.
  const c = veyraSafe();
  if (fnPath === '' || query === '') return;
  const jp = veyraJsonPath(query);
  if (jp === null) return;
  const pos = Number(argPos) || 0;
  c.hookMethod(fnPath, (target, thisArg, args) => {
    const o = args[pos];
    if (o !== null && typeof o === 'object') {
      try {
        jp.apply(o);
      } catch (e) {}
    }
    return c.apply(target, thisArg, args);
  });
}

// @resource trusted-edit-outbound-object.js deps=veyra-safe.fn,veyra-jsonpath.fn trusted
function trustedEditOutboundObject(fnPath = '', query = '') {
  const c = veyraSafe();
  if (fnPath === '' || query === '') return;
  const jp = veyraJsonPath(query);
  if (jp === null) return;
  c.hookMethod(fnPath, (target, thisArg, args) => {
    const o = c.apply(target, thisArg, args);
    if (o !== null && typeof o === 'object') {
      try {
        jp.apply(o);
      } catch (e) {}
    }
    return o;
  });
}

// @resource trusted-prevent-dom-bypass.js deps=veyra-safe.fn trusted
function trustedPreventDomBypass(methodPath = '', targetProp = '') {
  // Frames added through |methodPath| (e.g. Node.prototype.appendChild) get this window's
  // (hooked) |targetProp| (e.g. JSON.parse, fetch), so a page cannot use a fresh frame's
  // untouched copy.
  const c = veyraSafe();
  if (methodPath === '' || targetProp === '') return;
  c.hookMethod(methodPath, (target, thisArg, args) => {
    const out = c.apply(target, thisArg, args);
    try {
      const node = args[0];
      const frames = node instanceof HTMLIFrameElement ? [node] : node instanceof Element ? [...node.querySelectorAll('iframe')] : [];
      for (const f of frames) {
        const cw = f.contentWindow;
        if (!cw) continue;
        const mine = c.resolve(self, targetProp);
        const theirs = c.resolve(cw, targetProp);
        if (mine && theirs) theirs.owner[theirs.prop] = mine.owner[mine.prop];
      }
    } catch (e) {}
    return out;
  });
}

// @resource trusted-suppress-native-method.js deps=veyra-safe.fn trusted
function trustedSuppressNativeMethod(methodPath = '', signature = '', how = '', stack = '') {
  // Calls of |methodPath| whose arguments match |signature| ("|"-separated per argument) do
  // nothing (or throw with how="abort").
  const c = veyraSafe();
  if (methodPath === '' || signature === '') return;
  const sig = signature.split('|').map((s) => c.matcher(s));
  const st = stack === '' ? null : c.toRegex(stack);
  c.hookMethod(methodPath, (target, thisArg, args) => {
    let match = true;
    for (let i = 0; i < sig.length && match; i++) {
      const a = args[i];
      let text;
      if (a instanceof Element) text = `{"tagName":"${a.tagName}"}`;
      else if (a !== null && typeof a === 'object') {
        try {
          text = c.JSON_stringify(a);
        } catch (e) {
          text = String(a);
        }
      } else text = String(a);
      if (!sig[i].test(text)) match = false;
    }
    if (match && st !== null && !st.test(new c.Error().stack || '')) match = false;
    if (!match) return c.apply(target, thisArg, args);
    if (how === 'abort') throw new ReferenceError('suppressed');
    return undefined;
  });
}

// @resource trusted-override-element-method.js deps=veyra-safe.fn trusted
function trustedOverrideElementMethod(methodPath = '', selector = '', disposition = '') {
  const c = veyraSafe();
  if (methodPath === '' || selector === '') return;
  c.hookMethod(methodPath, (target, thisArg, args) => {
    let hit = false;
    try {
      hit = thisArg instanceof Element && thisArg.matches(selector);
    } catch (e) {}
    if (!hit) return c.apply(target, thisArg, args);
    if (disposition === 'throw') throw new ReferenceError('overridden');
    if (disposition === '') return undefined;
    const k = c.constant(disposition, true);
    return k.ok ? k.value : undefined;
  });
}
