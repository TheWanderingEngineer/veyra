// Quick Wheel (UI-060) end to end, for tests/wheel/wheel_e2e.ps1 (Windows) and wheel_e2e_mac.sh:
//   node wheel_cdp.mjs <port> <win|mac> <phase: main|verify> [shotsDir]
// Drives a Veyra test build (--veyra-wheel-test) over its test-only CDP port: bridge commands from the sidebar page
// (wheel.test*: mouse events posted to Veyra's own window queue, never OS input), the settings page's wheel.*
// commands, and a local fixture page (a link, an image, a video, text; a page that cancels its context menu).
// In test mode the normal context menu is counted and cancelled instead of shown, and copies are recorded instead of
// touching the desktop's clipboard.
//   main:   quick click = normal menu; hold = wheel; centre release cancels; each context's ring and actions; drags,
//           text-selection drags and pages that cancel the menu never open it; open latency and frame timings;
//           light / dark screenshots; settings changed through the settings page (then the wrapper restarts Veyra).
//   verify: the settings survived the restart and the wheel uses them (hold time, click mode, the reordered ring).
// Prints "PASS|FAIL <what>" / "INFO" lines; exits 1 on any failure.
import { createServer } from 'node:http';

import { mkdirSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';


const [port, platform, phase = 'main', shotsDir] = process.argv.slice(2);
const mac = platform === 'mac';

const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
let failed = 0;
const check = (ok, what, detail = '') => {
  console.log(`${ok ? 'PASS' : 'FAIL'}  ${what}${detail ? ` (${detail})` : ''}`);
  if (!ok) failed++;
  return ok;
};
const info = (what) => console.log(`INFO  ${what}`);
if (shotsDir) mkdirSync(shotsDir, { recursive: true });

// ---------------------------------------------------------------- fixture pages
const PNG = Buffer.from(
  'iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAQAAAC1HAwCAAAAC0lEQVR42mNkYAAAAAYAAjCB0C8AAAAASUVORK5CYII=',
  'base64',
);
const PAGE = `<!doctype html><html><head><meta charset="utf-8"><title>Wheel fixture</title><style>
  html,body{margin:0;height:100%;font:18px system-ui,sans-serif;background:linear-gradient(135deg,#e9e4ff,#fef6e8 60%,#e3f4ff)}
  h1{position:absolute;left:48px;top:24px;margin:0;font-size:28px;color:#2b2540}
  #lnk{position:absolute;left:48px;top:110px;font-size:22px}
  #img{position:absolute;left:48px;top:170px;width:160px;height:120px;image-rendering:pixelated}
  #vid{position:absolute;left:260px;top:170px;width:240px;height:135px;background:#123}
  #txt{position:absolute;left:48px;top:330px;width:460px;margin:0;line-height:1.5;color:#333}
</style></head><body><h1>Quick Wheel fixture</h1>
<a id="lnk" href="/target">A link to another page</a>
<img id="img" src="/img.png" alt="test image">
<video id="vid" muted playsinline></video>
<p id="txt">Some selectable words for the Quick Wheel: hold the right button on a selection to search or copy it.</p>
<canvas id="cv" width="64" height="36" hidden></canvas>
<script>{const c=document.getElementById('cv'),g=c.getContext('2d');let n=0;setInterval(()=>{g.fillStyle='hsl('+(n++*9%360)+' 60% 45%)';g.fillRect(0,0,64,36);},50);
// A real file (a playback rate applies; a live stream always plays at 1x): one second of the canvas, recorded.
const v=document.getElementById('vid');const rec=new MediaRecorder(c.captureStream(20),{mimeType:'video/webm'});const parts=[];
rec.ondataavailable=(e)=>parts.push(e.data);rec.onstop=()=>{v.src=URL.createObjectURL(new Blob(parts,{type:'video/webm'}));v.loop=true;
v.oncanplay=()=>{window.__vidReady=true;};v.play().catch(()=>{});};rec.start();setTimeout(()=>rec.stop(),1000);}</script>
<script>window.__ev=[];for(const t of ['contextmenu','mousedown','mouseup'])addEventListener(t,(e)=>__ev.push(t+e.button));</script>
</body></html>`;
const CANCEL = `<!doctype html><html><head><title>Cancels</title></head><body style="margin:0;height:100vh;background:#eef">
<p>This page cancels its context menu.</p><script>addEventListener('contextmenu',(e)=>e.preventDefault());</script></body></html>`;
// A tall page for the trackpad checks (Mac): a link and a text field near the top.
const SCROLL = `<!doctype html><html><head><meta charset="utf-8"><title>Scroll</title></head>
<body style="margin:0;height:5000px;background:linear-gradient(#eef3ff,#fff1e8)">
<a id="lnk" href="/target" style="position:absolute;left:40px;top:60px;font:22px system-ui">A link to another page</a>
<input id="field" style="position:absolute;left:40px;top:130px;width:220px;font:18px system-ui" placeholder="A text field">
</body></html>`;
const server = createServer((req, res) => {
  if (req.url === '/img.png') {
    res.writeHead(200, { 'content-type': 'image/png', 'cache-control': 'max-age=600' });
    return res.end(PNG);
  }
  res.writeHead(200, { 'content-type': 'text/html; charset=utf-8' });
  res.end(req.url.startsWith('/cancel') ? CANCEL : req.url.startsWith('/scroll') ? SCROLL : req.url.startsWith('/target') ? '<title>Target</title><p>Target page' : PAGE);
});
await new Promise((r) => server.listen(0, '127.0.0.1', r));
const base = `http://127.0.0.1:${server.address().port}`;

// ---------------------------------------------------------------- CDP
async function targets() {
  try {
    return await (await fetch(`http://127.0.0.1:${port}/json/list`)).json();
  } catch {
    return [];
  }
}
async function connect(target) {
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
      pending.set(id, { res, rej });
      ws.send(JSON.stringify({ id, method, params }));
    });
  const js = async (expression) => {
    const r = await send('Runtime.evaluate', { expression, awaitPromise: true, returnByValue: true });
    if (r.exceptionDetails) throw new Error(JSON.stringify(r.exceptionDetails).slice(0, 300));
    return r.result.value;
  };
  return { ws, send, js, close: () => ws.close() };
}
const until = async (fn, ms = 6000, step = 50) => {
  for (let waited = 0; waited < ms; waited += step) {
    try {
      const v = await fn();
      if (v) return v;
    } catch {
      /* Navigating. */
    }
    await sleep(step);
  }
  return false;
};
const queryJs = (cmd, args) => `new Promise((res) => window.cefQuery({ request: JSON.stringify({ v: 1, cmd: ${JSON.stringify(cmd)}, args: ${JSON.stringify(args)} }),
    persistent: false, onSuccess: (r) => { try { res(JSON.parse(r)); } catch { res(r); } }, onFailure: (c, m) => res({ error: c, message: m }) }))`;

let sidebarTarget;
for (let i = 0; i < 150 && !sidebarTarget; i++) {
  sidebarTarget = (await targets()).find((x) => x.type === 'page' && x.url.startsWith('veyra://ui/'));
  if (!sidebarTarget) await sleep(300);
}
if (!sidebarTarget) {
  console.log('FAIL  sidebar target');
  process.exit(1);
}
const sb = await connect(sidebarTarget);
const call = (cmd, args = {}) => sb.js(queryJs(cmd, args));
await until(async () => typeof (await call('settings.getTheme')) === 'object', 15000, 200);

const setup = await call('wheel.testSetup');
if (!check(setup && setup.ok === true, 'test mode on (--veyra-wheel-test)', JSON.stringify(setup).slice(0, 120))) process.exit(1);
const state = () => call('wheel.testState');
check(!!(await until(async () => (await state()).pageReady, 15000, 200)), 'the wheel page is pre-warmed (ready before the first hold)');

