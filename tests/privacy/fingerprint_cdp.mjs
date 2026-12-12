// Driver of tests/privacy/fingerprint_e2e.ps1 and fingerprint_e2e_mac.sh (PRIV-013, PRIV-021, PRIV-018 survey,
// PRIV-010 storage partitioning).
//   node fingerprint_cdp.mjs <cdpPort> <fixturePort> [reportJson|-]
// Serves its own loopback pages (http://127.0.0.1:<fixturePort> = the site, http://localhost:<fixturePort> = another
// site), opens them in the browser's first tab over the test-only CDP port (no desktop input) and checks what a web
// page can learn or make the browser send:
//   checked (PASS/FAIL): Sec-GPC header + navigator.globalPrivacyControl; no hyperlink-auditing pings (<a ping>);
//     no "Veyra"/"CEF" in the User-Agent, client hints or anything a page can enumerate; Veyra's page scripts leave
//     the commonly inspected built-ins native; navigator.webdriver false; third-party storage partitioned.
//   reported (INFO, the fingerprint survey): headers (Accept-Language, client hints, DNT), navigator / screen values,
//     high-entropy client hints, canvas / WebGL / audio readouts (stable = not randomized), font list, battery,
//     media devices, Privacy Sandbox APIs, speech voices.
// Prints "PASS|FAIL|INFO <what>" lines; exits 1 on any failure. The JSON report (all readouts) goes to reportJson.
import { createServer } from 'node:http';
import { writeFileSync } from 'node:fs';

const [cdpPort, fixturePort, reportPath] = process.argv.slice(2);
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
let failed = 0;
const report = { checks: [], info: {} };
const check = (ok, what, detail = '') => {
  console.log(`${ok ? 'PASS' : 'FAIL'}  ${what}${detail ? ` (${detail})` : ''}`);
  report.checks.push({ what, ok, detail });
  if (!ok) failed++;
  return ok;
};
const info = (what, value) => {
  report.info[what] = value;
  const text = typeof value === 'string' ? value : JSON.stringify(value);
  console.log(`INFO  ${what}: ${text.length > 400 ? `${text.slice(0, 400)}...` : text}`);
};
setTimeout(() => {
  console.log('FAIL  driver watchdog: still running after 4 minutes');
  process.exit(1);
}, 240000).unref();

// ------------------------------------------------------------------ fixture server

const SITE = `http://127.0.0.1:${fixturePort}`;
const OTHER = `http://localhost:${fixturePort}`;
const seen = []; // { path, host, headers }
let pings = 0;
const page = (body) => `<!doctype html><html><head><meta charset="utf-8"><title>probe</title></head><body>${body}</body></html>`;
const server = createServer((req, res) => {
  const url = new URL(req.url, `http://${req.headers.host}`);
  seen.push({ path: url.pathname, host: req.headers.host, method: req.method, headers: req.headers });
  if (url.pathname === '/ping' || req.headers['ping-to'] || req.headers['content-type'] === 'text/ping') {
    pings++;
    res.writeHead(204).end();
    return;
  }
  // Ask for every client hint, so the next request shows what the browser hands out.
  const hints = 'Sec-CH-UA-Full-Version-List, Sec-CH-UA-Platform-Version, Sec-CH-UA-Arch, Sec-CH-UA-Model, ' +
    'Sec-CH-UA-Bitness, Sec-CH-UA-WoW64, Sec-CH-UA-Form-Factors, Sec-CH-Device-Memory, Sec-CH-DPR, Sec-CH-Viewport-Width';
  const html = { 'Content-Type': 'text/html; charset=utf-8', 'Cache-Control': 'no-store', 'Accept-CH': hints };
  if (url.pathname === '/probe.html') {
    res.writeHead(200, html).end(page(`<p>Fingerprint probe</p>
      <iframe name="sink" src="about:blank" width="10" height="10"></iframe>
      <a id="pinglink" href="/landing.html" ping="/ping ${OTHER}/ping" target="sink">link with ping</a>
      <iframe id="third" src="${OTHER}/store.html" width="10" height="10"></iframe>`));
  } else if (url.pathname === '/landing.html' || url.pathname === '/frame.html') {
    res.writeHead(200, html).end(page('landing'));
  } else if (url.pathname === '/store.html') {
    // Embedded under 127.0.0.1: writes a value; opened at the top level: reads it back.
    res.writeHead(200, html).end(page(`<script>
      if (window.top !== window) { try { localStorage.setItem('fp-partition', 'embedded'); } catch (e) {} }
      document.title = 'store ' + (localStorage.getItem('fp-partition') || 'empty');
    </script>`));
  } else {
    res.writeHead(404).end();
  }
});
await new Promise((r) => server.listen(Number(fixturePort), '127.0.0.1', r));
// localhost also resolves to ::1; listen there too when possible.
const server6 = createServer((req, res) => server.emit('request', req, res));
await new Promise((r) => server6.once('error', () => r()).listen(Number(fixturePort), '::1', r));

