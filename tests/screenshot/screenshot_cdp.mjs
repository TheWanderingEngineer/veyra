// Screenshot tool (PG-007) end to end, for tests/screenshot/screenshot_e2e.ps1 (Windows) and screenshot_e2e_mac.sh:
//   node screenshot_cdp.mjs <port> <win|mac> <downloadsDir> <browserPid> [shotsDir]
// Drives a Veyra test build (--veyra-screenshot-test, --veyra-download-dir) over its test-only CDP port: the tool is
// opened with the "Take screenshot" command (sidebar bridge commands.run) and driven with CDP mouse / key events on
// its overlay page (never OS input). In test mode copies are recorded instead of touching the desktop's clipboard.
//   - region: a drag over a coloured box gives a PNG of exactly that box (size in device pixels, centre colour);
//   - visible area, full page (a 3000 px page with a fixed header), element (hover + click) as JPEG;
//   - the editor: crop halves the picture, undo brings it back, redact / highlight / arrow keep the size;
//   - saved files are in the downloads folder, named "Screenshot <date> at <time> – 127.0.0.1.png", and listed in
//     Veyra's downloads; Esc closes the tool when picking and when editing;
//   - open / close 50 times: every overlay window and browser closed, no extra processes, memory flat.
// Prints "PASS|FAIL <what>" / "INFO" lines; exits 1 on any failure.
import { execFileSync } from 'node:child_process';
import { createServer } from 'node:http';
import { mkdirSync, readdirSync, readFileSync, statSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';
import { inflateSync } from 'node:zlib';

const [port, platform, downloadsDir, browserPid, shotsDir] = process.argv.slice(2);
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

// ---------------------------------------------------------------- fixture page
const PAGE = `<!doctype html><html><head><meta charset="utf-8"><title>Screenshot fixture</title><style>
  html,body{margin:0;background:rgb(244,241,234);font:16px system-ui,sans-serif}
  body{height:3000px}
  header{position:fixed;top:0;left:0;right:0;height:48px;background:rgb(59,58,143);color:#fff;padding:12px 20px;box-sizing:border-box}
  #card{position:absolute;left:60px;top:140px;width:300px;height:160px;background:rgb(200,40,70)}
  #side{position:absolute;left:420px;top:140px;width:120px;height:120px;background:rgb(30,140,90)}
  #far{position:absolute;left:60px;top:2600px;width:200px;height:100px;background:rgb(40,90,200)}
</style></head><body><header>Fixed header</header><div id="card"></div><div id="side"></div><div id="far"></div></body></html>`;
const server = createServer((req, res) => {
  res.writeHead(200, { 'content-type': 'text/html; charset=utf-8' });
  res.end(PAGE);
});
await new Promise((r) => server.listen(0, '127.0.0.1', r));
const fixture = `http://127.0.0.1:${server.address().port}/shot`;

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
  ws.onclose = () => {
    for (const p of pending.values()) p.rej(new Error('closed'));
    pending.clear();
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
// Esc closes the overlay: its DevTools connection may close before the reply.
const pressEsc = (c) => c.send('Input.dispatchKeyEvent', { type: 'rawKeyDown', windowsVirtualKeyCode: 27, key: 'Escape', code: 'Escape' }).catch(() => {});
const until = async (fn, ms = 8000, step = 50) => {
  for (let waited = 0; waited < ms; waited += step) {
    try {
      const v = await fn();
      if (v) return v;
    } catch {
      /* Not there yet. */
    }
    await sleep(step);
  }
  return false;
};
const queryJs = (cmd, args) => `new Promise((res) => window.cefQuery({ request: JSON.stringify({ v: 1, cmd: ${JSON.stringify(cmd)}, args: ${JSON.stringify(args)} }),
    persistent: false, onSuccess: (r) => { try { res(JSON.parse(r)); } catch { res(r); } }, onFailure: (c, m) => res({ error: c, message: m }) }))`;

const sidebarTarget = await until(async () => (await targets()).find((x) => x.type === 'page' && x.url.startsWith('veyra://ui/')), 45000, 300);
if (!sidebarTarget) {
  console.log('FAIL  sidebar target');
  process.exit(1);
}
const sb = await connect(sidebarTarget);
const call = (cmd, args = {}) => sb.js(queryJs(cmd, args));
await until(async () => typeof (await call('settings.getTheme')) === 'object', 15000, 200);
const st = () => call('screenshot.testState');
if (!check(typeof (await st()).opened === 'number', 'test mode on (--veyra-screenshot-test)')) process.exit(1);

// The tab: the start page navigated to the fixture.
const tabTarget = await until(async () => (await targets()).find((x) => x.type === 'page' && !x.url.startsWith('veyra://ui/') && !x.url.startsWith('devtools')), 20000, 200);
const tab = await connect(tabTarget);
await tab.send('Page.navigate', { url: fixture });
check(!!(await until(async () => (await tab.js('document.readyState + location.href')) === `complete${fixture}`, 15000, 100)), 'fixture page loaded');
const dpr = await tab.js('devicePixelRatio');
const view = await tab.js('({w: innerWidth, h: innerHeight, sx: screenX, sy: screenY, ow: outerWidth, oh: outerHeight})');
info(`device pixel ratio ${dpr}, viewport ${view.w}x${view.h}`);

// ---------------------------------------------------------------- images
function pngInfo(buf) {
  if (buf.length < 24 || buf.readUInt32BE(0) !== 0x89504e47 || buf.toString('latin1', 12, 16) !== 'IHDR') return null;
  return { width: buf.readUInt32BE(16), height: buf.readUInt32BE(20), depth: buf[24], type: buf[25], interlace: buf[28] };
}
/** RGB of the pixel (x, y) of a non-interlaced 8-bit RGB / RGBA PNG. */
function pngPixel(buf, x, y) {
  const h = pngInfo(buf);
  if (!h || h.depth !== 8 || h.interlace || (h.type !== 2 && h.type !== 6)) return null;
  const parts = [];
  for (let o = 8; o < buf.length; ) {
    const len = buf.readUInt32BE(o);
    const type = buf.toString('latin1', o + 4, o + 8);
    if (type === 'IDAT') parts.push(buf.subarray(o + 8, o + 8 + len));
    o += 12 + len;
  }
  const raw = inflateSync(Buffer.concat(parts));
  const bpp = h.type === 6 ? 4 : 3;
  const stride = h.width * bpp;
  let prev = Buffer.alloc(stride);
  let row = null;
  for (let r = 0; r <= y; r++) {
    const f = raw[r * (stride + 1)];
    const line = Buffer.from(raw.subarray(r * (stride + 1) + 1, (r + 1) * (stride + 1)));
    for (let i = 0; i < stride; i++) {
      const a = i >= bpp ? line[i - bpp] : 0;
      const b = prev[i];
      const c = i >= bpp ? prev[i - bpp] : 0;
      const p = a + b - c;
      const pr = Math.abs(p - a) <= Math.abs(p - b) && Math.abs(p - a) <= Math.abs(p - c) ? a : Math.abs(p - b) <= Math.abs(p - c) ? b : c;
      line[i] = (line[i] + [0, a, b, (a + b) >> 1, pr][f]) & 255;
    }
    prev = line;
    row = line;
  }
  return [row[x * bpp], row[x * bpp + 1], row[x * bpp + 2]];
}
function jpegInfo(buf) {
  if (buf[0] !== 0xff || buf[1] !== 0xd8) return null;
  for (let o = 2; o + 9 < buf.length; ) {
    if (buf[o] !== 0xff) return null;
    const m = buf[o + 1];
    const len = buf.readUInt16BE(o + 2);
    if (m >= 0xc0 && m <= 0xcf && m !== 0xc4 && m !== 0xc8 && m !== 0xcc) return { height: buf.readUInt16BE(o + 5), width: buf.readUInt16BE(o + 7) };
    o += 2 + len;
  }
  return null;
}
const near = (a, b, tol = 1) => Math.abs(a - b) <= tol;
// A PNG with its own color profile (iCCP: macOS captures in the display's color space) stores other numbers for the
// same color; viewers convert. The page's colors are then compared loosely.
function hasIcc(buf) {
  for (let o = 8; o + 8 <= buf.length; ) {
    const len = buf.readUInt32BE(o);
    const type = buf.toString('latin1', o + 4, o + 8);
    if (type === 'iCCP') return true;
    if (type === 'IDAT') return false;
    o += 12 + len;
  }
  return false;
}
const tolFor = (buf) => (hasIcc(buf) ? 32 : 6);
const close3 = (rgb, want, tol = 6) => !!rgb && rgb.every((v, i) => Math.abs(v - want[i]) <= tol);
const files = () => new Set(readdirSync(downloadsDir));

// ---------------------------------------------------------------- the overlay
async function open(how = 'command') {
  const before = (await st()).opened;
  if (how === 'command') await call('commands.run', { id: 'screenshot.open' });
  if (!(await until(async () => (await st()).ready && (await st()).opened > before, 10000, 50))) return null;
  const t = await until(async () => (await targets()).find((x) => x.type === 'page' && x.url.startsWith('veyra://screenshot/')), 5000, 50);
  if (!t) return null;
  const o = await connect(t);
  await until(async () => (await o.js("document.documentElement.dataset.ready === '1'")), 5000, 30);
  return o;
}
const mouse = (o, type, x, y, buttons = 0) =>
  o.send('Input.dispatchMouseEvent', { type, x, y, button: type === 'mouseMoved' && !buttons ? 'none' : 'left', buttons, clickCount: type === 'mouseMoved' ? 0 : 1 });
async function drag(o, x0, y0, x1, y1) {
  await mouse(o, 'mouseMoved', x0, y0);
  await mouse(o, 'mousePressed', x0, y0, 1);
  for (let i = 1; i <= 6; i++) await mouse(o, 'mouseMoved', x0 + ((x1 - x0) * i) / 6, y0 + ((y1 - y0) * i) / 6, 1);
  await mouse(o, 'mouseReleased', x1, y1);
}
const clickText = (o, text) =>
  o.js(`(() => { const b = [...document.querySelectorAll('button')].find((x) => x.textContent.trim() === ${JSON.stringify(text)} || x.getAttribute('aria-label') === ${JSON.stringify(text)}); if (!b || b.disabled) return false; b.click(); return true; })()`);
const editing = (o) => until(() => o.js("!!document.querySelector('canvas.picture') && document.querySelector('canvas.picture').width > 0"), 15000, 50);
const statusText = (o) => o.js("document.querySelector('.status')?.textContent ?? ''");
async function save(o, format = 'png') {
  const before = files();
  if (format === 'jpeg') {
    await o.js("(() => { const s = document.querySelector('select'); s.value = 'jpeg'; s.dispatchEvent(new Event('change', { bubbles: true })); })()");
  }
  await clickText(o, 'Save');
  const name = await until(() => {
    const now = [...files()].filter((f) => !before.has(f) && !f.endsWith('.crdownload'));
    return now.length ? now[0] : false;
  }, 10000, 50);
  if (!name) return null;
  await until(async () => (await statusText(o)).startsWith('Saved to Downloads'), 3000, 30);
  await sleep(100);
  return { name, data: readFileSync(join(downloadsDir, name)), status: await statusText(o) };
}
async function waitClosed() {
  return until(async () => !(await st()).open && !(await targets()).some((x) => x.url.startsWith('veyra://screenshot/')), 6000, 50);
}
const s0 = await st();

// ---- Region (and naming, the downloads list).
let o = await open();
check(!!o, 'the command opens the tool over the page');
if (o) {
  const v = await o.js('({w: innerWidth, h: innerHeight, sx: screenX, sy: screenY, ow: outerWidth, oh: outerHeight})');
  check(near(v.w, view.w, 2) && near(v.h, view.h, 2), 'the overlay covers the page area', `${v.w}x${v.h} vs ${view.w}x${view.h} (overlay ${JSON.stringify(v)}, page ${JSON.stringify(view)})`);
  if (shotsDir) writeFileSync(join(shotsDir, `pick_${platform}.png`), Buffer.from((await o.send('Page.captureScreenshot', { format: 'png' })).data, 'base64'));
  await drag(o, 60, 140, 360, 300);
  check(!!(await editing(o)), 'a drag picks a region and opens the editor');
  const label = await o.js("document.querySelector('.dims')?.textContent ?? ''");
  check(label === `${Math.round(300 * dpr)} × ${Math.round(160 * dpr)}`, 'the editor shows the size in device pixels', label);
  if (shotsDir) writeFileSync(join(shotsDir, `edit_${platform}.png`), Buffer.from((await o.send('Page.captureScreenshot', { format: 'png' })).data, 'base64'));
  const r = await save(o);
  const p = r && pngInfo(r.data);
  check(!!p, 'Save writes a PNG into the downloads folder', r?.name);
  if (p) {
    check(near(p.width, 300 * dpr) && near(p.height, 160 * dpr), 'the PNG has the region size (HiDPI-correct)', `${p.width}x${p.height}, dpr ${dpr}`);
    check(close3(pngPixel(r.data, p.width >> 1, p.height >> 1), [200, 40, 70]), 'the PNG shows the selected box', JSON.stringify(pngPixel(r.data, p.width >> 1, p.height >> 1)));
    check(close3(pngPixel(r.data, 2, 2), [200, 40, 70]), 'the region starts exactly at the box (no offset)');
    check(/^Screenshot \d{4}-\d\d-\d\d at \d\d\.\d\d – 127\.0\.0\.1( \(\d+\))?\.png$/.test(r.name), 'the file name has the date, time and site', r.name);
    check(r.status === `Saved to Downloads as ${r.name}`, 'the tool says where it saved', r.status);
    const listed = await until(async () => JSON.stringify(await call('downloads.list')).includes(r.name), 4000, 100);
    check(!!listed, "the file is listed in Veyra's downloads");
  }
  // Copy (recorded in test mode): PNG of the same size.
  const c0 = (await st()).copies;
  await clickText(o, 'Copy');
  const cs = await until(async () => ((await st()).copies > c0 ? st() : false), 4000, 50);
  check(!!cs && near(cs.clipboard.width, 300 * dpr) && near(cs.clipboard.height, 160 * dpr), 'Copy puts the PNG on the clipboard', cs && `${cs.clipboard.width}x${cs.clipboard.height}`);

  // Editor: crop (half), undo, redact / highlight / arrow.
  const box = await o.js("(() => { const r = document.querySelector('canvas.picture').getBoundingClientRect(); return {x: r.x, y: r.y, w: r.width, h: r.height}; })()");
  await clickText(o, 'Crop');
  await drag(o, box.x + 1, box.y + 1, box.x + box.w / 2, box.y + box.h - 1);
  await sleep(100);
  const cropLabel = await o.js("document.querySelector('.dims').textContent");
  const [cw, ch] = cropLabel.split(' × ').map(Number);
  check(near(cw, (300 * dpr) / 2, 3 * dpr) && near(ch, 160 * dpr, 3 * dpr), 'Crop keeps the dragged part', cropLabel);
  await clickText(o, 'Undo');
  await sleep(100);
  check((await o.js("document.querySelector('.dims').textContent")) === label, 'Undo brings the whole region back');
  for (const tool of ['Redact', 'Highlight', 'Arrow']) {
    await clickText(o, tool);
    await drag(o, box.x + box.w * 0.2, box.y + box.h * 0.2, box.x + box.w * 0.6, box.y + box.h * 0.7);
    await sleep(50);
  }
  const c1 = (await st()).copies;
  await clickText(o, 'Copy');
  const cs2 = await until(async () => ((await st()).copies > c1 ? st() : false), 4000, 50);
  check(!!cs2 && cs2.clipboard.width === cs.clipboard.width && cs2.clipboard.bytes !== cs.clipboard.bytes, 'redact, highlight and arrow change the picture, not its size');
  check(!(await o.js("[...document.querySelectorAll('button')].some((b) => b.textContent.trim() === 'Vault')")), 'no Vault button without a signed-in Vault');
  if (shotsDir) writeFileSync(join(shotsDir, `annotated_${platform}.png`), Buffer.from((await o.send('Page.captureScreenshot', { format: 'png' })).data, 'base64'));

  // Esc while editing closes it.
  await pressEsc(o);
  check(!!(await waitClosed()), 'Esc closes the tool while editing');
  o.close();
}

// ---- Esc while picking.
o = await open();
if (o) {
  await pressEsc(o);
  check(!!(await waitClosed()), 'Esc closes the tool while picking');
  o.close();
}

// ---- Visible area.
o = await open();
if (o) {
  await clickText(o, 'Visible');
  check(!!(await editing(o)), 'Visible goes straight to the editor');
  const r = await save(o);
  const p = r && pngInfo(r.data);
  check(!!p && near(p.width, view.w * dpr, 2) && near(p.height, view.h * dpr, 2), 'the visible area PNG has the viewport size', p && `${p.width}x${p.height}`);
  if (p) check(close3(pngPixel(r.data, Math.round(100 * dpr), Math.round(200 * dpr)), [200, 40, 70], tolFor(r.data)), 'the visible picture is the page', JSON.stringify(pngPixel(r.data, Math.round(100 * dpr), Math.round(200 * dpr))) + (hasIcc(r.data) ? ' (color profile in the PNG)' : ''));
  await clickText(o, 'Done').catch(() => {});
  check(!!(await waitClosed()), 'Done closes the tool');
  o.close();
}

// ---- Full page (long page, fixed header).
o = await open();
if (o) {
  const t0 = Date.now();
  await clickText(o, 'Full page');
  check(!!(await editing(o)), 'Full page captures the whole page');
  info(`full page capture took ${Date.now() - t0} ms`);
  const r = await save(o);
  const p = r && pngInfo(r.data);
  check(!!p && near(p.height, 3000 * dpr, 2), 'the full page PNG is as tall as the page', p && `${p.width}x${p.height}`);
  check(!!p && p.width >= view.w * dpr * 0.9 && p.width <= view.w * dpr + 2, 'the full page PNG is as wide as the page', p && `${p.width}`);
  if (p) {
    check(close3(pngPixel(r.data, Math.round(100 * dpr), Math.round(2650 * dpr)), [40, 90, 200], tolFor(r.data)), 'the part below the fold is in the picture', JSON.stringify(pngPixel(r.data, Math.round(100 * dpr), Math.round(2650 * dpr))) + (hasIcc(r.data) ? ' (color profile in the PNG)' : ''));
    check(close3(pngPixel(r.data, Math.round(Math.min(view.w - 10, 700) * dpr), Math.round(40 * dpr)), [59, 58, 143], tolFor(r.data)), 'the fixed header is at the top');
    check(!close3(pngPixel(r.data, Math.round(100 * dpr), Math.round(1500 * dpr)), [59, 58, 143]), 'the fixed header is not repeated down the page');
  }
  const scroll = await tab.js('scrollY');
  check(scroll === 0, 'the page did not move', String(scroll));
  await clickText(o, 'Done').catch(() => {});
  await waitClosed();
  o.close();
}

// ---- Element (hover + click), saved as JPEG.
o = await open();
if (o) {
  await clickText(o, 'Element');
  await mouse(o, 'mouseMoved', 200, 220);
  await until(() => o.js("!!document.querySelector('.hole.element')"), 4000, 30);
  await mouse(o, 'mouseMoved', 201, 221);
  const hole = await until(() => o.js("(() => { const h = document.querySelector('.hole.element'); if (!h) return null; const r = h.getBoundingClientRect(); return {x: r.x, y: r.y, w: r.width, h: r.height}; })()"), 4000, 30);
  check(!!hole && near(hole.x, 60) && near(hole.y, 140) && near(hole.w, 300) && near(hole.h, 160), 'pointing at an element outlines it', JSON.stringify(hole));
  await mouse(o, 'mousePressed', 201, 221, 1);
  await mouse(o, 'mouseReleased', 201, 221);
  check(!!(await editing(o)), 'a click picks the element');
  const r = await save(o, 'jpeg');
  const j = r && jpegInfo(r.data);
  check(!!j && r.name.endsWith('.jpg'), 'JPEG format saves a .jpg', r?.name);
  check(!!j && near(j.width, 300 * dpr) && near(j.height, 160 * dpr), 'the element picture has its size', j && `${j.width}x${j.height}`);
  await o.js("(() => { const s = document.querySelector('select'); s.value = 'png'; s.dispatchEvent(new Event('change', { bubbles: true })); })()");
  await clickText(o, 'Done').catch(() => {});
  await waitClosed();
  o.close();
}

// ---- Toggle: the command again closes it.
o = await open();
if (o) {
  await call('commands.run', { id: 'screenshot.open' });
  check(!!(await waitClosed()), 'the command again closes the tool');
  o.close();
}

// ---------------------------------------------------------------- 50 times open / cancel
function memory() {
  try {
    if (mac) {
      const out = execFileSync('ps', ['-o', 'rss=,pid=,ppid=', '-A'], { encoding: 'utf8' });
      const rows = out.trim().split('\n').map((l) => l.trim().split(/\s+/).map(Number));
      const own = rows.find((r) => r[1] === Number(browserPid));
      const kids = rows.filter((r) => r[2] === Number(browserPid)).length;
      return { mb: own ? own[0] / 1024 : 0, processes: kids + 1 };
    }
    const ps = `$p = Get-Process -Id ${Number(browserPid)}; $k = @(Get-CimInstance Win32_Process -Filter 'ParentProcessId=${Number(browserPid)}').Count; "$($p.PrivateMemorySize64) $k"`;
    const [bytes, kids] = execFileSync('powershell', ['-NoProfile', '-Command', ps], { encoding: 'utf8' }).trim().split(/\s+/).map(Number);
    return { mb: bytes / 1048576, processes: kids + 1 };
  } catch (e) {
    info(`memory not measured: ${String(e).slice(0, 120)}`);
    return null;
  }
}
// Warm up (first-time costs: the page's code, caches), then measure.
for (let i = 0; i < 3; i++) {
  const w = await open();
  if (w) w.close();
  await call('screenshot.testClose');
  await waitClosed();
}
await sleep(1500);
const m0 = memory();
const loopStart = await st();
let loopOk = 0;
const times = [];
for (let i = 0; i < 50; i++) {
  const t0 = Date.now();
  await call('commands.run', { id: 'screenshot.open' });
  const ready = await until(async () => (await st()).ready, 8000, 20);
  times.push(Date.now() - t0);
  if (i % 2) await call('screenshot.testClose');
  else {
    const t = (await targets()).find((x) => x.url.startsWith('veyra://screenshot/'));
    const c = t && (await connect(t));
    if (c) {
      await pressEsc(c);
      c.close();
    }
  }
  if (ready && (await waitClosed())) loopOk++;
}
await sleep(3000);
let m1 = memory();
// Renderer processes of closed pages end on their own time (a busy machine: seconds).
for (let i = 0; i < 20 && m0 && m1 && m1.processes > m0.processes + 1; i++) {
  await sleep(1000);
  m1 = memory();
}
const end = await st();
times.sort((a, b) => a - b);
info(`open → ready: median ${times[25]} ms, p95 ${times[47]} ms`);
check(loopOk === 50, 'open and cancel 50 times', `${loopOk}/50`);
check(end.opened - loopStart.opened === 50 && end.closed - loopStart.closed === 50 && end.live === 0, 'every overlay window was closed', JSON.stringify({ opened: end.opened - loopStart.opened, closed: end.closed - loopStart.closed, live: end.live }));
check(end.browsersCreated === end.browsersClosed, 'every overlay browser was closed', `${end.browsersCreated}/${end.browsersClosed}`);
check(!(await targets()).some((x) => x.url.startsWith('veyra://screenshot/')), 'no overlay page left behind');
if (m0 && m1) {
  info(`browser process: ${m0.mb.toFixed(1)} MB → ${m1.mb.toFixed(1)} MB; processes ${m0.processes} → ${m1.processes}`);
  check(m1.mb - m0.mb < 40, 'browser process memory flat over 50 opens', `${(m1.mb - m0.mb).toFixed(1)} MB`);
  check(m1.processes <= m0.processes + 1, 'no processes left behind', `${m0.processes} → ${m1.processes}`);
}
info(`totals: opened ${end.opened - s0.opened}, copies ${end.copies}, window bounds corrected ${end.refitted ?? 0}`);

let bytes = 0;
for (const f of files()) bytes += statSync(join(downloadsDir, f)).size;
info(`${files().size} files saved, ${bytes} bytes`);
tab.close();
sb.close();
server.close();
console.log(failed ? `FAILED ${failed}` : 'ALL PASSED');
process.exit(failed ? 1 : 0);