const activeTab = async () => (await state()).tabs.find((t) => t.active);
async function go(url) {
  await call('nav.go', { text: url });
  return until(async () => (await activeTab())?.url.startsWith(url), 10000, 100);
}
async function pageTarget(prefix) {
  let t = null;
  await until(async () => (t = (await targets()).find((x) => x.type === 'page' && x.url.startsWith(prefix))), 8000, 100);
  return t ? connect(t) : null;
}
const mouse = (type, p) => call('wheel.testMouse', { type, x: p.x, y: p.y });
const toScreen = async (x, y) => call('wheel.testTabPoint', { x, y });
async function center(page, sel) {
  const r = await page.js(`(() => { const r = document.querySelector(${JSON.stringify(sel)}).getBoundingClientRect(); return { x: r.left + r.width / 2, y: r.top + r.height / 2 }; })()`);
  return toScreen(r.x, r.y);
}
// The point of wedge |i| of |n| at |dist| DIPs from the ring's centre (wedge 0 at the top, clockwise).
const wedgePoint = (s, i, dist = s.radius * 0.66) => {
  const a = ((i * 360) / s.wedges.length) * (Math.PI / 180);
  return { x: s.cx + Math.sin(a) * dist, y: s.cy - Math.cos(a) * dist };
};
// A right press at |p| that reaches the page: on the Mac test machine (display asleep, so the window counts as
// occluded) the first press after a tab switch sometimes never reaches Chromium (no context menu request, with or
// without the wheel); such a press is released and tried once more, and counted.
let lostPresses = 0;
async function press(p) {
  for (let attempt = 0; attempt < 2; attempt++) {
    const r0 = (await state()).requests;
    await mouse('down', p);
    if (await until(async () => (await state()).requests > r0, 1500)) return true;
    lostPresses++;
    await mouse('up', p);
    await sleep(400);
  }
  return false;
}
// Opens the wheel with a hold at |p|; returns its state (or null).
async function hold(p, waitMs = 2500) {
  const before = (await state()).opens;
  await press(p);
  const s = await until(async () => {
    const st = await state();
    return st.opens > before && st.open && st.visible ? st : null;
  }, waitMs);
  if (!s) {
    const st = await state();
    info(`no wheel: trace ${st.trace.slice(-6).join(' ')}; close ${st.closeReason}; open ${st.open} visible ${st.visible}`);
    await mouse('up', p);  // The button state back to up for the next step.
    await sleep(300);
  }
  return s || null;
}
// Runs wedge |id| of the open wheel (move there, release). Returns the state after.
async function runWedge(s, id) {
  const i = s.wedges.indexOf(id);
  if (i < 0) return null;
  const p = wedgePoint(s, i);
  await mouse('move', { x: (s.cx + p.x) / 2, y: (s.cy + p.y) / 2 });
  await mouse('move', p);
  await until(async () => (await state()).selected === i, 1500);
  await mouse('up', p);
  return until(async () => {
    const st = await state();
    return !st.open && st.ran.includes(id) ? st : null;
  }, 3000);
}
// The link from the hub to the selected wedge (ui/src/pages/wheel: the beam and the rim arc, rotated with the
// highlight). Two ways: the page's DOM over DevTools when the overlay's off-screen page is listed (which wedge is lit,
// the link's angle once its glide settled), and always the pixels of the overlay's last frame (wheel.testFrame): in
// the gap between the hub and the wedges, the accent shows toward the selected wedge and nowhere else.
async function checkLink(s, i) {
  const n = s.wedges.length;
  // Connected for this check only (no DevTools session stays on the overlay's page for the rest of the run).
  const t = (await targets()).find((x) => x.type === 'page' && x.url.startsWith('veyra://wheel/'));
  const wheelPage = t ? await connect(t).catch(() => null) : null;
  if (!wheelPage) info('the wheel page is not listed over DevTools: the link is checked on its pixels only');
  if (wheelPage) {
    const want = (360 * i) / n;
    const dom = await until(async () => {
      const d = await wheelPage.js(`(() => { const l = document.querySelector('.link'); if (!l) return null;
        const m = /rotate\\((-?[\\d.]+)deg\\)/.exec(l.style.transform); const t = getComputedStyle(l).transform;
        return { selected: document.getElementById('wheel').dataset.selected, on: l.classList.contains('on'),
          angle: m ? Number(m[1]) : null, settled: !l.getAnimations().length, beam: !!l.querySelector('.link-beam')?.getAttribute('d'),
          arc: !!l.querySelector('.link-arc')?.getAttribute('d'), opacity: Number(getComputedStyle(l).opacity) }; })()`);
      return d && d.selected === String(i) && d.settled ? d : null;
    }, 1500);
    if (i >= 0) {
      const a = dom ? ((dom.angle % 360) + 360) % 360 : NaN;
      check(!!dom && dom.on && dom.beam && dom.arc && dom.opacity > 0.9 && Math.abs(a - want) < 0.5,
        `the wheel links the hub to the selected wedge (${i}: beam and rim arc at ${want}°)`, JSON.stringify(dom));
    } else {
      check(!!dom && !dom.on && dom.opacity < 0.05, 'no wedge selected: no link', JSON.stringify(dom));
    }
    wheelPage.close();
  }
  // The pixels: wedge i's direction vs the opposite one, in the gap between the hub (47) and the wedges' fill (54) of
  // the comfortable ring (outer radius 146).
  if (s.radius < 140) return;
  await sleep(250);
  const frame = await call('wheel.testFrame');
  if (!frame?.png) return info('link pixels: no frame');
  const px = await sb.js(`(async () => {
    const img = await new Promise((r, j) => { const m = new Image(); m.onload = () => r(m); m.onerror = j; m.src = 'data:image/png;base64,${frame.png}'; });
    const c = document.createElement('canvas'); c.width = img.width; c.height = img.height;
    const g = c.getContext('2d'); g.drawImage(img, 0, 0);
    const k = ${s.scale || 1}, R = 50.5 * k;
    const at = (deg) => { const x = Math.round(c.width / 2 + Math.sin(deg * Math.PI / 180) * R), y = Math.round(c.height / 2 - Math.cos(deg * Math.PI / 180) * R);
      const d = g.getImageData(x, y, 1, 1).data; return { r: d[0], g: d[1], b: d[2], a: d[3] }; };
    const out = []; for (let w = 0; w < ${n}; w++) out.push(at(w * 360 / ${n})); return out; })()`).catch((e) => String(e));
  if (!Array.isArray(px)) return info(`link pixels: ${px}`);
  // Violet: blue well above green (the accent), on an opaque pixel.
  const violet = px.map((p) => p.a > 200 && p.b - p.g > 45);
  const lit = violet.map((v, w) => (v ? w : -1)).filter((w) => w >= 0);
  check(i >= 0 ? lit.length === 1 && lit[0] === i : lit.length === 0,
    i >= 0 ? `the frame shows the link toward wedge ${i} only` : 'the frame shows no link', JSON.stringify(px.map((p) => `${p.r},${p.g},${p.b},${p.a}`)));
}
const closeOtherTabs = async (keepId) => {
  for (const t of (await state()).tabs) if (t.id !== keepId) await call('tabs.close', { id: t.id });
  await call('tabs.activate', { id: keepId });
  await sleep(300);
};
// A picture of the wheel over the page: the overlay's own last frame (wheel.testFrame) drawn over a DevTools capture
// of the page under it, composed in the page's canvas. No screen capture: it works with the window behind others.
async function shot(name, s, pg) {
  if (!shotsDir || !s || !pg) return;
  try {
    const frame = await call('wheel.testFrame');
    if (!frame.png) return info(`screenshot ${name}: no frame`);
    const o = await toScreen(0, 0);
    const z = ((await toScreen(100, 0)).x - o.x) / 100 || 1;
    const side = s.surface;
    const clip = { x: (s.cx - side / 2 - o.x) / z, y: (s.cy - side / 2 - o.y) / z, width: side / z, height: side / z, scale: (s.scale || 1) * z };
    const under = await pg.send('Page.captureScreenshot', { format: 'png', clip });
    const out = await pg.js(`(async () => {
      const load = (src) => new Promise((r, j) => { const i = new Image(); i.onload = () => r(i); i.onerror = j; i.src = src; });
      const a = await load('data:image/png;base64,${under.data}');
      const b = await load('data:image/png;base64,${frame.png}');
      const c = document.createElement('canvas'); c.width = b.width; c.height = b.height;
      const g = c.getContext('2d');
      // The ring's own opacity in the middle of the left wedge (the page must not show through).
      g.drawImage(b, 0, 0);
      // The lowest alpha over the wedges' area (every 10 degrees, at 55 / 70 / 85 % of the radius).
      const R = ${s.radius * (s.scale || 1)};
      const px = g.getImageData(0, 0, c.width, c.height).data;
      let alpha = 255;
      for (let deg = 0; deg < 360; deg += 10) for (const f of [0.55, 0.7, 0.85]) {
        const x = Math.round(c.width / 2 + Math.sin(deg * Math.PI / 180) * R * f);
        const y = Math.round(c.height / 2 - Math.cos(deg * Math.PI / 180) * R * f);
        alpha = Math.min(alpha, px[(y * c.width + x) * 4 + 3]);
      }
      g.clearRect(0, 0, c.width, c.height);
      g.drawImage(a, 0, 0, c.width, c.height); g.drawImage(b, 0, 0);
      return { url: c.toDataURL('image/png'), alpha };
    })()`);
    const url = out.url;
    if (name.includes('-dark') || name.includes('-light')) {
      check(out.alpha >= 235, `screenshot ${name}: the ring is opaque enough over the page`, `alpha ${out.alpha}`);
    }
    writeFileSync(join(shotsDir, `${name}.png`), Buffer.from(url.split(',')[1], 'base64'));
    info(`screenshot ${name}.png`);
  } catch (e) {
    info(`screenshot ${name} failed: ${String(e).slice(0, 160)}`);
  }
}