// ------------------------------------------------------------------ CDP

const targets = async () => {
  try {
    return await (await fetch(`http://127.0.0.1:${cdpPort}/json/list`)).json();
  } catch {
    return [];
  }
};
async function attachTab(ms = 60000) {
  for (let waited = 0; waited < ms; waited += 300) {
    const t = (await targets()).find((x) => x.type === 'page' && !x.url.startsWith('veyra://') && !x.url.startsWith('devtools:'));
    if (t) return t;
    await sleep(300);
  }
  return null;
}
const target = await attachTab();
if (!target) {
  console.log('FAIL  no web tab to drive');
  process.exit(1);
}
const ws = new WebSocket(target.webSocketDebuggerUrl);
await new Promise((res, rej) => ((ws.onopen = res), (ws.onerror = rej)));
let seq = 0;
const pending = new Map();
ws.onmessage = (m) => {
  const msg = JSON.parse(m.data);
  if (msg.id && pending.has(msg.id)) {
    const p = pending.get(msg.id);
    pending.delete(msg.id);
    msg.error ? p.rej(new Error(JSON.stringify(msg.error))) : p.res(msg.result);
  }
};
const send = (method, params = {}) =>
  new Promise((res, rej) => {
    const id = ++seq;
    const timer = setTimeout(() => pending.delete(id) && rej(new Error(`${method} timed out`)), 30000);
    pending.set(id, { res: (v) => (clearTimeout(timer), res(v)), rej: (e) => (clearTimeout(timer), rej(e)) });
    ws.send(JSON.stringify({ id, method, params }));
  });
const js = async (expression) => {
  const r = await send('Runtime.evaluate', { expression, awaitPromise: true, returnByValue: true });
  if (r.exceptionDetails) throw new Error(JSON.stringify(r.exceptionDetails).slice(0, 300));
  return r.result.value;
};
const until = async (fn, wait = 15000) => {
  for (let waited = 0; waited < wait; waited += 250) {
    try {
      if (await fn()) return true;
    } catch {
      /* Navigating. */
    }
    await sleep(250);
  }
  return false;
};
const navigate = async (url, title) => {
  await send('Page.navigate', { url });
  return until(async () => (await js('document.readyState')) === 'complete' && (!title || (await js('document.title')).startsWith(title)));
};

// ------------------------------------------------------------------ the probe page

if (!(await navigate(`${SITE}/probe.html`, 'probe'))) {
  console.log('FAIL  the probe page did not load');
  process.exit(1);
}
await sleep(1500); // Client hints are re-sent on the next request (Accept-CH): load once more.
await navigate(`${SITE}/probe.html?again=1`, 'probe');
await sleep(800);

