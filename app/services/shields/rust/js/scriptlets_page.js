// Veyra Shields scriptlets, part 2: properties, timers, events, storage and the DOM. Format and
// licence: see scriptlets.js.

// @resource set-constant.js aliases=set.js deps=veyra-safe.fn,veyra-chain.fn,veyra-setconstant.fn
function setConstant(chain = '', raw = '', how = '') {
  // Makes window.<chain> always read as a constant (undefined, false, noopFunc, ...).
  setConstantImpl(chain, raw, how, false);
}

// @resource trusted-set-constant.js aliases=trusted-set.js deps=veyra-safe.fn,veyra-chain.fn,veyra-setconstant.fn trusted
function trustedSetConstant(chain = '', raw = '', how = '') {
  setConstantImpl(chain, raw, how, true);
}

// @resource veyra-setconstant.fn deps=veyra-safe.fn,veyra-chain.fn
function setConstantImpl(chain, raw, how, trusted) {
  const c = veyraSafe();
  if (chain === '') return;
  const k = c.constant(raw, trusted);
  if (!k.ok) return;
  let value = k.value;
  if (how === 'asFunction') {
    const v = value;
    value = function () { return v; };
  } else if (how === 'asCallback') {
    const v = value;
    value = function () { return function () { return v; }; };
  } else if (how === 'asResolved') {
    value = c.Promise.resolve(value);
  } else if (how === 'asRejected') {
    value = c.Promise.reject(value);
  }
  veyraChain(chain, (owner, prop) => {
    let desc;
    try {
      desc = c.getOwnPropertyDescriptor(owner, prop);
    } catch (e) {
      return;
    }
    if (desc && desc.configurable === false) {
      try {
        if (desc.writable) owner[prop] = value;
      } catch (e) {}
      return;
    }
    try {
      c.defineProperty(owner, prop, {
        configurable: true,
        enumerable: desc ? desc.enumerable : true,
        get() { return value; },
        set(v) {},
      });
    } catch (e) {}
  });
}

// @resource abort-on-property-read.js aliases=aopr.js deps=veyra-safe.fn,veyra-chain.fn
function abortOnPropertyRead(chain = '') {
  const c = veyraSafe();
  if (chain === '') return;
  const magic = 'aopr' + Math.floor(Math.random() * 1e9).toString(36);
  veyraChain(chain, (owner, prop) => {
    try {
      c.defineProperty(owner, prop, {
        configurable: true,
        get() { throw new ReferenceError(magic); },
        set(v) {},
      });
    } catch (e) {}
  });
}

// @resource abort-on-property-write.js aliases=aopw.js deps=veyra-safe.fn,veyra-chain.fn
function abortOnPropertyWrite(chain = '') {
  const c = veyraSafe();
  if (chain === '') return;
  const magic = 'aopw' + Math.floor(Math.random() * 1e9).toString(36);
  veyraChain(chain, (owner, prop) => {
    try {
      const value = owner[prop];
      c.defineProperty(owner, prop, {
        configurable: true,
        get() { return value; },
        set(v) { throw new ReferenceError(magic); },
      });
    } catch (e) {}
  });
}

// @resource abort-current-script.js aliases=acs.js,abort-current-inline-script.js,acis.js deps=veyra-safe.fn,veyra-chain.fn
function abortCurrentScript(chain = '', needle = '', context = '') {
  // Throws when a script (whose text or address matches |needle|) touches window.<chain>.
  const c = veyraSafe();
  if (chain === '') return;
  const test = c.matcher(needle);
  const ctx = context === '' ? null : c.toRegex(context);
  const magic = 'acs' + Math.floor(Math.random() * 1e9).toString(36);
  const check = () => {
    const e = document.currentScript;
    if (!(e instanceof HTMLScriptElement)) return;
    const src = e.src;
    if (ctx !== null && !ctx.test(src)) return;
    if (!test.any && !test.test(src === '' ? e.textContent : src)) return;
    throw new ReferenceError(magic);
  };
  veyraChain(chain, (owner, prop) => {
    let desc;
    try {
      desc = c.getOwnPropertyDescriptor(owner, prop);
    } catch (e) {
      return;
    }
    if (desc && desc.configurable === false) return;
    let value = desc && !desc.get ? desc.value : undefined;
    const getter = desc && desc.get;
    const setter = desc && desc.set;
    try {
      c.defineProperty(owner, prop, {
        configurable: true,
        get() {
          check();
          return getter ? c.apply(getter, this, []) : value;
        },
        set(v) {
          check();
          if (setter) c.apply(setter, this, [v]);
          else value = v;
        },
      });
    } catch (e) {}
  });
  c.apply(c.addEventListener, self, ['error', (ev) => {
    if (typeof ev.message === 'string' && ev.message.includes(magic)) ev.preventDefault();
  }, true]);
}