// ---------------------------------------------------------------- the settings page (wheel.* commands)
async function settingsPage() {
  await call('tabs.new', { url: 'veyra://settings/#wheel' });
  const page = await pageTarget('veyra://settings');
  if (!page) return null;
  await until(async () => (await page.js(queryJs('wheel.get', {}))).holdMs > 0, 10000, 200);
  return page;
}
const wheelCall = (page, cmd, args = {}) => page.js(queryJs(cmd, args));

if (phase === 'verify') {
  // ---------------------------------------------------------------- after the restart
  const settings = await settingsPage();
  const w = settings ? await wheelCall(settings, 'wheel.get') : null;
  check(w && w.holdMs === 500, 'hold time kept across the restart', w && String(w.holdMs));
  check(w && w.activation === 'click', 'click mode kept across the restart', w && w.activation);
  const pageRing = w ? w.contexts.page.actions.filter((a) => a.on).map((a) => a.id) : [];
  check(pageRing[0] === 'reload' && pageRing.includes('newTab'), 'the reordered page ring kept across the restart', pageRing.join(','));
  settings?.close();
  await go(`${base}/`);  // The settings tab becomes the fixture page.
  await sleep(500);
  const page = await pageTarget(`${base}/`);
  const p = await toScreen(560, 470);
  // 500 ms: the wheel cannot be there sooner. (Measured from the press: on the Mac the bridge does not answer while
  // the menu decision waits in its event tracking loop, so "not open yet at 300 ms" cannot be asked there.)
  let s = null;
  let took = 0;
  for (let attempt = 0; attempt < 2 && !s; attempt++) {
    const st0 = await state();
    const t0 = Date.now();
    await mouse('down', p);
    s = await until(async () => {
      const st = await state();
      return st.opens > st0.opens && st.open && st.visible ? st : null;
    }, 3000, 20);
    took = Date.now() - t0;
    if (!s && (await state()).requests === st0.requests) {
      info('press lost (no menu request), retried');
      await mouse('up', p);
      await sleep(400);
    }
  }
  check(!!s && took >= 480, 'the longer hold time is used (the wheel opens 500 ms or more after the press)', `${took} ms`);
  check(!!s && s.wedges[0] === 'reload', 'the wheel opens with the reordered ring', s && s.wedges.join(','));
  if (s) {
    await mouse('up', p);
    await sleep(250);
    const st = await state();
    check(st.open && st.clickMode, 'click mode: the wheel stays open after the release');
    // A click on the top wedge (reload).
    const q = wedgePoint(st, 0);
    await mouse('move', q);
    await mouse('ldown', q);
    await mouse('lup', q);
    const after = await until(async () => {
      const x = await state();
      return !x.open ? x : null;
    }, 2000);
    check(!!after && after.lastRan === 'reload', 'click mode: a click on a wedge runs it', after && after.lastRan);
  }
  // Mac trackpad with the kept settings: two fingers rest 500 ms; lifting keeps the ring (click mode); a click runs.
  if (mac) {
    await sleep(800);
    const fingers = (type, dx = 0, dy = 0) => call('wheel.testFingers', { type, x: p.x, y: p.y, dx, dy });
    const st0 = await state();
    const t0 = Date.now();
    await fingers('down');
    const f = await until(async () => {
      const st = await state();
      return st.opens > st0.opens && st.open && st.visible ? st : null;
    }, 3000, 20);
    const ms = Date.now() - t0;
    check(!!f && ms >= 480, 'trackpad: the longer hold time is used (500 ms)', `${ms} ms`);
    if (f) {
      await fingers('move', 0, -70);
      check(!!(await until(async () => (await state()).selected === 0, 1500)), 'trackpad (click mode): sliding up selects the top wedge');
      await fingers('up');
      await sleep(300);
      const st = await state();
      check(st.open && st.clickMode, 'trackpad (click mode): lifting the fingers keeps the ring open', `open ${st.open}`);
      const q = wedgePoint(st, 0);
      await mouse('move', q);
      await mouse('ldown', q);
      await mouse('lup', q);
      const after = await until(async () => ((x) => (!x.open ? x : null))(await state()), 2000);
      check(!!after && after.lastRan === 'reload', 'trackpad (click mode): a click on a wedge runs it', after && after.lastRan);
    }
  }
  page?.close();
  // Back to the defaults (the profile is thrown away anyway).
  server.close();
  console.log(failed ? `FAILED ${failed}` : 'ALL PASSED');
  process.exit(failed ? 1 : 0);
}

// ---------------------------------------------------------------- main phase
// A tab of its own (no back history), the start tab closed.
const startTab = (await activeTab()).id;
await call('tabs.new', { url: `${base}/` });
check(!!(await until(async () => (await activeTab())?.url.startsWith(`${base}/`), 10000, 100)), 'fixture page open');
const fixtureTab = (await activeTab()).id;
if (startTab !== fixtureTab) await call('tabs.close', { id: startTab });
await sleep(300);
const page = await pageTarget(`${base}/`);
check(!!page, 'fixture page target');
await until(async () => (await page.js('document.readyState')) === 'complete', 5000);
const vp = await page.js('({ w: innerWidth, h: innerHeight })');
info(`viewport ${vp.w}x${vp.h}`);
const blank = await toScreen(Math.min(vp.w - 120, 760), Math.min(vp.h - 100, 520));