const docRequests = seen.filter((r) => r.path === '/probe.html');
const last = docRequests[docRequests.length - 1]?.headers ?? {};
const pick = (h) => Object.fromEntries(Object.entries(h).filter(([k]) => /^(sec-ch|accept-language|dnt|sec-gpc|user-agent|x-client-data)/i.test(k)));
info('request headers (second load, after Accept-CH)', pick(last));
check(last['sec-gpc'] === '1', 'PRIV-013 Sec-GPC: 1 on page loads', `sec-gpc=${last['sec-gpc']}`);
check(!('x-client-data' in last), 'no X-Client-Data (Google variations) header');
const ua = String(last['user-agent'] ?? '');
check(/Chrome\/\d+/.test(ua) && !/veyra|cef/i.test(ua), 'User-Agent looks like plain Chromium (no Veyra/CEF)', ua);
const chText = JSON.stringify(pick(last));
check(!/veyra|cef/i.test(chText), 'client hints name no Veyra/CEF');

const probe = await js(`(async () => {
  const out = {};
  const n = navigator;
  out.gpc = n.globalPrivacyControl;
  out.webdriver = n.webdriver;
  out.navigator = {
    userAgent: n.userAgent, platform: n.platform, language: n.language, languages: n.languages,
    hardwareConcurrency: n.hardwareConcurrency, deviceMemory: n.deviceMemory, maxTouchPoints: n.maxTouchPoints,
    pdfViewerEnabled: n.pdfViewerEnabled, cookieEnabled: n.cookieEnabled, doNotTrack: n.doNotTrack,
    plugins: [...n.plugins].map((p) => p.name), mimeTypes: n.mimeTypes.length, vendor: n.vendor,
    brands: n.userAgentData ? n.userAgentData.brands.map((b) => b.brand + ' ' + b.version) : null,
  };
  try {
    out.highEntropy = await n.userAgentData.getHighEntropyValues(['architecture', 'bitness', 'model', 'platformVersion',
      'fullVersionList', 'wow64', 'formFactors']);
  } catch (e) { out.highEntropy = String(e); }
  out.screen = { w: screen.width, h: screen.height, aw: screen.availWidth, ah: screen.availHeight,
    depth: screen.colorDepth, dpr: devicePixelRatio, inner: [innerWidth, innerHeight], outer: [outerWidth, outerHeight] };
  out.intl = { tz: Intl.DateTimeFormat().resolvedOptions().timeZone, locale: Intl.DateTimeFormat().resolvedOptions().locale,
    offset: new Date().getTimezoneOffset() };
  // Canvas: two identical drawings read back; equal hashes = not randomized per read.
  const hash = async (s) => [...new Uint8Array(await crypto.subtle.digest('SHA-256', new TextEncoder().encode(s)))]
    .slice(0, 8).map((b) => b.toString(16).padStart(2, '0')).join('');
  const draw = () => { const c = document.createElement('canvas'); c.width = 240; c.height = 60; const g = c.getContext('2d');
    g.textBaseline = 'top'; g.font = '16px Arial'; g.fillStyle = '#f60'; g.fillRect(100, 1, 62, 20); g.fillStyle = '#069';
    g.fillText('Veyra fp probe \\u{1F600} 123', 2, 15); g.fillStyle = 'rgba(102,204,0,0.7)'; g.fillText('Veyra fp probe', 4, 17);
    return c.toDataURL(); };
  out.canvas = [await hash(draw()), await hash(draw())];
  try {
    const gl = document.createElement('canvas').getContext('webgl');
    const dbg = gl && gl.getExtension('WEBGL_debug_renderer_info');
    out.webgl = gl ? { vendor: dbg ? gl.getParameter(dbg.UNMASKED_VENDOR_WEBGL) : gl.getParameter(gl.VENDOR),
      renderer: dbg ? gl.getParameter(dbg.UNMASKED_RENDERER_WEBGL) : gl.getParameter(gl.RENDERER),
      extensions: (gl.getSupportedExtensions() || []).length } : null;
  } catch (e) { out.webgl = String(e); }
  try {
    const run = async () => { const ctx = new OfflineAudioContext(1, 5000, 44100); const o = ctx.createOscillator();
      o.type = 'triangle'; o.frequency.value = 10000; const comp = ctx.createDynamicsCompressor(); o.connect(comp);
      comp.connect(ctx.destination); o.start(0); const buf = await ctx.startRendering();
      let s = 0; const d = buf.getChannelData(0); for (let i = 4500; i < 5000; i++) s += Math.abs(d[i]); return s; };
    out.audio = [await run(), await run()];
  } catch (e) { out.audio = String(e); }
  // Fonts: width of a test string in each font vs the generic fallbacks.
  const fonts = ['Arial', 'Calibri', 'Cambria', 'Candara', 'Consolas', 'Constantia', 'Corbel', 'Courier New', 'Ebrima',
    'Franklin Gothic Medium', 'Gabriola', 'Georgia', 'Impact', 'Ink Free', 'Javanese Text', 'Leelawadee UI', 'Lucida Console',
    'Malgun Gothic', 'Marlett', 'Microsoft Himalaya', 'MingLiU-ExtB', 'Mongolian Baiti', 'MV Boli', 'Myanmar Text',
    'Nirmala UI', 'Palatino Linotype', 'Segoe Print', 'Segoe Script', 'Segoe UI', 'SimSun', 'Sitka Text', 'Sylfaen',
    'Tahoma', 'Times New Roman', 'Trebuchet MS', 'Verdana', 'Yu Gothic', 'Helvetica Neue', 'Menlo', 'Monaco',
    'Avenir', 'Futura', 'Gill Sans', 'Optima', 'Baskerville', 'Didot', 'American Typewriter', 'Apple Chancery',
    'Noto Sans', 'Roboto', 'Ubuntu', 'Fira Code', 'JetBrains Mono', 'Cascadia Code', 'Source Code Pro', 'Adobe Garamond Pro'];
  const c2 = document.createElement('canvas').getContext('2d');
  const w = (f) => { c2.font = '32px ' + f; return c2.measureText('mmmmmmmmmmlli10OQ@#').width; };
  const base = ['monospace', 'sans-serif', 'serif'].map(w);
  out.fonts = fonts.filter((f) => ['monospace', 'sans-serif', 'serif'].some((g, i) => w('"' + f + '",' + g) !== base[i]));
  try { const b = n.getBattery ? await n.getBattery() : null; out.battery = b ? { charging: b.charging, level: b.level } : 'absent'; }
  catch (e) { out.battery = String(e); }
  try {
    const list = await n.mediaDevices.enumerateDevices();
    out.mediaDevices = list.map((d) => d.kind + (d.label ? ':labelled' : '') + (d.deviceId ? ':id' : ''));
    const kinds = list.map((d) => d.kind);
    out.mediaBare = list.every((d) => d.label === '' && d.deviceId === '' && d.groupId === '') &&
      new Set(kinds).size === kinds.length && JSON.stringify(list).indexOf('"label":""') !== -1 === (list.length > 0) &&
      /\\[native code\\]/.test(Function.prototype.toString.call(MediaDevices.prototype.enumerateDevices));
  } catch (e) { out.mediaDevices = String(e); out.mediaBare = false; }
  out.enumerateDevicesFn = Function.prototype.toString.call(MediaDevices.prototype.enumerateDevices).slice(0, 80);
  // The same in a committed same-origin frame and in a new frame's initial empty document (Blink commits
  // that one synchronously, so the guard is there too).
  const bare = (list) => list.every((d) => d.label === '' && d.deviceId === '');
  const frameDevices = async (src) => {
    const f = document.createElement('iframe');
    if (src) f.src = src;
    document.body.appendChild(f);
    if (src) await new Promise((r) => { f.onload = r; setTimeout(r, 4000); });
    try { return bare(await f.contentWindow.navigator.mediaDevices.enumerateDevices()); }
    catch (e) { return String(e); } finally { f.remove(); }
  };
  out.mediaFrameBare = await frameDevices('/frame.html');
  // A replaced enumerateDevices must still behave like Chromium's: name, length 0, and a wrong receiver gives a
  // rejected promise (not a synchronous throw) with Blink's message. Whether it has a 'prototype' property is
  // reported apart (a CEF native function has one, Blink's has not: known, KNOWN_GAPS).
  {
    const f = MediaDevices.prototype.enumerateDevices;
    let shape = f.name + '/' + f.length;
    out.mediaFnHasPrototype = 'prototype' in f;
    try {
      const r = f.call(5);
      shape += ' returned ' + (r instanceof Promise);
      try { await r; shape += ' resolved'; } catch (e) { shape += ' rejected ' + e.name + ': ' + e.message; }
    } catch (e) { shape += ' threw ' + e; }
    out.mediaFnShape = shape;
  }
  out.mediaInitialDocBare = await frameDevices('');
  out.permissions = {};
  for (const name of ['camera', 'microphone', 'geolocation', 'notifications']) {
    try { out.permissions[name] = (await n.permissions.query({ name })).state; } catch (e) { out.permissions[name] = 'error'; }
  }
  out.voices = (speechSynthesis.getVoices() || []).length;
  // Privacy Sandbox / ad APIs a page can see.
  const ps = {};
  ps.browsingTopics = typeof document.browsingTopics;
  ps.joinAdInterestGroup = typeof n.joinAdInterestGroup;
  ps.runAdAuction = typeof n.runAdAuction;
  ps.sharedStorage = typeof window.sharedStorage;
  ps.attributionSrc = 'attributionSrc' in HTMLAnchorElement.prototype;
  ps.interestCohort = typeof document.interestCohort;
  ps.fencedFrame = typeof window.HTMLFencedFrameElement;
  ps.privateAggregation = typeof window.privateAggregation;
  ps.storageAccess = typeof document.requestStorageAccess;
  try { ps.topicsResult = document.browsingTopics ? JSON.stringify(await document.browsingTopics()) : 'n/a'; }
  catch (e) { ps.topicsResult = 'rejected: ' + (e && e.name); }
  out.privacySandbox = ps;
  // Anything a page can enumerate that names Veyra or CEF.
  const names = new Set([...Object.getOwnPropertyNames(window), ...Object.getOwnPropertyNames(Navigator.prototype),
    ...Object.getOwnPropertyNames(Document.prototype), ...Object.getOwnPropertyNames(document)]);
  out.namedGlobals = [...names].filter((x) => /veyra|cef|cefQuery/i.test(x));
  out.domNames = /veyra|cef/i.test(document.documentElement.outerHTML.replace(/Veyra fp probe/g, '')) ? 'yes' : 'no';
  out.customElements = ['veyra-translate'].filter((x) => customElements.get(x));
  out.adoptedSheets = document.adoptedStyleSheets.length;
  out.adoptedSample = document.adoptedStyleSheets.map((s) => s.cssRules.length + ' rules: ' + [...s.cssRules].slice(0, 2).map((r) => r.cssText.slice(0, 100)).join(' | '));
  out.styleElements = [...document.querySelectorAll('style')].length;
  // Built-ins Veyra's page scripts could have wrapped: a non-native toString shows a browser apart.
  const fns = { 'EventTarget.addEventListener': EventTarget.prototype.addEventListener,
    'EventTarget.removeEventListener': EventTarget.prototype.removeEventListener,
    'HTMLMediaElement.play': HTMLMediaElement.prototype.play, 'HTMLMediaElement.pause': HTMLMediaElement.prototype.pause,
    'window.open': window.open, 'window.fetch': window.fetch, 'XMLHttpRequest.open': XMLHttpRequest.prototype.open,
    'History.pushState': History.prototype.pushState, 'Element.attachShadow': Element.prototype.attachShadow,
    'Document.createElement': Document.prototype.createElement, 'Node.appendChild': Node.prototype.appendChild,
    'HTMLFormElement.submit': HTMLFormElement.prototype.submit, 'HTMLInputElement.value(set)':
      Object.getOwnPropertyDescriptor(HTMLInputElement.prototype, 'value').set,
    'Function.toString': Function.prototype.toString, 'setTimeout': window.setTimeout };
  out.nonNative = Object.entries(fns).filter(([, f]) => typeof f !== 'function' || !/\\{\\s*\\[native code\\]\\s*\\}\\s*$/.test(Function.prototype.toString.call(f))).map(([k]) => k);
  const gpcGetter = Object.getOwnPropertyDescriptor(Navigator.prototype, 'globalPrivacyControl')?.get;
  out.gpcGetterNative = gpcGetter ? /\\[native code\\]/.test(Function.prototype.toString.call(gpcGetter)) : null;
  return out;
})()`);