// @resource abort-on-stack-trace.js aliases=aost.js deps=veyra-safe.fn,veyra-chain.fn
function abortOnStackTrace(chain = '', needle = '') {
  const c = veyraSafe();
  if (chain === '') return;
  const test = c.matcher(needle === 'inlineScript' ? location.href.split('#')[0] : needle);
  const magic = 'aost' + Math.floor(Math.random() * 1e9).toString(36);
  const check = () => {
    const stack = new c.Error().stack || '';
    if (test.test(stack.split('\n').slice(2).join('\n'))) throw new ReferenceError(magic);
  };
  veyraChain(chain, (owner, prop) => {
    try {
      let value = owner[prop];
      c.defineProperty(owner, prop, {
        configurable: true,
        get() { check(); return value; },
        set(v) { check(); value = v; },
      });
    } catch (e) {}
  });
}

// @resource no-setTimeout-if.js aliases=nostif.js,prevent-setTimeout.js,setTimeout-defuser.js deps=veyra-safe.fn,veyra-timer.fn
function noSetTimeoutIf(needle = '', delay = '') {
  veyraTimerDefuse('setTimeout', needle, delay);
}

// @resource no-setInterval-if.js aliases=nosiif.js,prevent-setInterval.js,setInterval-defuser.js deps=veyra-safe.fn,veyra-timer.fn
function noSetIntervalIf(needle = '', delay = '') {
  veyraTimerDefuse('setInterval', needle, delay);
}

// @resource veyra-timer.fn deps=veyra-safe.fn
function veyraTimerDefuse(name, needle, delay) {
  const c = veyraSafe();
  const test = c.matcher(needle);
  let delayNot = false;
  let d = String(delay);
  if (d.startsWith('!')) {
    delayNot = true;
    d = d.slice(1);
  }
  const want = d === '' ? null : Number(d);
  c.hookMethod(name, (target, thisArg, args) => {
    const t = Number(args[1]) || 0;
    const delayOk = want === null || ((t === want) !== delayNot);
    if (delayOk && test.test(c.fnText(args[0]))) {
      const a = Array.from(args);
      a[0] = function () {};
      return c.apply(target, thisArg, a);
    }
    return c.apply(target, thisArg, args);
  });
}

// @resource no-requestAnimationFrame-if.js aliases=norafif.js,prevent-requestAnimationFrame.js deps=veyra-safe.fn
function noRequestAnimationFrameIf(needle = '') {
  const c = veyraSafe();
  const test = c.matcher(needle);
  c.hookMethod('requestAnimationFrame', (target, thisArg, args) => {
    if (!test.test(c.fnText(args[0]))) return c.apply(target, thisArg, args);
    return c.apply(target, thisArg, [function () {}]);
  });
}

// @resource nano-setTimeout-booster.js aliases=nano-stb.js,adjust-setTimeout.js deps=veyra-safe.fn,veyra-boost.fn
function nanoSetTimeoutBooster(needle = '', delay = '', boost = '') {
  veyraTimerBoost('setTimeout', needle, delay, boost);
}

// @resource nano-setInterval-booster.js aliases=nano-sib.js,adjust-setInterval.js deps=veyra-safe.fn,veyra-boost.fn
function nanoSetIntervalBooster(needle = '', delay = '', boost = '') {
  veyraTimerBoost('setInterval', needle, delay, boost);
}