// 1. A quick click shows the normal menu.
{
  // Press and release queued together (separate bridge calls could not reach a Mac window while its menu decision
  // waits in an event tracking loop: the release would only come after the hold time).
  const s0 = await state();
  await mouse('click', blank);
  const s1 = await until(async () => {
    const s = await state();
    return s.menus > s0.menus ? s : null;
  }, 3000);
  check(!!s1, 'quick click: the normal context menu comes', s1 ? `menus ${s1.menus}` : 'no menu');
  await sleep(400);
  check((await state()).opens === s0.opens, 'quick click: no wheel');
  info(`hold trace: ${(await state()).trace.join(' ')}`);
}

// 2. A hold opens the wheel; releasing in the centre cancels.
let firstOpen = null;
{
  const t0 = Date.now();
  const s = await hold(blank);
  firstOpen = s;
  check(!!s, 'hold: the wheel opens', s ? `${Date.now() - t0} ms after the press (hold 250 ms)` : 'not open');
  if (s) {
    info(`open latency: Open() -> first frame ${s.openMs} ms; page "shown" ${s.shownMs} ms`);
    check(s.openMs >= 0 && s.openMs < 120, 'the first frame is up within 120 ms of the decision', `${s.openMs} ms`);
    check(s.context === 'page', 'context: page', s.context);
    // Muscle memory: all 8 configured slots, every action in its fixed direction, also those that cannot run.
    check(s.wedges.length === 8, 'the page ring keeps all 8 slots', s.wedges.join(','));
    const deg = (id) => (s.wedges.indexOf(id) * 360) / s.wedges.length;
    check(deg('newTab') === 0, 'New tab is up (0°)', String(deg('newTab')));
    check(deg('vaultPage') === 90, 'Vault is right (90°)', String(deg('vaultPage')));
    check(deg('stashPage') === 180, 'Stash is down (180°)', String(deg('stashPage')));
    check(deg('back') === 270, 'Back is left (270°)', String(deg('back')));
    check(s.off.includes('back'), 'Back is dimmed with no history (its slot stays)', s.off.join(','));
    check(s.off.includes('sendPage'), 'Send is dimmed with no other device', s.off.join(','));
    check(!s.off.includes('vaultPage') && !s.off.includes('stashPage'), 'Vault and Stash can run while signed out (they offer the sign-in)', s.off.join(','));
    check(Math.abs(s.cx - blank.x) < 2 && Math.abs(s.cy - blank.y) < 2, 'the ring is centred at the press',
      `${s.cx.toFixed(0)},${s.cy.toFixed(0)} vs ${blank.x.toFixed(0)},${blank.y.toFixed(0)}`);
    await mouse('move', wedgePoint(s, 0));
    check(!!(await until(async () => (await state()).selected === 0, 1500)), 'pointing up selects the top wedge');
    await mouse('move', wedgePoint(s, 1));
    check(!!(await until(async () => (await state()).selected === 1, 1500)), 'pointing at the next wedge moves the selection');
    await checkLink(s, 1);
    await mouse('move', { x: s.cx + 3, y: s.cy - 2 });
    check(!!(await until(async () => (await state()).selected === -1, 1500)), 'the centre dead zone selects nothing');
    await checkLink(s, -1);
    // The dimmed Back slot: pointing at it selects nothing, releasing there runs nothing.
    const backAt = wedgePoint(s, s.wedges.indexOf('back'));
    await mouse('move', { x: (s.cx + backAt.x) / 2, y: (s.cy + backAt.y) / 2 });
    await mouse('move', backAt);
    await sleep(250);
    check((await state()).selected === -1, 'pointing at a dimmed slot selects nothing');
    await mouse('up', backAt);
    const after = await until(async () => {
      const x = await state();
      return !x.open ? x : null;
    }, 2000);
    check(!!after && after.lastRan === '', 'releasing over a dimmed slot cancels (nothing runs)');
    const hidden = await until(async () => !(await state()).visible, 1500);
    check(!!hidden, 'the overlay hides after the fade');
  }
}

// 3. Frame timings while the wheel follows the pointer (60 fps target).
{
  await call('wheel.testPerf', { on: true });
  const s = await hold(blank);
  if (s) {
    for (let k = 0; k < 60; k++) {
      const a = (k / 60) * Math.PI * 4;
      await mouse('move', { x: s.cx + Math.sin(a) * 90, y: s.cy - Math.cos(a) * 90 });
      await sleep(16);
    }
    await mouse('move', { x: s.cx, y: s.cy });
    await mouse('up', { x: s.cx, y: s.cy });
    const r = await until(async () => {
      const x = await state();
      return x.frames ? x : null;
    }, 3000);
    info(`frame timings while open: ${r ? r.frames : 'none reported'}`);
    const p95 = r ? Number(/p95=([\d.]+)/.exec(r.frames)?.[1]) : NaN;
    check(Number.isFinite(p95) && p95 <= 34, 'frame interval p95 <= 34 ms while the selection moves', r ? r.frames : '');
  } else check(false, 'perf: wheel opened');
  await call('wheel.testPerf', { on: false });
  await sleep(400);
}

// 4. The page ring's actions run (release over the wedge).
async function ringRun(p, id, what, verify) {
  const s = await hold(p);
  if (!s) return check(false, `${what}: wheel opened`);
  if (!s.wedges.includes(id) || s.off.includes(id)) {
    await mouse('up', { x: s.cx, y: s.cy });
    await sleep(350);
    return check(false, `${what}: "${id}" is in the ring and can run`, `${s.wedges.join(',')} off ${s.off.join(',')}`);
  }
  const after = await runWedge(s, id);
  check(!!after, `${what}: release over "${id}" runs it`, after ? '' : JSON.stringify((await state()).ran));
  await sleep(500);
  if (verify) await verify(after);
  await sleep(350);
  return after;
}
const lastReport = async (prefix) => (await state()).reports.filter((r) => r.startsWith(prefix)).pop() || '';

// PG-007: Screenshot opens the screenshot tool over the page (tests/screenshot covers the tool); Esc closes it.
await ringRun(blank, 'screenshot', 'page: Screenshot', async () => {
  const t = await until(async () => (await targets()).find((x) => x.type === 'page' && x.url.startsWith('veyra://screenshot/')), 6000);
  check(!!t, 'page: Screenshot opens the screenshot tool');
  if (!t) return;
  const o = await connect(t);
  await until(() => o.js("document.documentElement.dataset.ready === '1'"), 4000);
  await o.send('Input.dispatchKeyEvent', { type: 'rawKeyDown', windowsVirtualKeyCode: 27, key: 'Escape', code: 'Escape' }).catch(() => {});
  o.close();
  check(!!(await until(async () => !(await targets()).some((x) => x.url.startsWith('veyra://screenshot/')), 4000)), 'page: Esc closes the screenshot tool');
});
await ringRun(blank, 'newTab', 'page: New tab', async () => {
  const st = await state();
  check(st.tabs.length === 2 && !st.tabs.find((t) => t.active).url.startsWith(base), 'page: New tab opens and shows a new tab', st.tabs.map((t) => t.url).join(' '));
  await closeOtherTabs(fixtureTab);
});
// A closed web page (a closed new tab page is not kept for reopening).
await call('tabs.new', { url: `${base}/target` });
await until(async () => (await state()).tabs.some((t) => t.url.startsWith(`${base}/target`)), 4000);
await sleep(300);
await closeOtherTabs(fixtureTab);
await ringRun(blank, 'reopenClosed', 'page: Reopen closed tab', async () => {
  const st = await state();
  check(st.tabs.some((t) => t.url.startsWith(`${base}/target`)), 'page: Reopen brings the closed tab back', st.tabs.map((t) => t.url).join(' '));
  await closeOtherTabs(fixtureTab);
});
// Signed out of Veyra Sync: Save to Vault / Move to Stash open the Vault / Stash, which offer the sign-in.
await ringRun(blank, 'vaultPage', 'page: Save to Vault (signed out)', async () => {
  check((await lastReport('vault=')) === 'vault=sign-in', 'page: Save to Vault while signed out opens the Vault', await lastReport('vault='));
  const st = await state();
  check(st.tabs.some((t) => t.active && t.url.startsWith('veyra://vault')), 'page: the Vault page is shown (sign-in offer)', st.tabs.map((t) => t.url).join(' '));
  await closeOtherTabs(fixtureTab);
});
await ringRun(blank, 'stashPage', 'page: Move to Stash (signed out)', async () => {
  check((await lastReport('stash=')) === 'stash=sign-in', 'page: Move to Stash while signed out opens the Stash', await lastReport('stash='));
  await sleep(300);
});
await ringRun(blank, 'commandCenter', 'page: Command center', async () => {
  const pal = await until(async () => (await targets()).find((x) => x.url.startsWith('veyra://palette')), 3000);
  check(!!pal, 'page: Command center opens the palette');
  await call('palette.open', {});
  await sleep(400);
});

