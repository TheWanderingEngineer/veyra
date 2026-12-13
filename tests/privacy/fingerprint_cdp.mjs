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
import { readFileSync, writeFileSync } from 'node:fs';

// PRIV-018 (fingerprint protection): [fpState] is a JSON file shared by the two launches of the wrapper; [mode] is
// "full" (first launch: everything) or "session2" (second launch: only that its readouts differ from the first's).
const [cdpPort, fixturePort, reportPath, fpStatePath = '', MODE = 'full'] = process.argv.slice(2);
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

// ------------------------------------------------------------------ PRIV-018 page-side code
// Serialized into the pages (Function.prototype.toString), so each is self-contained but for fpHash / fpDraw.
function fpHash(data) {
  let x = 0x811c9dc5;
  for (let i = 0; i < data.length; i++) {
    x ^= typeof data === 'string' ? data.charCodeAt(i) : data[i];
    x = Math.imul(x, 16777619);
  }
  return (x >>> 0).toString(16).padStart(8, '0');
}
function fpDraw(c) {
  const g = c.getContext('2d');
  g.textBaseline = 'top';
  g.font = '16px Arial';
  g.fillStyle = '#fff';
  g.fillRect(0, 0, 240, 60);
  g.fillStyle = '#f60';
  g.fillRect(100, 1, 62, 20);
  g.fillStyle = '#069';
  g.fillText('Veyra fp probe \u{1F600} 123', 2, 15);
  g.fillStyle = 'rgba(102,204,0,0.7)';
  g.fillText('Veyra fp probe', 4, 17);
  return g;
}
// The readouts of window |w| (the page, or a frame's contentWindow: its own built-ins). |full| adds the raw
// pixels, the replaced functions' shapes, error behaviour and timings.
async function fpRead(w, full) {
  const hash = fpHash, draw = fpDraw, d = w.document, out = {};
  const c = d.createElement('canvas');
  c.width = 240;
  c.height = 60;
  const g = draw(c);
  const before = hash(g.getImageData(0, 0, 240, 60).data);
  out.dataURL = hash(c.toDataURL());
  out.blob = hash(new Uint8Array(await (await new Promise((r) => c.toBlob(r))).arrayBuffer()));
  out.imageData = hash(g.getImageData(0, 0, 240, 60).data);
  out.canvasUnchanged = before === out.imageData; // the same readout before and after toDataURL / toBlob
  if (full) out.pixels = Array.from(g.getImageData(0, 0, 240, 60).data);
  try {
    const o = new w.OffscreenCanvas(240, 60);
    const og = draw(o);
    out.offscreen = hash(new Uint8Array(await (await o.convertToBlob()).arrayBuffer()));
    out.offscreenData = hash(og.getImageData(0, 0, 240, 60).data);
  } catch (e) {
    out.offscreen = String(e);
  }
  try {
    const gc = d.createElement('canvas');
    gc.width = gc.height = 64;
    const gl = gc.getContext('webgl', { preserveDrawingBuffer: true });
    gl.clearColor(0.2, 0.4, 0.6, 1);
    gl.clear(gl.COLOR_BUFFER_BIT);
    const sh = (type, src) => {
      const s = gl.createShader(type);
      gl.shaderSource(s, src);
      gl.compileShader(s);
      return s;
    };
    const pr = gl.createProgram();
    gl.attachShader(pr, sh(gl.VERTEX_SHADER, 'attribute vec2 p; void main() { gl_Position = vec4(p, 0.0, 1.0); }'));
    gl.attachShader(pr, sh(gl.FRAGMENT_SHADER, 'precision mediump float; void main() { gl_FragColor = vec4(1.0, 0.5, 0.0, 1.0); }'));
    gl.linkProgram(pr);
    gl.useProgram(pr);
    gl.bindBuffer(gl.ARRAY_BUFFER, gl.createBuffer());
    gl.bufferData(gl.ARRAY_BUFFER, new w.Float32Array([-1, -1, 1, -1, 0, 1]), gl.STATIC_DRAW);
    const loc = gl.getAttribLocation(pr, 'p');
    gl.enableVertexAttribArray(loc);
    gl.vertexAttribPointer(loc, 2, gl.FLOAT, false, 0, 0);
    gl.drawArrays(gl.TRIANGLES, 0, 3);
    const px = new w.Uint8Array(64 * 64 * 4);
    gl.readPixels(0, 0, 64, 64, gl.RGBA, gl.UNSIGNED_BYTE, px);
    out.readPixels = hash(px);
    const at = (20 * 64 + 32) * 4;
    out.triangle = Array.from(px.slice(at, at + 4));
    const at2 = (62 * 64 + 2) * 4;
    out.clearPixel = Array.from(px.slice(at2, at2 + 4));
    const dbg = gl.getExtension('WEBGL_debug_renderer_info');
    out.vendor = dbg ? gl.getParameter(dbg.UNMASKED_VENDOR_WEBGL) : null;
    out.renderer = dbg ? gl.getParameter(dbg.UNMASKED_RENDERER_WEBGL) : null;
    out.webglDataURL = hash(gc.toDataURL());
    if (full) {
      const t = w.performance.now();
      for (let i = 0; i < 20000; i++) gl.getParameter(gl.MAX_TEXTURE_SIZE);
      out.getParameterUs = (w.performance.now() - t) / 20; // microseconds per call
    }
  } catch (e) {
    out.webgl = String(e);
  }
  try {
    const render = async () => {
      const ctx = new w.OfflineAudioContext(1, 5000, 44100);
      const o = ctx.createOscillator();
      o.type = 'triangle';
      o.frequency.value = 10000;
      const comp = ctx.createDynamicsCompressor();
      o.connect(comp);
      comp.connect(ctx.destination);
      o.start(0);
      return ctx.startRendering();
    };
    const sum = (a) => {
      let s = 0;
      for (let i = 4500; i < 5000; i++) s += Math.abs(a[i]);
      return s;
    };
    const b1 = await render();
    const d1 = b1.getChannelData(0);
    out.audio = sum(d1);
    out.audioAgain = sum(b1.getChannelData(0));
    const b2 = await render();
    const copy = new w.Float32Array(5000);
    b2.copyFromChannel(copy, 0);
    out.audioCopy = sum(copy);
    out.audioHash = hash(new Uint8Array(d1.buffer, d1.byteOffset, d1.byteLength));
    const actx = new w.OfflineAudioContext(1, 44100, 44100);
    const osc = actx.createOscillator();
    const an = actx.createAnalyser();
    osc.connect(an);
    an.connect(actx.destination);
    osc.start(0);
    let fl = null, by = null;
    actx.suspend(0.5).then(() => {
      fl = new w.Float32Array(an.frequencyBinCount);
      an.getFloatFrequencyData(fl);
      by = new w.Uint8Array(an.frequencyBinCount);
      an.getByteFrequencyData(by);
      actx.resume();
    });
    await actx.startRendering();
    out.analyserFloat = fl ? hash(new Uint8Array(fl.buffer)) : null;
    out.analyserByte = by ? hash(by) : null;
  } catch (e) {
    out.audioError = String(e);
  }
  const n = w.navigator;
  out.hardwareConcurrency = n.hardwareConcurrency;
  out.deviceMemory = n.deviceMemory;
  try {
    const b = await n.getBattery();
    out.battery = [b.charging, b.level, String(b.chargingTime), String(b.dischargingTime)].join(' ');
  } catch (e) {
    out.battery = String(e);
  }
  if (full) {
    const gopd = Object.getOwnPropertyDescriptor;
    const P = (C) => (C ? C.prototype : {});
    const fns = {};
    for (const [C, keys] of [
      ['HTMLCanvasElement', ['toDataURL', 'toBlob']],
      ['CanvasRenderingContext2D', ['getImageData']],
      ['OffscreenCanvas', ['convertToBlob']],
      ['OffscreenCanvasRenderingContext2D', ['getImageData']],
      ['WebGLRenderingContext', ['readPixels', 'getParameter']],
      ['WebGL2RenderingContext', ['readPixels', 'getParameter']],
      ['AudioBuffer', ['getChannelData', 'copyFromChannel']],
      ['AnalyserNode', ['getFloatFrequencyData', 'getByteFrequencyData', 'getFloatTimeDomainData', 'getByteTimeDomainData']],
    ]) {
      for (const k of keys) fns[`${C}.${k}`] = P(w[C])[k];
    }
    for (const [C, k] of [['Navigator', 'hardwareConcurrency'], ['Navigator', 'deviceMemory'], ['BatteryManager', 'level'], ['BatteryManager', 'charging']]) {
      fns[`${C}.${k} (get)`] = gopd(P(w[C]), k)?.get;
    }
    const ts = w.Function.prototype.toString;
    out.shapes = {};
    for (const [k, f] of Object.entries(fns)) out.shapes[k] = typeof f === 'function' ? [f.name, f.length, ts.call(f), 'prototype' in f] : null;
    // Errors keep their type and message; no extra error events.
    let errors = 0;
    const onerr = () => errors++;
    w.addEventListener('error', onerr);
    try {
      w.HTMLCanvasElement.prototype.toDataURL.call({});
      out.wrongReceiver = 'no error';
    } catch (e) {
      out.wrongReceiver = `${e.name}: ${e.message}`;
    }
    try {
      g.getImageData(0, 0, 0, 10);
      out.zeroWidth = 'no error';
    } catch (e) {
      out.zeroWidth = `${e.name}: ${e.message}`;
    }
    try {
      Object.getOwnPropertyDescriptor(w.Navigator.prototype, 'hardwareConcurrency').get.call({});
      out.getterReceiver = 'no error';
    } catch (e) {
      out.getterReceiver = `${e.name}: ${e.message}`;
    }
    await new Promise((r) => setTimeout(r, 200));
    w.removeEventListener('error', onerr);
    out.errorEvents = errors;
    // The cost of a megapixel readout.
    const big = d.createElement('canvas');
    big.width = big.height = 1000;
    const bg = big.getContext('2d', { willReadFrequently: true });
    const grad = bg.createLinearGradient(0, 0, 1000, 1000);
    grad.addColorStop(0, '#123');
    grad.addColorStop(1, '#fc8');
    bg.fillStyle = grad;
    bg.fillRect(0, 0, 1000, 1000);
    bg.getImageData(0, 0, 1000, 1000);
    const t = w.performance.now();
    for (let i = 0; i < 10; i++) bg.getImageData(0, 0, 1000, 1000);
    out.getImageDataMs = (w.performance.now() - t) / 10;
  }
  return out;
}
// A data: or cross-site frame: posts its canvas readouts to the parent.
function fpFrame(kind) {
  const c = document.createElement('canvas');
  c.width = 240;
  c.height = 60;
  const g = fpDraw(c);
  parent.postMessage({ kind, dataURL: fpHash(c.toDataURL()), imageData: fpHash(g.getImageData(0, 0, 240, 60).data) }, '*');
}
const FP_LIB = `const fpHash = ${fpHash}; const fpDraw = ${fpDraw};`;
const FP_FRAME_SCRIPT = (kind) => `${FP_LIB} (${fpFrame})(${JSON.stringify(kind)});`;
// The fingerprint page: a same-origin frame, a srcdoc frame, a data: frame and a cross-site frame (the other host).
const FP_PAGE = (host) => {
  const cross = host.startsWith('127.0.0.1') ? `http://localhost:${fixturePort}` : `http://127.0.0.1:${fixturePort}`;
  const data = `data:text/html;charset=utf-8,${encodeURIComponent(`<script>${FP_FRAME_SCRIPT('data')}</script>`)}`;
  return `<!doctype html><html><head><meta charset="utf-8"><title>fp</title><script>
    window.__fpMsgs = {}; let loads = 0;
    addEventListener('message', (e) => { if (e.data && e.data.kind) window.__fpMsgs[e.data.kind] = e.data; });
    window.__fpLoad = () => { loads++; };
    setInterval(() => { window.__fpReady = loads >= 4 && !!window.__fpMsgs.data && !!window.__fpMsgs.cross; }, 50);
  </script></head><body><p>fp</p>
  <iframe id="same" src="/frame.html" onload="__fpLoad()"></iframe>
  <iframe id="srcdoc" srcdoc="<p>srcdoc</p>" onload="__fpLoad()"></iframe>
  <iframe id="data" src="${data.replace(/"/g, '&quot;')}" onload="__fpLoad()"></iframe>
  <iframe id="cross" src="${cross}/fpframe.html" onload="__fpLoad()"></iframe>
  </body></html>`;
};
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
  } else if (url.pathname === '/fp.html') {
    res.writeHead(200, html).end(FP_PAGE(req.headers.host ?? ''));
  } else if (url.pathname === '/fpframe.html') {
    res.writeHead(200, html).end(page(`<script>${FP_FRAME_SCRIPT('cross')}</script>`));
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

// ------------------------------------------------------------------ PRIV-018 fingerprint protection: driver side

let loadCount = 0;
/** Loads |url| (made unique) in the tab and waits for it, its frames and a possible corrective reload. */
const load = async (url) => {
  const u = `${url}${url.includes('?') ? '&' : '?'}n=${++loadCount}`;
  await send('Page.navigate', { url: u });
  const ok = await until(async () => (await js('location.href')) === u && (await js('document.readyState')) === 'complete');
  await sleep(1200);
  await until(async () => (await js('document.readyState')) === 'complete');
  return ok && until(() => js('window.__fpReady === true'), 15000);
};
const FP_EVAL = (body) => `(async () => { ${FP_LIB} const fpRead = ${fpRead}; ${body} })()`;
const fpTop = async (url, full = false) => {
  if (!(await load(url))) {
    check(false, `PRIV-018 ${url} loaded`);
    return {};
  }
  return js(FP_EVAL(`return fpRead(window, ${full});`));
};
const fpFrames = () =>
  js(FP_EVAL(`
    const res = {};
    const f = document.createElement('iframe');
    document.body.appendChild(f);
    res.blank = await fpRead(f.contentWindow, false); // a new frame's initial empty document
    f.remove();
    res.same = await fpRead(document.getElementById('same').contentWindow, false);
    res.srcdoc = await fpRead(document.getElementById('srcdoc').contentWindow, false);
    res.data = window.__fpMsgs.data;
    res.cross = window.__fpMsgs.cross;
    return res;`));
const KEYS = ['dataURL', 'blob', 'imageData', 'offscreen', 'offscreenData', 'readPixels', 'webglDataURL', 'audio', 'audioHash', 'analyserFloat', 'analyserByte'];
const NOISED = ['dataURL', 'blob', 'imageData', 'offscreen', 'offscreenData', 'readPixels', 'webglDataURL', 'audio', 'audioHash'];
const sameOn = (a, b, keys) => keys.filter((k) => JSON.stringify(a?.[k]) !== JSON.stringify(b?.[k]));
const diffOn = (a, b, keys) => keys.filter((k) => a?.[k] === undefined || JSON.stringify(a?.[k]) === JSON.stringify(b?.[k]));
const near = (px, want) => Array.isArray(px) && px.every((v, i) => Math.abs(v - want[i]) <= 1);

// The sidebar (veyra://ui/): Veyra's bridge, for the settings.
async function connectSide() {
  let t = null;
  for (let waited = 0; waited < 30000 && !t; waited += 300) {
    t = (await targets()).find((x) => x.url.startsWith('veyra://ui/'));
    if (!t) await sleep(300);
  }
  if (!t) return null;
  const sws = new WebSocket(t.webSocketDebuggerUrl);
  await new Promise((res, rej) => ((sws.onopen = res), (sws.onerror = rej)));
  let n = 0;
  const waiting = new Map();
  sws.onmessage = (m) => {
    const msg = JSON.parse(m.data);
    if (msg.id && waiting.has(msg.id)) {
      const p = waiting.get(msg.id);
      waiting.delete(msg.id);
      msg.error ? p.rej(new Error(JSON.stringify(msg.error))) : p.res(msg.result);
    }
  };
  const sjs = (expression) =>
    new Promise((res, rej) => {
      const id = ++n;
      waiting.set(id, { res, rej });
      sws.send(JSON.stringify({ id, method: 'Runtime.evaluate', params: { expression, awaitPromise: true, returnByValue: true } }));
    }).then((r) => {
      if (r.exceptionDetails) throw new Error(JSON.stringify(r.exceptionDetails).slice(0, 300));
      return r.result.value;
    });
  const q = (cmd, args = {}) =>
    sjs(`new Promise((res, rej) => window.cefQuery({ request: ${JSON.stringify(JSON.stringify({ v: 1, cmd, args }))},
      onSuccess: (r) => res(r ? JSON.parse(r) : null), onFailure: (c, m) => rej(new Error(c + ' ' + m)) }))`);
  await until(() => sjs('typeof window.cefQuery === "function"'), 15000);
  return { js: sjs, q, close: () => sws.close() };
}

async function fingerprintFull() {
  // ---- protection on (the default)
  const a = await fpTop(`${SITE}/fp.html`, true);
  info('PRIV-018 protected readouts (127.0.0.1)', Object.fromEntries(Object.entries(a).filter(([k]) => k !== 'pixels' && k !== 'shapes')));
  const a2 = await js(FP_EVAL('return fpRead(window, false);'));
  let bad = sameOn(a, a2, [...KEYS, 'hardwareConcurrency', 'deviceMemory', 'renderer', 'vendor']);
  check(bad.length === 0, 'PRIV-018 re-reading on the same site gives the same values', bad.join(','));
  check(a.audio === a.audioAgain && a.audio === a.audioCopy, 'PRIV-018 audio: getChannelData re-read and copyFromChannel agree', `${a.audio} ${a.audioAgain} ${a.audioCopy}`);
  check(a.canvasUnchanged === true, 'PRIV-018 toDataURL/toBlob leave the canvas itself unchanged');
  const fr = await fpFrames();
  for (const k of ['blank', 'same', 'srcdoc']) {
    bad = sameOn(a, fr[k], KEYS);
    check(bad.length === 0, `PRIV-018 ${k === 'blank' ? "a new iframe's empty document" : k === 'same' ? 'a same-origin iframe' : 'a srcdoc iframe'} gets the page's values (no bypass)`, bad.join(','));
  }
  check(fr.data?.dataURL === a.dataURL && fr.data?.imageData === a.imageData, 'PRIV-018 a data: iframe gets the page\'s values', JSON.stringify(fr.data));
  check(fr.cross?.dataURL === a.dataURL && fr.cross?.imageData === a.imageData, 'PRIV-018 a cross-site iframe uses the top site\'s values', JSON.stringify(fr.cross));
  const again = await fpTop(`${SITE}/fp.html`);
  bad = sameOn(a, again, KEYS);
  check(bad.length === 0, 'PRIV-018 the same values after a reload (same site, same session)', bad.join(','));
  check([2, 4, 6, 8].includes(a.hardwareConcurrency), 'PRIV-018 hardwareConcurrency is one of 2/4/6/8', String(a.hardwareConcurrency));
  check(typeof a.deviceMemory === 'number' && a.deviceMemory <= 8, 'PRIV-018 deviceMemory is at most 8', String(a.deviceMemory));
  check(a.battery === 'true 1 0 Infinity', 'PRIV-018 battery answers like a desktop on mains', a.battery);
  check(typeof a.renderer === 'string' && !/\(0x[0-9a-f]+\)/i.test(a.renderer) && /Graphics|Apple GPU|SwiftShader|Generic/.test(a.renderer),
    'PRIV-018 WebGL unmasked renderer generalized', a.renderer);
  check(near(a.triangle, [255, 128, 0, 255]) && near(a.clearPixel, [51, 102, 153, 255]), 'PRIV-018 WebGL still renders (triangle and clear colour)', `${a.triangle} ${a.clearPixel}`);
  const o = await fpTop(`${OTHER}/fp.html`);
  bad = diffOn(o, a, NOISED);
  check(bad.length === 0, 'PRIV-018 another site gets other canvas/WebGL/audio values', bad.join(','));
  const ofr = await fpFrames();
  check(ofr.cross?.dataURL === o.dataURL, 'PRIV-018 ... and its cross-site iframe (127.0.0.1) uses that top site', JSON.stringify(ofr.cross));

  const side = await connectSide();
  if (!check(!!side, 'the sidebar bridge is there (settings changes)')) return a;
  // The Shields panel has the per-site switch.
  await side.js(`document.querySelector('.sh > .icon-button')?.click(), true`);
  const row = await until(() => side.js(`[...document.querySelectorAll('.pop .line')].some((l) => /Fingerprint protection/.test(l.textContent))`), 5000);
  check(row, 'PRIV-018 the Shields panel shows "Fingerprint protection" for the site');
  await side.js(`document.querySelector('.sh > .icon-button')?.click(), true`);

  // ---- Off
  const s1 = await side.q('shields.setSettings', { fingerprinting: 'off' });
  check(s1?.fingerprinting === 'off', 'PRIV-018 shields.setSettings turns it off', JSON.stringify(s1?.fingerprinting));
  const p = await fpTop(`${SITE}/fp.html`, true);
  const po = await fpTop(`${OTHER}/fp.html`);
  info('PRIV-018 plain readouts (setting Off)', Object.fromEntries(Object.entries(p).filter(([k]) => k !== 'pixels' && k !== 'shapes')));
  bad = sameOn(p, po, KEYS);
  check(bad.length === 0, 'PRIV-018 Off: plain values, the same on every site', bad.join(','));
  bad = diffOn(p, a, NOISED);
  check(bad.length === 0, 'PRIV-018 Off: differ from the protected ones', bad.join(','));
  check(a.hardwareConcurrency <= p.hardwareConcurrency, 'PRIV-018 hardwareConcurrency never above the real one', `${a.hardwareConcurrency} <= ${p.hardwareConcurrency}`);
  check(a.deviceMemory <= p.deviceMemory, 'PRIV-018 deviceMemory never above the real one', `${a.deviceMemory} <= ${p.deviceMemory}`);
  check(p.renderer !== a.renderer || /SwiftShader/.test(p.renderer ?? ''), 'PRIV-018 Off: the real WebGL renderer', p.renderer);
  check(near(p.triangle, [255, 128, 0, 255]), 'PRIV-018 Off: WebGL renders the same triangle', String(p.triangle));
  // The noise is invisible: at most 1 in a colour channel, few pixels, alpha untouched.
  let changed = 0, maxDelta = 0, alpha = 0;
  for (let i = 0; i < (p.pixels?.length ?? 0); i++) {
    const dlt = Math.abs(p.pixels[i] - a.pixels[i]);
    if (dlt) changed++;
    if (i % 4 === 3 && dlt) alpha++;
    maxDelta = Math.max(maxDelta, dlt);
  }
  check(p.pixels?.length === a.pixels?.length && changed > 0 && changed <= 64 && maxDelta === 1 && alpha === 0,
    'PRIV-018 canvas noise is invisible (a few channel values off by 1, alpha untouched)', `changed=${changed} max=${maxDelta} alpha=${alpha}`);
  const rel = Math.abs(a.audio - p.audio) / p.audio;
  check(rel > 0 && rel < 1e-5, 'PRIV-018 audio noise is inaudible (relative change below 1e-5)', String(rel));
  for (const k of Object.keys(p.shapes ?? {})) {
    const x = a.shapes[k], y = p.shapes[k];
    if (!y) continue;
    check(x && x[0] === y[0] && x[1] === y[1] && x[2] === y[2], `PRIV-018 ${k}: same name, length and native toString as Chromium's`, JSON.stringify([x, y]));
  }
  info('PRIV-018 replaced functions with a prototype property (CEF native functions; Blink\'s have none)', Object.keys(a.shapes ?? {}).filter((k) => a.shapes[k]?.[3]));
  check(a.wrongReceiver === p.wrongReceiver, 'PRIV-018 toDataURL on a wrong receiver throws Chromium\'s error', `${a.wrongReceiver} | ${p.wrongReceiver}`);
  check(a.zeroWidth === p.zeroWidth, 'PRIV-018 getImageData(0 width) throws Chromium\'s error', `${a.zeroWidth} | ${p.zeroWidth}`);
  check(a.getterReceiver === p.getterReceiver, 'PRIV-018 the hardwareConcurrency getter on a wrong receiver throws Chromium\'s error', `${a.getterReceiver} | ${p.getterReceiver}`);
  info('PRIV-018 window error events while those errors were caught (protected | plain)', `${a.errorEvents} | ${p.errorEvents}`);
  info('PRIV-018 getImageData 1000x1000, ms per call (protected | plain)', `${a.getImageDataMs?.toFixed(2)} | ${p.getImageDataMs?.toFixed(2)}`);
  info('PRIV-018 WebGL getParameter, microseconds per call (protected | plain)', `${a.getParameterUs?.toFixed(2)} | ${p.getParameterUs?.toFixed(2)}`);

  // ---- per-site exception (the Shields panel's switch)
  await side.q('shields.setSettings', { fingerprinting: 'standard' });
  const ex = await side.q('shields.setFingerprint', { host: '127.0.0.1', protect: false });
  check(Array.isArray(ex?.fingerprintAllow) && ex.fingerprintAllow.includes('127.0.0.1'), 'PRIV-018 shields.setFingerprint stores the site exception', JSON.stringify(ex?.fingerprintAllow));
  const e = await fpTop(`${SITE}/fp.html`);
  bad = sameOn(e, p, KEYS);
  check(bad.length === 0, 'PRIV-018 site exception: plain values on that site', bad.join(','));
  const tab = await side.q('shields.get');
  check(tab?.fingerprint === 2 && tab?.fingerprintOn === false, 'PRIV-018 shields.get reports the exception', JSON.stringify(tab));
  const eo = await fpTop(`${OTHER}/fp.html`);
  bad = sameOn(eo, o, NOISED);
  check(bad.length === 0, 'PRIV-018 ... other sites keep their protected values', bad.join(','));
  await side.q('shields.setFingerprint', { host: '127.0.0.1', protect: true });
  const back = await fpTop(`${SITE}/fp.html`);
  bad = sameOn(back, a, NOISED);
  check(bad.length === 0, 'PRIV-018 exception removed: the same protected values as before', bad.join(','));
  side.close();
  return a;
}

async function fingerprintSession2() {
  const s = await fpTop(`${SITE}/fp.html`);
  const s2 = await js(FP_EVAL('return fpRead(window, false);'));
  let bad = sameOn(s, s2, KEYS);
  check(bad.length === 0, 'PRIV-018 (second launch) re-reading gives the same values', bad.join(','));
  let first = null;
  try {
    first = JSON.parse(readFileSync(fpStatePath, 'utf8'));
  } catch (e) {
    check(false, 'PRIV-018 the first launch\'s readouts are there', String(e));
  }
  if (first) {
    bad = diffOn(s, first, NOISED);
    check(bad.length === 0, 'PRIV-018 a new launch gives other canvas/WebGL/audio values on the same site', bad.join(','));
  }
}

if (MODE === 'session2') {
  await fingerprintSession2();
  ws.close();
  server.close();
  server6.close();
  console.log(failed ? `RESULT: FAIL (${failed})` : 'RESULT: PASS');
  process.exit(failed ? 1 : 0);
}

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

const fpProtected = await fingerprintFull();
if (fpStatePath) writeFileSync(fpStatePath, JSON.stringify(Object.fromEntries(NOISED.map((k) => [k, fpProtected[k]]))));

if (reportPath && reportPath !== '-') writeFileSync(reportPath, JSON.stringify({ ...report, probe, headers: pick(last) }, null, 2));
ws.close();
server.close();
server6.close();
console.log(failed ? `RESULT: FAIL (${failed})` : 'RESULT: PASS');
process.exit(failed ? 1 : 0);