// @resource veyra-boost.fn deps=veyra-safe.fn
function veyraTimerBoost(name, needle, delay, boost) {
  const c = veyraSafe();
  const test = c.matcher(needle);
  const anyDelay = delay === '*';
  const want = delay === '' ? 1000 : Number(delay);
  let factor = boost === '' ? 0.05 : Number(boost);
  if (!(factor >= 0.001 && factor <= 50)) factor = 0.05;
  c.hookMethod(name, (target, thisArg, args) => {
    const t = Number(args[1]) || 0;
    if ((anyDelay || t === want) && test.test(c.fnText(args[0]))) {
      const a = Array.from(args);
      a[1] = t * factor;
      return c.apply(target, thisArg, a);
    }
    return c.apply(target, thisArg, args);
  });
}

// @resource addEventListener-defuser.js aliases=aeld.js,prevent-addEventListener.js deps=veyra-safe.fn
function addEventListenerDefuser(type = '', needle = '') {
  const c = veyraSafe();
  const types = c.matcher(type);
  const handlers = c.matcher(needle);
  const P = self.EventTarget.prototype;
  P.addEventListener = new c.Proxy(P.addEventListener, {
    apply(target, thisArg, args) {
      let text = '';
      try {
        const h = args[1];
        text = typeof h === 'function' ? c.fnText(h) : h && typeof h.handleEvent === 'function' ? c.fnText(h.handleEvent) : String(h);
      } catch (e) {}
      if (types.test(String(args[0])) && handlers.test(text)) return undefined;
      return c.apply(target, thisArg, args);
    },
  });
}

// @resource no-window-open-if.js aliases=nowoif.js,prevent-window-open.js,window.open-defuser.js deps=veyra-safe.fn
function noWindowOpenIf(needle = '', delay = '') {
  const c = veyraSafe();
  const invert = needle === '0';
  const test = c.matcher(needle === '1' || needle === '0' ? '' : needle);
  c.hookMethod('open', (target, thisArg, args) => {
    const url = args.length ? String(args[0]) : '';
    if (test.test(url) === invert) return c.apply(target, thisArg, args);
    if (delay === '') return null;
    // A decoy window that does nothing (for pages that check what open() returned).
    return new c.Proxy(self, {
      get(t, prop) {
        if (prop === 'closed') return false;
        const v = t[prop];
        return typeof v === 'function' ? function () {} : v;
      },
      set() { return true; },
    });
  });
}

// @resource disable-newtab-links.js deps=veyra-safe.fn
function disableNewtabLinks() {
  const c = veyraSafe();
  c.apply(c.addEventListener, document, ['click', (ev) => {
    let e = ev.target;
    while (e && e.localName !== 'a') e = e.parentElement;
    if (e && e.getAttribute('target') === '_blank') {
      ev.stopPropagation();
      ev.preventDefault();
    }
  }, true]);
}

// @resource veyra-defuse-overlays.js aliases=defuse-overlays.js deps=veyra-safe.fn,veyra-domrun.fn
function veyraDefuseOverlays(selector = '', behavior = 'stay') {
  // Click-catchers (SEC-023): the elements matching |selector| (or, without one, invisible layers over
  // at least half of the window: nothing drawn, or opacity under 0.1) stop taking clicks.
  const big = (e) => {
    const r = e.getBoundingClientRect();
    const w = Math.min(r.right, innerWidth) - Math.max(r.left, 0);
    const h = Math.min(r.bottom, innerHeight) - Math.max(r.top, 0);
    return w > 0 && h > 0 && w * h >= 0.5 * innerWidth * innerHeight;
  };
  const invisible = (e) => {
    const s = getComputedStyle(e);
    if (Number(s.opacity) < 0.1) return true;
    const clear = s.backgroundColor === 'transparent' || /rgba\([^)]*,\s*0\)$/.test(s.backgroundColor);
    return clear && s.backgroundImage === 'none' && e.textContent.trim() === '' &&
      !e.querySelector('img,video,canvas,svg,picture,object,embed');
  };
  veyraDomRun(() => {
    const list = selector !== '' ? document.querySelectorAll(selector)
      : document.querySelectorAll('body a[href], body iframe, body div, body span');
    for (const e of list) {
      if (e.style.getPropertyValue('pointer-events') === 'none') continue;
      if (selector === '') {
        const pos = getComputedStyle(e).position;
        if ((pos !== 'fixed' && pos !== 'absolute') || !big(e) || !invisible(e)) continue;
      }
      e.style.setProperty('pointer-events', 'none', 'important');
    }
  }, behavior);
}