// 5. Link.
{
  const p = await center(page, '#lnk');
  await ringRun(p, 'copyLink', 'link: Copy link', async () => {
    check((await lastReport('clipboard-text=')) === `clipboard-text=${base}/target`, 'link: the link address is copied');
  });
  check((await state()).context === 'link', 'context: link');
  await ringRun(p, 'openLinkBackground', 'link: Open in background tab', async () => {
    const st = await state();
    const opened = st.tabs.find((t) => t.url.startsWith(`${base}/target`));
    check(!!opened && !opened.active && st.tabs.find((t) => t.active).id === fixtureTab, 'link: opens in a background tab', st.tabs.map((t) => t.url).join(' '));
    await closeOtherTabs(fixtureTab);
  });
  const s = await hold(p);
  if (s) {
    check(s.wedges[0] === 'openLinkTab', 'link ring: up = open in a new tab', s.wedges.join(','));
    await mouse('up', { x: s.cx, y: s.cy });
    await sleep(400);
  }
}

// 6. Image.
{
  const p = await center(page, '#img');
  await ringRun(p, 'copyImageAddress', 'image: Copy image address', async () => {
    check((await lastReport('clipboard-text=')) === `clipboard-text=${base}/img.png`, 'image: the image address is copied');
  });
  check((await state()).context === 'image', 'context: image');
  await ringRun(p, 'copyImage', 'image: Copy image', async () => {
    const r = await until(async () => (await lastReport('clipboard-image=')) || null, 4000);
    check(!!r && Number(r.split('=')[1]) > 50, 'image: the image is copied as PNG', r);
  });
  await ringRun(p, 'openImage', 'image: Open image', async () => {
    const st = await state();
    check(st.tabs.some((t) => t.url.startsWith(`${base}/img.png`)), 'image: opens in a new tab');
    await closeOtherTabs(fixtureTab);
  });
}

// 7. Video.
{
  check(!!(await until(async () => page.js('!!window.__vidReady'), 6000)), 'video: the recorded clip plays');
  const p = await center(page, '#vid');
  await ringRun(p, 'speed', 'video: Speed', async () => {
    const r = await until(async () => (await state()).reports.find((x) => x.startsWith('speed=')) || null, 3000);
    check(r === 'speed=1.25', 'video: the playback speed steps to 1.25x', r || 'no report');
    check((await page.js("document.getElementById('vid').playbackRate")) === 1.25, 'video: the page sees the new rate');
  });
  check((await state()).context === 'video', 'context: video');
}

// 8. Selected text.
{
  await page.js("(() => { const r = document.createRange(); r.selectNodeContents(document.getElementById('txt')); const s = getSelection(); s.removeAllRanges(); s.addRange(r); })()");
  const p = await center(page, '#txt');
  await ringRun(p, 'copyText', 'text: Copy', async () => {
    check((await lastReport('clipboard-text=')).startsWith('clipboard-text=Some selectable words'), 'text: the selection is copied');
  });
  check((await state()).context === 'selection', 'context: selection');
  await ringRun(p, 'searchText', 'text: Search', async () => {
    const st = await state();
    const t = st.tabs.find((x) => x.active);
    check(st.tabs.length === 2 && t.id !== fixtureTab && /selectable/.test(decodeURIComponent(t.url)), 'text: a search for the selection opens', t.url.slice(0, 120));
    await closeOtherTabs(fixtureTab);
  });
  await page.js('getSelection().removeAllRanges()');
}

// 9. Never during a left-button drag (text selection), never after a move (a page's right drag).
{
  const s0 = await state();
  const a = await toScreen(60, 345);
  const b = await toScreen(300, 352);
  await mouse('ldown', a);
  await mouse('move', b);
  await mouse('down', b);
  await sleep(700);
  check(!(await state()).open && (await state()).opens === s0.opens, 'a right press during a text-selection drag never opens the wheel');
  await mouse('up', b);
  await mouse('lup', b);
  await sleep(300);
  await page.js('getSelection().removeAllRanges()');

  const s1 = await state();
  await call('wheel.testMouse', { type: 'drag', x: blank.x, y: blank.y, toX: blank.x + 40, toY: blank.y + 6 });
  await sleep(700);
  check((await state()).opens === s1.opens, 'a right drag (moved before the hold time) never opens the wheel');
  await mouse('up', { x: blank.x + 40, y: blank.y + 6 });
  const s2 = await until(async () => {
    const s = await state();
    return s.menus > s1.menus ? s : null;
  }, 2000);
  check(!!s2, 'after a right drag the normal menu comes on the release');
}

// 10. A page that cancels its context menu keeps its own behaviour.
{
  await go(`${base}/cancel`);
  await sleep(500);
  const s0 = await state();
  const p = await toScreen(300, 300);
  await mouse('down', p);
  await sleep(900);
  const s1 = await state();
  check(!s1.open && s1.opens === s0.opens && s1.menus === s0.menus, 'a page that cancels contextmenu: no wheel, no menu');
  await mouse('up', p);
  await sleep(300);
  await go(`${base}/`);
  await sleep(400);
}

// 11. Back appears once there is history; Veyra pages get their own ring.
{
  const s = await hold(blank);
  check(!!s && !s.off.includes('back') && s.wedges.indexOf('back') * 360 / s.wedges.length === 270,
    'Back can run once the tab has history, in the same place (270°)', s && `${s.wedges.join(',')} off ${s.off.join(',')}`);
  if (s) {
    await mouse('up', { x: s.cx, y: s.cy });
    await sleep(400);
  }
}

// 12. Screenshots, light and dark (the theme is set through the settings page, in a background tab), with the
// labels on and in the compact size.
const settings = await settingsPage();
check(!!settings, 'settings page open');
const settingsTab = (await activeTab()).id;
const shotPoints = [['page', blank], ['link', await center(page, '#lnk')], ['image', await center(page, '#img')]];
for (const theme of ['light', 'dark']) {
  if (!settings) break;
  await wheelCall(settings, 'settings.set', { key: 'appearance.theme', value: theme });
  await call('tabs.activate', { id: fixtureTab });
  await sleep(600);
  for (const [what, p] of shotPoints) {
    const s = await hold(p);
    if (!s) continue;
    await mouse('move', wedgePoint(s, 1));
    await sleep(400);
    await shot(`wheel-${what}-${theme}`, s, page);
    await mouse('move', { x: s.cx, y: s.cy });
    await mouse('up', { x: s.cx, y: s.cy });
    await sleep(450);
  }
  await call('tabs.activate', { id: settingsTab });
  await sleep(200);
}
if (settings) {
  await wheelCall(settings, 'wheel.set', { size: 'compact', labels: false });
  await call('tabs.activate', { id: fixtureTab });
  await sleep(400);
  const s = await hold(blank);
  if (s) {
    check(s.surface < firstOpen.surface, 'the compact size gives a smaller ring', `${s.surface} vs ${firstOpen.surface}`);
    await mouse('move', wedgePoint(s, 2));
    await sleep(400);
    await shot('wheel-page-dark-compact-nolabels', s, page);
    await mouse('move', { x: s.cx, y: s.cy });
    await mouse('up', { x: s.cx, y: s.cy });
    await sleep(450);
  }
  await call('tabs.activate', { id: settingsTab });
  await wheelCall(settings, 'wheel.set', { size: 'comfortable', labels: true });
  await wheelCall(settings, 'settings.set', { key: 'appearance.theme', value: 'system' });
}