check(probe.gpc === true, 'PRIV-013 navigator.globalPrivacyControl is true');
check(probe.webdriver === false, 'navigator.webdriver is false', String(probe.webdriver));
check(probe.namedGlobals.length === 0, 'no page-visible property names Veyra/CEF', probe.namedGlobals.join(','));
check(probe.domNames === 'no', 'the page DOM carries no Veyra/CEF marker');
check(probe.customElements.length === 0, 'no Veyra custom elements registered in the page', probe.customElements.join(','));
check(probe.nonNative.length === 0, 'common built-ins stay native (toString)', probe.nonNative.join(','));
check(!/veyra|cef/i.test(JSON.stringify(probe.navigator)), 'navigator values name no Veyra/CEF');
check(probe.mediaBare === true, 'PRIV-023 media devices without permission: no names or ids, one per kind', JSON.stringify(probe.mediaDevices));
check(probe.mediaFnShape === "enumerateDevices/0 returned true rejected TypeError: Failed to execute 'enumerateDevices' on 'MediaDevices': Illegal invocation", 'enumerateDevices behaves like Chromium\'s for a wrong receiver', probe.mediaFnShape);
check(probe.mediaFrameBare === true, 'PRIV-023 ... also in a same-origin frame', String(probe.mediaFrameBare));
check(probe.mediaInitialDocBare === true, 'PRIV-023 ... also in a new frame\'s initial empty document', String(probe.mediaInitialDocBare));
info('navigator.globalPrivacyControl getter is native', probe.gpcGetterNative);
info('navigator', probe.navigator);
info('high-entropy client hints', probe.highEntropy);
info('screen', probe.screen);
info('intl', probe.intl);
info('canvas hashes (equal = not randomized)', probe.canvas);
info('webgl', probe.webgl);
info('audio sums (equal = not randomized)', probe.audio);
info(`fonts detected (${probe.fonts.length} of 56 probed)`, probe.fonts);
info('battery', probe.battery);
info('media devices (no permission)', probe.mediaDevices);
info('permission states', probe.permissions);
info('enumerateDevices', probe.enumerateDevicesFn + (probe.mediaFnHasPrototype ? ' (has a prototype property: replaced by Veyra)' : ''));
info('speech voices', probe.voices);
info('privacy sandbox APIs', probe.privacySandbox);
info('adopted style sheets on a plain page', probe.adoptedSheets);
info('adopted style sheet samples', probe.adoptedSample);
info('style elements', probe.styleElements);