// @resource refresh-defuser.js aliases=prevent-refresh.js deps=veyra-safe.fn
function refreshDefuser(delay = '') {
  const c = veyraSafe();
  c.runAt(() => {
    const meta = document.querySelector('meta[http-equiv="refresh" i][content]');
    if (meta === null) return;
    const s = Number(String(meta.getAttribute('content')).split(/[;,]/)[0]) || 0;
    const ms = delay === '' ? s * 500 : Number(delay) * 1000;
    c.setTimeout(() => window.stop(), ms);
  }, 'interactive');
}

// @resource noeval-if.js aliases=prevent-eval-if.js deps=veyra-safe.fn
function noevalIf(needle = '') {
  const c = veyraSafe();
  const test = c.matcher(needle);
  c.hookMethod('eval', (target, thisArg, args) => (test.test(String(args[0])) ? undefined : c.apply(target, thisArg, args)));
}

// @resource noeval.js aliases=silent-noeval.js deps=veyra-safe.fn
function noeval() {
  const c = veyraSafe();
  c.hookMethod('eval', () => undefined);
}

// @resource nowebrtc.js deps=veyra-safe.fn
function nowebrtc() {
  const c = veyraSafe();
  const Fake = function () {
    this.close = function () {};
    this.createDataChannel = function () {};
    this.createOffer = function () { return c.Promise.resolve(); };
    this.setRemoteDescription = function () { return c.Promise.resolve(); };
  };
  for (const name of ['RTCPeerConnection', 'webkitRTCPeerConnection']) {
    try {
      if (name in self) self[name] = Fake;
    } catch (e) {}
  }
}

// @resource alert-buster.js deps=veyra-safe.fn
function alertBuster() {
  const c = veyraSafe();
  c.hookMethod('alert', () => undefined);
}

// @resource window-close-if.js deps=veyra-safe.fn
function windowCloseIf(needle = '') {
  // The page may not close its window while its URL matches |needle| (empty: always).
  const c = veyraSafe();
  const test = c.matcher(needle);
  c.hookMethod('close', (target, thisArg, args) =>
    test.test(String(self.location.href)) ? undefined : c.apply(target, thisArg, args));
}

// @resource prevent-canvas.js deps=veyra-safe.fn
function preventCanvas(contextType = '') {
  // canvas.getContext(type) returns null for types matching |contextType| (empty: every type).
  const c = veyraSafe();
  const test = c.matcher(contextType);
  c.hookMethod('HTMLCanvasElement.prototype.getContext', (target, thisArg, args) =>
    test.test(String(args[0])) ? null : c.apply(target, thisArg, args));
}

// @resource fuckadblock.js-3.2.0 aliases=fuckadblock.js,nofab.js,fuckadblock.js-3.2.0.js,nofab,nobab.js,nobab,bab-defuser.js deps=veyra-safe.fn
function noFuckAdblock() {
  // Defuses FuckAdBlock / BlockAdBlock: an instance that never detects anything.
  const Fab = function () {};
  Fab.prototype.check = function () { return true; };
  Fab.prototype.clearEvent = function () {};
  Fab.prototype.emitEvent = function () {};
  Fab.prototype.on = function (detected, fn) {
    if (!detected) fn();
    return this;
  };
  Fab.prototype.onDetected = function () { return this; };
  Fab.prototype.onNotDetected = function (fn) {
    fn();
    return this;
  };
  Fab.prototype.setOption = function () {};
  const fab = new Fab();
  const define = (name, value) => {
    try {
      Object.defineProperty(self, name, { value, configurable: true, writable: true });
    } catch (e) {}
  };
  define('FuckAdBlock', Fab);
  define('BlockAdBlock', Fab);
  define('SniffAdBlock', Fab);
  define('fuckAdBlock', fab);
  define('blockAdBlock', fab);
  define('sniffAdBlock', fab);
}