// 12b. Pomodoro from the wheel (Focus / Skip): dimmed while there is no timer; the timer's tab follows when it is in
// the background and when it is the page under the wheel; with no tab open the timer opens in a background tab and
// applies the action itself.
if (settings) {
  const w0 = await wheelCall(settings, 'wheel.get');
  const ringWith = (ctx, first) => {
    const list = w0.contexts[ctx].actions;
    const on = [...first, ...list.filter((a) => a.on && !first.includes(a.id)).map((a) => a.id)].slice(0, 8);
    return [...on.map((id) => ({ id, on: true })), ...list.filter((a) => !on.includes(a.id)).map((a) => ({ id: a.id, on: false }))];
  };
  const savedPage = w0.contexts.page.actions.map((a) => ({ id: a.id, on: a.on }));
  const savedVeyra = w0.contexts.veyra.actions.map((a) => ({ id: a.id, on: a.on }));
  const pageRing = ['newTab', 'pomodoroToggle', 'vaultPage', 'sendPage', 'stashPage', 'pomodoroSkip', 'back', 'commandCenter'];
  const r1 = await wheelCall(settings, 'wheel.setActions', { context: 'page', actions: ringWith('page', pageRing) });
  const r2 = await wheelCall(settings, 'wheel.setActions', { context: 'veyra', actions: ringWith('veyra', ['pomodoroToggle', 'pomodoroSkip']) });
  check(r1?.contexts?.page.actions[1].id === 'pomodoroToggle' && r2?.contexts?.veyra.actions[0].id === 'pomodoroToggle',
    'pomodoro: Focus and Skip put in the page and Veyra-page rings');
  await call('tabs.activate', { id: fixtureTab });
  await sleep(400);

  const lbl = (s) => s.labels[s.wedges.indexOf('pomodoroToggle')];
  const cancel = async (s) => {
    await mouse('move', { x: s.cx, y: s.cy });
    await mouse('up', { x: s.cx, y: s.cy });
    await sleep(400);
  };
  // Holds at |p|, checks the Focus label and whether Skip can run, runs |id|; returns the state after.
  // The browser reads the timer's state again after the page saved it (a database read, slower under load), and
  // the wheel labels its slots from that copy when it opens: until it shows the expected state, the wheel is
  // closed without running anything and opened again (up to 10 s), so the check waits for the real state instead
  // of a fixed delay.
  const wheelPomo = async (p, what, id, label, skipOn) => {
    let s = null;
    const until10 = Date.now() + 10000;
    for (;;) {
      s = await hold(p);
      if (!s) break;
      if ((lbl(s) === label && !s.off.includes('pomodoroToggle') && s.off.includes('pomodoroSkip') === !skipOn) ||
          Date.now() > until10) break;
      await cancel(s);
    }
    if (!check(!!s, `${what}: wheel opened`)) return null;
    check(lbl(s) === label && !s.off.includes('pomodoroToggle'), `${what}: Focus reads "${label}"`, `${lbl(s)} off ${s.off.join(',')}`);
    check(s.off.includes('pomodoroSkip') === !skipOn, `${what}: Skip ${skipOn ? 'can run' : 'is dimmed (idle timer)'}`, s.off.join(','));
    if (s.off.includes(id)) return cancel(s).then(() => null);
    const after = await runWedge(s, id);
    check(!!after, `${what}: release over "${id}" runs it`);
    return after;
  };
  const pomoOf = (pg) => pg.js(`({ state: document.documentElement.dataset.pomoState, phase: document.documentElement.dataset.pomoPhase, url: location.href })`);
  // Generous waits for the real state (they return as soon as it is there): a timer page in a background tab
  // has a hidden renderer at idle priority, which a busy machine can hold back for seconds.
  const pomoIs = async (pg, state, phase) =>
    until(async () => {
      const x = await pomoOf(pg);
      return x.state === state && (!phase || x.phase === phase) ? x : null;
    }, 15000, 100);
  // The page saved the timer (the browser then reads it again; wheelPomo waits for the wheel to show it).
  const docIs = async (docId, state, phase) =>
    until(async () => {
      const d = await call('workspace.get', { id: docId });
      return d?.data?.run?.state === state && (!phase || d.data.run.phase === phase) ? d : null;
    }, 15000, 100);

  // No Pomodoro yet: both dimmed, in their slots.
  {
    const s = await hold(blank);
    check(!!s && s.off.includes('pomodoroToggle') && s.off.includes('pomodoroSkip') && s.wedges.indexOf('pomodoroToggle') === 1 && s.wedges.indexOf('pomodoroSkip') === 5,
      'pomodoro: with no timer, Focus and Skip are dimmed in their slots', s && `${s.wedges.join(',')} off ${s.off.join(',')}`);
    if (s) await cancel(s);
  }

  // A timer in a background tab.
  const created = await call('workspace.create', { kind: 'pomodoro', title: 'Wheel test' });
  const docId = created?.id;
  check(/^[0-9a-f]{16}$/.test(docId || ''), 'pomodoro: a timer document is created', JSON.stringify(created).slice(0, 80));
  await call('tabs.new', { url: `veyra://pomodoro/?id=${docId}` });
  const pomoTarget = await until(async () => (await targets()).find((x) => x.type === 'page' && x.url.startsWith('veyra://pomodoro/')), 8000, 100);
  const pomo = pomoTarget ? await connect(pomoTarget) : null;
  check(!!pomo && !!(await pomoIs(pomo, 'idle', 'focus')), 'pomodoro: the timer page is open (idle, focus)');
  const pomoTab = (await activeTab()).id;
  await call('tabs.activate', { id: fixtureTab });
  await sleep(800);
  if (pomo) {
    await wheelPomo(blank, 'pomodoro (background tab): start', 'pomodoroToggle', 'Start focus', false);
    check(!!(await pomoIs(pomo, 'running', 'focus')), 'pomodoro (background tab): the page shows running', JSON.stringify(await pomoOf(pomo)));
    check((await lastReport('pomodoro=')) === 'pomodoro=toggle', 'pomodoro: the wheel reports the toggle', await lastReport('pomodoro='));
    check((await activeTab()).id === fixtureTab, 'pomodoro (background tab): the timer tab stays in the background');
    await docIs(docId, 'running');
    await wheelPomo(blank, 'pomodoro (background tab): pause', 'pomodoroToggle', 'Pause', true);
    check(!!(await pomoIs(pomo, 'paused', 'focus')), 'pomodoro (background tab): the page shows paused', JSON.stringify(await pomoOf(pomo)));
    await docIs(docId, 'paused');
    await wheelPomo(blank, 'pomodoro (background tab): skip', 'pomodoroSkip', 'Resume', true);
    check(!!(await pomoIs(pomo, 'idle', 'short')), 'pomodoro (background tab): skip moves to the next phase (short break)', JSON.stringify(await pomoOf(pomo)));
    check(!!(await docIs(docId, 'idle', 'short')), 'pomodoro: the document holds the new phase');

    // The timer's own page under the wheel (the Veyra-page ring).
    await call('tabs.activate', { id: pomoTab });
    await sleep(700);
    const pvp = await pomo.js('({ w: innerWidth, h: innerHeight })');
    const onPomo = await toScreen(40, pvp.h - 40);
    await wheelPomo(onPomo, 'pomodoro (its own tab): start', 'pomodoroToggle', 'Start break', false);
    check(!!(await pomoIs(pomo, 'running', 'short')), 'pomodoro (its own tab): the page shows running', JSON.stringify(await pomoOf(pomo)));
    await docIs(docId, 'running');
    await wheelPomo(onPomo, 'pomodoro (its own tab): pause', 'pomodoroToggle', 'Pause', true);
    check(!!(await pomoIs(pomo, 'paused', 'short')), 'pomodoro (its own tab): the page shows paused', JSON.stringify(await pomoOf(pomo)));
    await docIs(docId, 'paused');
    await wheelPomo(onPomo, 'pomodoro (its own tab): skip', 'pomodoroSkip', 'Resume', true);
    check(!!(await pomoIs(pomo, 'idle', 'focus')), 'pomodoro (its own tab): skip moves to the next phase (focus)', JSON.stringify(await pomoOf(pomo)));
    await docIs(docId, 'idle', 'focus');

    // No tab open: the timer opens in a background tab and starts.
    pomo.close();
    await call('tabs.activate', { id: fixtureTab });
    await call('tabs.close', { id: pomoTab });
    await sleep(800);
    await wheelPomo(blank, 'pomodoro (no tab): start', 'pomodoroToggle', 'Start focus', false);
    const reopened = await until(async () => (await state()).tabs.find((t) => t.url.startsWith(`veyra://pomodoro/?id=${docId}`)), 15000, 100);
    check(!!reopened && !reopened.active && (await activeTab()).id === fixtureTab, 'pomodoro (no tab): the timer opens in a background tab', reopened && reopened.url);
    const t2 = await until(async () => (await targets()).find((x) => x.type === 'page' && x.url.startsWith('veyra://pomodoro/')), 15000, 100);
    const pomo2 = t2 ? await connect(t2) : null;
    const run2 = pomo2 ? await pomoIs(pomo2, 'running', 'focus') : null;
    check(!!run2, 'pomodoro (no tab): the opened timer is running', pomo2 ? JSON.stringify(await pomoOf(pomo2)) : 'no page');
    check(!!run2 && !run2.url.includes('run='), 'pomodoro (no tab): the action is taken out of the address', run2 && run2.url);
    pomo2?.close();
    if (reopened) await call('tabs.close', { id: reopened.id });
  }
  await call('tabs.activate', { id: settingsTab });
  await wheelCall(settings, 'wheel.setActions', { context: 'page', actions: savedPage });
  await wheelCall(settings, 'wheel.setActions', { context: 'veyra', actions: savedVeyra });
}