// ------------------------------------------------------------------ hyperlink auditing (<a ping>)

const pingsBefore = pings;
await js(`document.getElementById('pinglink').click(), true`);
await until(async () => seen.some((r) => r.path === '/landing.html'), 8000);
await sleep(2000);
check(seen.some((r) => r.path === '/landing.html'), 'the ping link navigated its frame');
check(pings === pingsBefore, 'PRIV-021 no hyperlink-auditing ping sent for <a ping>', `pings=${pings - pingsBefore}`);

// ------------------------------------------------------------------ storage partitioning

// The probe page embedded localhost/store.html, which stored a value in its (partitioned) localStorage. Opened at
// the top level, localhost must not see it.
if (await navigate(`${OTHER}/store.html`, 'store')) {
  const title = await js('document.title');
  check(title === 'store empty', 'PRIV-010 third-party storage is partitioned (embedded write invisible at top level)', title);
} else {
  check(false, 'PRIV-010 storage partitioning page loaded');
}

if (reportPath && reportPath !== '-') writeFileSync(reportPath, JSON.stringify({ ...report, probe, headers: pick(last) }, null, 2));
ws.close();
server.close();
server6.close();
console.log(failed ? `RESULT: FAIL (${failed})` : 'RESULT: PASS');
process.exit(failed ? 1 : 0);