// @resource popads-dummy.js deps=veyra-safe.fn
function popadsDummy() {
  try {
    delete self.PopAds;
    delete self.popns;
    Object.defineProperties(self, { PopAds: { value: {} }, popns: { value: {} } });
  } catch (e) {}
}

// @resource veyra-safevalue.fn
function veyraSafeValue(v) {
  // Values non-trusted rules may store (cookies, storage): consent words and small numbers.
  return /^(?:|true|false|yes|no|y|n|on|off|ok|accept|accepted|notaccepted|allow|allowed|disallow|deny|denied|approve|approved|reject|rejected|necessary|essential|nonessential|checked|unchecked|dismiss|dismissed|enable|enabled|disable|disabled|hide|hidden|undefined|null|emptyArr|emptyObj|\$remove\$|-?\d{1,5})$/i.test(v);
}

// @resource veyra-cookie.fn
function veyraSetCookie(name, value, expires, path) {
  // Returns true if the cookie changed.
  const enc = (s) => encodeURIComponent(s);
  const remove = value === '$remove$';
  const next = `${enc(name)}=${remove ? '' : enc(value)}`;
  const old = document.cookie.split(/;\s*/).find((p) => p.startsWith(enc(name) + '='));
  if (!remove && old === next) return false;
  let s = next;
  if (expires !== '') s += `; expires=${expires}`;
  if (remove) s += '; max-age=0';
  if (path !== 'none') s += `; path=${path === '' ? '/' : path}`;
  document.cookie = s;
  return true;
}

// @resource set-cookie.js deps=veyra-cookie.fn,veyra-safevalue.fn
function setCookie(name = '', value = '', path = '') {
  if (name === '' || !veyraSafeValue(value)) return;
  veyraSetCookie(name, value, '', path);
}

// @resource set-cookie-reload.js deps=veyra-cookie.fn,veyra-safevalue.fn
function setCookieReload(name = '', value = '', path = '') {
  if (name === '' || !veyraSafeValue(value)) return;
  if (veyraSetCookie(name, value, '', path)) location.reload();
}

// @resource trusted-set-cookie.js deps=veyra-cookie.fn trusted
function trustedSetCookie(name = '', value = '', offset = '', path = '') {
  if (name === '') return;
  const v = value.replace('$now$', String(Date.now())).replace('$currentDate$', new Date().toUTCString());
  let expires = '';
  if (offset !== '') {
    const units = { '1day': 86400, '1year': 31536000 };
    const s = units[offset] || Number(offset);
    if (s > 0) expires = new Date(Date.now() + s * 1000).toUTCString();
  }
  veyraSetCookie(name, v, expires, path);
}

// @resource trusted-set-cookie-reload.js deps=veyra-cookie.fn trusted
function trustedSetCookieReload(name = '', value = '', offset = '', path = '') {
  if (name === '') return;
  if (veyraSetCookie(name, value, '', path)) location.reload();
}

// @resource remove-cookie.js aliases=cookie-remover.js deps=veyra-safe.fn
function removeCookie(needle = '') {
  const c = veyraSafe();
  const test = c.matcher(needle);
  const remove = () => {
    for (const part of document.cookie.split(';')) {
      const name = part.split('=')[0].trim();
      if (name === '' || !test.test(decodeURIComponent(name))) continue;
      const host = location.hostname;
      const domains = ['', host, '.' + host];
      const dot = host.indexOf('.');
      if (dot > 0) domains.push(host.slice(dot), host.slice(dot + 1));
      for (const d of domains) document.cookie = `${name}=; max-age=0; path=/${d ? '; domain=' + d : ''}`;
    }
  };
  remove();
  c.apply(c.addEventListener, self, ['beforeunload', remove]);
}