// 12c. Mac trackpad: two fingers resting (no press) for the hold time open the wheel; sliding them picks; lifting
// runs. Scroll events with the trackpad's phases are posted to Veyra's own queue (NSEvents made from CGEvents, never
// posted to the system); they reach the page like real ones, so a normal scroll is checked to still scroll it.
if (mac) {
  await call('tabs.activate', { id: fixtureTab });
  await sleep(300);
  await go(`${base}/scroll`);
  const sp = await pageTarget(`${base}/scroll`);
  check(!!sp, 'trackpad: scroll fixture page');
  if (sp) {
    await until(async () => (await sp.js('document.readyState')) === 'complete', 5000);
    const scrollY = () => sp.js('Math.round(scrollY)');
    const top = async () => {
      await sp.js('scrollTo(0, 0)');
      await until(async () => (await scrollY()) === 0, 2000);
    };
    const fingers = async (type, p, dx = 0, dy = 0) => {
      const r = await call('wheel.testFingers', { type, x: p.x, y: p.y, dx, dy });
      return !!(r && r.ok);
    };
    const opened = async (opens0, ms = 2000) =>
      until(async () => {
        const st = await state();
        return st.opens > opens0 && st.open && st.visible ? st : null;
      }, ms, 20);
    const settle = async () => {
      await sleep(350);
      return state();
    };
    const fp = await toScreen(420, 320);
    // Made events say "natural scrolling" is off: fingers moving down (dy > 0) scroll the page down.
    const keepTabs = async () => {
      for (const t of (await state()).tabs) if (t.id !== fixtureTab && t.id !== settingsTab) await call('tabs.close', { id: t.id });
      await call('tabs.activate', { id: fixtureTab });
      await sleep(300);
    };
    const ringIndex = (s, id) => s.wedges.indexOf(id);

    // A normal two-finger scroll: the fingers move at once. The page scrolls; no wheel.
    {
      const s0 = await state();
      check(await fingers('down', fp), 'trackpad: a "fingers down" event can be posted');
      for (let k = 0; k < 6; k++) await fingers('move', fp, 0, 40);
      await fingers('up', fp);
      // Its flick goes on scrolling (momentum passes through).
      const y1 = await until(async () => (await scrollY()) > 0 ? scrollY() : null, 2000);
      check(!!y1 && y1 > 0, 'trackpad: a two-finger scroll still scrolls the page', `scrollY ${y1}`);
      for (let k = 0; k < 3; k++) await fingers('flick', fp, 0, 30);
      await fingers('flickEnd', fp);
      const y2 = await until(async () => ((await scrollY()) > y1 ? scrollY() : null), 2000);
      check(!!y2, 'trackpad: the momentum of a normal scroll still scrolls the page', `scrollY ${y1} -> ${y2}`);
      await sleep(500);
      const s1 = await state();
      check(s1.opens === s0.opens, 'trackpad: a scroll that moves first never opens the wheel', s1.fingers);
      info(`trackpad monitor: ${s1.fingersEvents} events, slowest ${s1.fingersMaxUs} µs (it returns every event at once)`);
      check(s1.fingersMaxUs >= 0 && s1.fingersMaxUs < 2000, 'trackpad: the event monitor never holds an event up (< 2 ms each)', `${s1.fingersMaxUs} µs`);
    }

    // Lifted before the hold time (a two-finger tap's touch): nothing.
    {
      await top();
      const s0 = await state();
      await fingers('down', fp);
      await sleep(100);
      await fingers('up', fp);
      await sleep(500);
      check((await state()).opens === s0.opens && (await scrollY()) === 0, 'trackpad: lifting before the hold time does nothing');
    }

    // Resting: the wheel opens after the hold time, centred at the pointer; sliding picks; lifting runs.
    {
      await top();
      const s0 = await state();
      const t0 = Date.now();
      await fingers('down', fp);
      const s = await opened(s0.opens);
      const took = Date.now() - t0;
      check(!!s, 'trackpad: two fingers resting open the wheel (no press)', s ? `${took} ms after the touch (hold 250 ms)` : (await state()).trace.slice(-5).join(' '));
      if (s) {
        check(took >= 240, 'trackpad: not before the hold time', `${took} ms`);
        check(s.fingers.startsWith('open') && s.context === 'page', 'trackpad: the page ring, held by the fingers', `${s.fingers} ${s.context}`);
        check(Math.abs(s.cx - fp.x) < 2 && Math.abs(s.cy - fp.y) < 2, 'trackpad: the ring is centred at the pointer',
          `${s.cx.toFixed(0)},${s.cy.toFixed(0)} vs ${fp.x.toFixed(0)},${fp.y.toFixed(0)}`);
        check(s.openMs >= 0 && s.openMs < 120, 'trackpad: the first frame is up within 120 ms of the decision', `${s.openMs} ms`);
        info(`trackpad open: ${s.trace.filter((x) => x.startsWith('fingers')).slice(-3).join(' ')}`);
        await fingers('move', fp, 0, 30);
        await fingers('move', fp, 0, 30);
        check(!!(await until(async () => (await state()).selected === ringIndex(s, 'stashPage'), 1500)), 'trackpad: sliding down selects the bottom wedge (Stash)');
        await fingers('move', fp, 0, -120);
        check(!!(await until(async () => (await state()).selected === ringIndex(s, 'newTab'), 1500)), 'trackpad: sliding up selects the top wedge (New tab)');
        await fingers('move', fp, 300, 0);
        check(!!(await until(async () => (await state()).selected === ringIndex(s, 'vaultPage'), 1500)), 'trackpad: sliding right selects the right wedge (Vault)');
        await fingers('move', fp, -94, -200);
        check(!!(await until(async () => (await state()).selected === ringIndex(s, 'newTab'), 1500)), 'trackpad: sliding back up selects New tab again (the reach is clamped)');
        check((await scrollY()) === 0, 'trackpad: the page does not scroll under the open wheel');
        await fingers('up', fp);
        const after = await until(async () => {
          const x = await state();
          return !x.open && x.ran.includes('newTab') ? x : null;
        }, 3000);
        check(!!after && after.lastRan === 'newTab', 'trackpad: lifting the fingers runs the selected action (New tab)', after ? after.lastRan : (await state()).lastRan);
        // The flick after the lift is swallowed too.
        for (let k = 0; k < 3; k++) await fingers('flick', fp, 0, 30);
        await fingers('flickEnd', fp);
        await sleep(400);
        const st = await state();
        check(st.tabs.length === 3 && !st.tabs.find((t) => t.active).url.startsWith(base), 'trackpad: New tab opened', st.tabs.map((t) => t.url).join(' '));
        await keepTabs();
        check((await scrollY()) === 0, 'trackpad: the momentum after a lift does not scroll the page');
      }
    }

    // Lifting in the centre cancels (nothing runs); a press while open closes it and the fingers' scroll stays away.
    {
      await top();
      let s0 = await state();
      await fingers('down', fp);
      let s = await opened(s0.opens);
      if (check(!!s, 'trackpad: opens again')) {
        await fingers('move', fp, 0, 60);
        await fingers('move', fp, 0, -60);
        await until(async () => (await state()).selected === -1, 1000);
        await fingers('up', fp);
        const after = await until(async () => ((x) => (!x.open ? x : null))(await state()), 2000);
        check(!!after && after.lastRan === '', 'trackpad: lifting in the centre runs nothing');
        await settle();
      }
      s0 = await state();
      await fingers('down', fp);
      s = await opened(s0.opens);
      if (s) {
        await mouse('ldown', fp);
        await mouse('lup', fp);
        const after = await until(async () => ((x) => (!x.open ? x : null))(await state()), 2000);
        check(!!after && after.closeReason === 'dismissed' && after.lastRan === '', 'trackpad: a click while the fingers hold the wheel closes it', after && after.closeReason);
        await fingers('move', fp, 0, 60);
        await fingers('move', fp, 0, 60);
        await sleep(300);
        check((await scrollY()) === 0, 'trackpad: the rest of that touch does not scroll the page');
        await fingers('up', fp);
        await settle();
      } else check(false, 'trackpad: opened for the click test');
    }

    // A press while arming (a two-finger click comes as a right press; here a left click) cancels the gesture.
    {
      const s0 = await state();
      await fingers('down', fp);
      await mouse('ldown', fp);
      await mouse('lup', fp);
      await sleep(600);
      check((await state()).opens === s0.opens, 'trackpad: a press while the fingers rest cancels the gesture');
      await fingers('up', fp);
      await settle();
    }

    // What is under the pointer: a link gives the link ring; a text field never opens it.
    {
      const lp = await center(sp, '#lnk');
      const s0 = await state();
      await fingers('down', lp);
      const s = await opened(s0.opens);
      check(!!s && s.context === 'link' && s.wedges[0] === 'openLinkTab', 'trackpad: over a link, the link ring', s && `${s.context} ${s.wedges.join(',')}`);
      if (s) {
        await fingers('up', lp);
        await settle();
        const r = await ringRun(lp, 'copyLink', 'trackpad link: Copy link (mouse hold on the same link)');
        if (r) check((await lastReport('clipboard-text=')) === `clipboard-text=${base}/target`, 'trackpad link: the address is right');
      }
      const ip = await center(sp, '#field');
      const s1 = await state();
      await fingers('down', ip);
      await sleep(700);
      const s2 = await state();
      check(s2.opens === s1.opens && s2.trace.includes('fingers-editable'), 'trackpad: never over a text field', s2.trace.slice(-3).join(' '));
      await fingers('up', ip);
      await settle();
    }

    // The setting: off, resting fingers do nothing (the mouse hold still works).
    if (settings) {
      const off = await wheelCall(settings, 'wheel.set', { fingers: false });
      check(off && off.fingers === false, 'trackpad: wheel.set {fingers: false} is stored');
      const s0 = await state();
      await fingers('down', fp);
      await sleep(700);
      check((await state()).opens === s0.opens, 'trackpad: switched off, resting fingers do nothing');
      await fingers('up', fp);
      const back = await wheelCall(settings, 'wheel.set', { fingers: true });
      check(back && back.fingers === true, 'trackpad: back on');
      const bad = await wheelCall(settings, 'wheel.set', { fingers: 'yes' });
      check(bad && bad.error === 400, 'trackpad: wheel.set refuses a non-boolean fingers');
    }
    sp.close();
  }
  await go(`${base}/`);
  await sleep(400);
}