// @resource veyra-storage.fn
function veyraSetStorage(which, key, value) {
  try {
    const s = self[which];
    if (value === '$remove$') {
      const m = /^\/(.+)\/([a-z]*)$/.exec(key);
      if (m) {
        const r = new RegExp(m[1], m[2]);
        for (let i = s.length - 1; i >= 0; i--) {
          const k = s.key(i);
          if (k !== null && r.test(k)) s.removeItem(k);
        }
      } else {
        s.removeItem(key);
      }
      return;
    }
    const words = { emptyArr: '[]', emptyObj: '{}' };
    s.setItem(key, Object.prototype.hasOwnProperty.call(words, value) ? words[value] : value);
  } catch (e) {}
}

// @resource set-local-storage-item.js deps=veyra-storage.fn,veyra-safevalue.fn
function setLocalStorageItem(key = '', value = '') {
  if (key !== '' && veyraSafeValue(value)) veyraSetStorage('localStorage', key, value);
}

// @resource set-session-storage-item.js deps=veyra-storage.fn,veyra-safevalue.fn
function setSessionStorageItem(key = '', value = '') {
  if (key !== '' && veyraSafeValue(value)) veyraSetStorage('sessionStorage', key, value);
}

// @resource trusted-set-local-storage-item.js deps=veyra-storage.fn trusted
function trustedSetLocalStorageItem(key = '', value = '') {
  if (key === '') return;
  veyraSetStorage('localStorage', key, value.replace('$now$', String(Date.now())).replace('$currentDate$', new Date().toUTCString()));
}

// @resource trusted-set-session-storage-item.js deps=veyra-storage.fn trusted
function trustedSetSessionStorageItem(key = '', value = '') {
  if (key !== '') veyraSetStorage('sessionStorage', key, value);
}

// @resource remove-node-text.js aliases=rmnt.js deps=veyra-safe.fn,veyra-scripttext.fn
function removeNodeText(nodeName = '', needle = '', ...rest) {
  // Empties matching nodes (a script before it runs) whose text matches |needle|.
  const c = veyraSafe();
  if (nodeName === '' || needle === '') return;
  const re = c.toRegex(needle);
  const extra = c.extra(rest, 0);
  const cond = extra.condition ? c.toRegex(extra.condition) : null;
  veyraNodeText(nodeName, (node, text) => {
    if (!re.test(text) || (cond !== null && !cond.test(text))) return;
    try {
      node.textContent = '';
    } catch (e) {}
  }, rest.includes('stay'));
}

// @resource replace-node-text.js aliases=rpnt.js deps=veyra-safe.fn,veyra-scripttext.fn,veyra-rpnt.fn
function replaceNodeText(nodeName = '', pattern = '', replacement = '', ...rest) {
  veyraReplaceNodeText(nodeName, pattern, replacement, rest);
}

// @resource trusted-replace-node-text.js aliases=trusted-rpnt.js deps=veyra-safe.fn,veyra-scripttext.fn,veyra-rpnt.fn trusted
function trustedReplaceNodeText(nodeName = '', pattern = '', replacement = '', ...rest) {
  veyraReplaceNodeText(nodeName, pattern, replacement, rest);
}

// @resource veyra-rpnt.fn deps=veyra-safe.fn,veyra-scripttext.fn
function veyraReplaceNodeText(nodeName, pattern, replacement, rest) {
  const c = veyraSafe();
  if (nodeName === '' || pattern === '') return;
  const re = c.toRegex(pattern, pattern.startsWith('/') ? undefined : 'g');
  const extra = c.extra(rest, 0);
  const cond = extra.condition ? c.toRegex(extra.condition) : null;
  veyraNodeText(nodeName, (node, text) => {
    if (cond !== null && !cond.test(text)) return;
    re.lastIndex = 0;
    if (!re.test(text)) return;
    re.lastIndex = 0;
    try {
      node.textContent = text.replace(re, replacement);
    } catch (e) {}
  }, rest.includes('stay'));
}

// @resource veyra-domrun.fn deps=veyra-safe.fn
function veyraDomRun(run, behavior) {
  // uBlock-style "behavior": "asap" (now), "complete" (at load), "stay" (keep watching).
  const c = veyraSafe();
  const b = String(behavior);
  const go = () => {
    try {
      run();
    } catch (e) {}
    c.observe(run, b.includes('stay') ? 0 : 15000);
  };
  if (b.includes('asap') && document.documentElement) go();
  else c.runAt(go, b.includes('complete') ? 'complete' : 'interactive');
}

// @resource remove-attr.js aliases=ra.js deps=veyra-safe.fn,veyra-domrun.fn
function removeAttr(attrs = '', selector = '', behavior = '') {
  if (attrs === '') return;
  const names = attrs.split(/\s*\|\s*/).filter((a) => a !== '');
  const sel = selector !== '' ? selector : names.map((a) => `[${CSS.escape(a)}]`).join(',');
  veyraDomRun(() => {
    for (const e of document.querySelectorAll(sel)) for (const a of names) e.removeAttribute(a);
  }, behavior);
}

// @resource remove-class.js aliases=rc.js deps=veyra-safe.fn,veyra-domrun.fn
function removeClass(classes = '', selector = '', behavior = '') {
  if (classes === '') return;
  const names = classes.split(/\s*\|\s*/).filter((a) => a !== '');
  const sel = selector !== '' ? selector : names.map((n) => '.' + CSS.escape(n)).join(',');
  veyraDomRun(() => {
    for (const e of document.querySelectorAll(sel)) e.classList.remove(...names);
  }, behavior);
}

// @resource veyra-setattr.fn deps=veyra-safe.fn,veyra-domrun.fn
function veyraSetAttr(selector, attr, value, behavior, copy) {
  const names = attr.split(/\s*,\s*/);
  veyraDomRun(() => {
    for (const e of document.querySelectorAll(selector)) {
      for (const a of names) {
        const v = copy ? e.getAttribute(value.slice(1, -1)) : value;
        if (v !== null && e.getAttribute(a) !== v) e.setAttribute(a, v);
      }
    }
  }, behavior);
}

// @resource set-attr.js deps=veyra-safe.fn,veyra-domrun.fn,veyra-setattr.fn
function setAttr(selector = '', attr = '', value = '', behavior = '') {
  if (selector === '' || attr === '') return;
  const copy = /^\[.+\]$/.test(value);
  if (!copy && !/^(?:|true|false|-?\d{1,5}|on|off)$/.test(value)) return;
  veyraSetAttr(selector, attr, value, behavior, copy);
}

// @resource trusted-set-attr.js deps=veyra-safe.fn,veyra-domrun.fn,veyra-setattr.fn trusted
function trustedSetAttr(selector = '', attr = '', value = '', behavior = '') {
  if (selector !== '' && attr !== '') veyraSetAttr(selector, attr, value, behavior, /^\[.+\]$/.test(value));
}

// @resource href-sanitizer.js deps=veyra-safe.fn,veyra-domrun.fn
function hrefSanitizer(selector = '', source = '') {
  if (selector === '') return;
  veyraDomRun(() => {
    for (const a of document.querySelectorAll(selector)) {
      let to = '';
      if (source === '' || source === '[text]') to = a.textContent.trim();
      else if (source.startsWith('?')) {
        try {
          to = new URL(a.href).searchParams.get(source.slice(1)) || '';
        } catch (e) {}
      } else if (/^\[.+\]$/.test(source)) to = a.getAttribute(source.slice(1, -1)) || '';
      try {
        const u = new URL(to, location.href);
        if ((u.protocol === 'https:' || u.protocol === 'http:') && a.href !== u.href) a.setAttribute('href', u.href);
      } catch (e) {}
    }
  }, 'stay');
}

// @resource prevent-innerHTML.js deps=veyra-safe.fn
function preventInnerHTML(selector = '', pattern = '') {
  const c = veyraSafe();
  const test = c.matcher(pattern);
  const desc = c.getOwnPropertyDescriptor(Element.prototype, 'innerHTML');
  if (!desc || !desc.set) return;
  c.defineProperty(Element.prototype, 'innerHTML', {
    configurable: true,
    enumerable: desc.enumerable,
    get: desc.get,
    set: new c.Proxy(desc.set, {
      apply(target, el, args) {
        let hit = false;
        try {
          hit = (selector === '' || el.matches(selector)) && test.test(String(args[0]));
        } catch (e) {}
        return hit ? undefined : c.apply(target, el, args);
      },
    }),
  });
}