// 13. Settings through the settings page: validation, then values the verify phase checks after a restart.
{
  if (settings) {
    const bad = await wheelCall(settings, 'wheel.set', { holdMs: 333 });
    check(bad && bad.error === 400, 'wheel.set refuses a hold time that is not offered');
    const bad2 = await wheelCall(settings, 'wheel.setActions', { context: 'page', actions: [{ id: 'copyLink', on: true }, { id: 'newTab', on: true }] });
    check(bad2 && bad2.error === 400, 'wheel.setActions refuses an action of another context');
    const w = await wheelCall(settings, 'wheel.get');
    const list = w.contexts.page.actions;
    const reload = list.find((a) => a.id === 'reload');
    const next = [{ ...reload, on: true }, ...list.filter((a) => a.id !== 'reload' && a.on).slice(0, 7), ...list.filter((a) => a.id !== 'reload' && !a.on)];
    const r1 = await wheelCall(settings, 'wheel.setActions', { context: 'page', actions: next.map((a) => ({ id: a.id, on: a.on })) });
    check(r1 && r1.contexts && r1.contexts.page.actions[0].id === 'reload', 'wheel.setActions stores the new order');
    const nine = list.map((a) => ({ id: a.id, on: true }));
    const r2 = await wheelCall(settings, 'wheel.setActions', { context: 'page', actions: nine });
    check(r2 && r2.error === 400, 'more than 8 actions are refused');
    const r3 = await wheelCall(settings, 'wheel.set', { holdMs: 500, activation: 'click' });
    check(r3 && r3.holdMs === 500 && r3.activation === 'click', 'wheel.set stores hold time and click mode');
    // Turned off: a hold gives the normal menu.
    await wheelCall(settings, 'wheel.set', { enabled: false });
    await call('tabs.activate', { id: fixtureTab });
    await sleep(400);
    const s0 = await state();
    if (mac) await press(blank);
    else await mouse('down', blank);
    await sleep(900);
    await mouse('up', blank);
    const s1 = await until(async () => {
      const s = await state();
      return s.menus > s0.menus ? s : null;
    }, 2000);
    check(!!s1 && s1.opens === s0.opens, 'switched off: a hold shows the normal menu');
    await wheelCall(settings, 'wheel.set', { enabled: true });
    settings.close();
  }
}

info(`hold trace (last 40): ${(await state()).trace.join(' ')}`);
info(`presses that never reached the page (retried): ${lostPresses}`);
page?.close();
server.close();
console.log(failed ? `FAILED ${failed}` : 'ALL PASSED');
process.exit(failed ? 1 : 0);