// @resource trusted-click-element.js deps=veyra-safe.fn trusted
function trustedClickElement(selectors = '', extraMatch = '', delay = '') {
  // Clicks each selector in turn as it appears (cookie banners), for up to 10 s.
  const c = veyraSafe();
  if (selectors === '') return;
  const list = selectors.split(/\s*,\s*/).filter((s) => s !== '');
  const pause = Math.min(Math.max(Number(delay) || 1, 1), 10000);
  for (const part of extraMatch === '' ? [] : extraMatch.split(/\s*,\s*/)) {
    const m = /^(cookie|localStorage):(.+)$/.exec(part);
    if (m === null) continue;
    const re = c.toRegex(m[2]);
    let ok = false;
    if (m[1] === 'cookie') ok = re.test(document.cookie);
    else {
      try {
        for (let i = 0; i < localStorage.length && !ok; i++) ok = re.test(localStorage.key(i));
      } catch (e) {}
    }
    if (!ok) return;
  }
  const started = Date.now();
  const next = () => {
    if (list.length === 0 || Date.now() - started > 10000) return;
    const e = document.querySelector(list[0]);
    if (e === null) {
      c.setTimeout(next, 200);
      return;
    }
    list.shift();
    try {
      e.click();
    } catch (err) {}
    c.setTimeout(next, pause);
  };
  c.runAt(() => c.setTimeout(next, pause), 'interactive');
}

// @resource trusted-create-html.js deps=veyra-safe.fn trusted
function trustedCreateHTML(parentSelector = '', html = '', duration = '') {
  const c = veyraSafe();
  if (parentSelector === '' || html === '') return;
  c.runAt(() => {
    const parent = document.querySelector(parentSelector);
    if (parent === null) return;
    const t = document.createElement('template');
    t.innerHTML = html;
    const nodes = [...t.content.childNodes];
    parent.append(...nodes);
    const ms = Number(duration);
    if (ms > 0) c.setTimeout(() => nodes.forEach((n) => n.remove()), ms);
  }, 'interactive');
}

// @resource spoof-css.js deps=veyra-safe.fn
function spoofCSS(selector = '', ...pairs) {
  // getComputedStyle() reports |pairs| ("display", "block", ...) for elements matching
  // |selector| (ad-block detectors read these).
  const c = veyraSafe();
  if (selector === '' || pairs.length < 2) return;
  const props = {};
  for (let i = 0; i + 1 < pairs.length; i += 2) props[pairs[i]] = pairs[i + 1];
  const camel = (s) => s.replace(/-([a-z])/g, (m, x) => x.toUpperCase());
  c.hookMethod('getComputedStyle', (target, thisArg, args) => {
    const style = c.apply(target, thisArg, args);
    try {
      if (!(args[0] instanceof Element) || !args[0].matches(selector)) return style;
    } catch (e) {
      return style;
    }
    return new c.Proxy(style, {
      get(t, prop) {
        if (typeof prop === 'string') {
          for (const k in props) if (prop === k || prop === camel(k)) return props[k];
          if (prop === 'getPropertyValue') return (name) => (name in props ? props[name] : t.getPropertyValue(name));
        }
        const v = t[prop];
        return typeof v === 'function' ? v.bind(t) : v;
      },
    });
  });
}

// @resource prevent-clipboard-write.js deps=veyra-safe.fn
function preventClipboardWrite() {
  const c = veyraSafe();
  try {
    if (navigator.clipboard) navigator.clipboard.writeText = () => c.Promise.resolve();
  } catch (e) {}
  c.hookMethod('Document.prototype.execCommand', (target, thisArg, args) =>
    String(args[0]).toLowerCase() === 'copy' ? false : c.apply(target, thisArg, args));
}
