// Drives spike_mac.mm (ADR-0002 macOS spike) and prints one RESULT line per
// check. Run on the Mac with Node 22+ (global WebSocket):
//   node driver.mjs <app> <mode> [scenario]
// mode: childwin | native | reparent; scenario: features (default) | memory
// Starts the app with a fresh profile under /tmp, its own HTTP server for the
// test pages and an unpacked test extension; posted events only (the app
// posts them to its own queue).
import { spawn, execSync } from 'node:child_process';
import http from 'node:http';
import fs from 'node:fs';

const [app, mode = 'childwin', scenario = 'features'] = process.argv.slice(2);
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const results = [];
function result(name, ok, detail = '') {
  results.push({ name, ok });
  console.log(`RESULT ${mode} ${ok ? 'PASS' : 'FAIL'} ${name}${detail ? ' :: ' + detail : ''}`);
}

// ---- Test pages
const pdf = (() => {
  const objs = [
    '<< /Type /Catalog /Pages 2 0 R >>',
    '<< /Type /Pages /Kids [3 0 R] /Count 1 >>',
    '<< /Type /Page /Parent 2 0 R /MediaBox [0 0 300 200] /Contents 4 0 R /Resources << /Font << /F1 5 0 R >> >> >>',
    null,
    '<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>',
  ];
  const stream = 'BT /F1 18 Tf 40 100 Td (Spike PDF) Tj ET';
  objs[3] = `<< /Length ${stream.length} >>\nstream\n${stream}\nendstream`;
  let out = '%PDF-1.4\n';
  const offs = [];
  objs.forEach((o, i) => {
    offs.push(out.length);
    out += `${i + 1} 0 obj\n${o}\nendobj\n`;
  });
  const xref = out.length;
  out += `xref\n0 ${objs.length + 1}\n0000000000 65535 f \n`;
  for (const o of offs) out += `${String(o).padStart(10, '0')} 00000 n \n`;
  out += `trailer\n<< /Size ${objs.length + 1} /Root 1 0 R >>\nstartxref\n${xref}\n%%EOF\n`;
  return out;
})();
const pages = {
  '/input.html': `<title>INPUT</title><body style="margin:0;background:#cfe"><input id=t style="position:absolute;left:20px;top:20px;width:300px;height:40px;font-size:20px">
<a id=link href="/perm.html" target="_blank" style="position:absolute;left:20px;top:120px">popup link</a><script>addEventListener("mousemove",e=>{window.moves=(window.moves||0)+1},true);for(const ev of ["mousedown","mouseup","focus","keydown","blur"])addEventListener(ev,e=>console.log("page-ev "+ev+" "+(e.target&&e.target.id||e.target&&e.target.nodeName||"")+" "+(e.key||"")),true);</script></body>`,
  '/perm.html': `<title>PERM</title><body>perm page<script>window.ask=()=>Notification.requestPermission().then(r=>{document.title='PERM '+r;console.log('perm-result '+r)});</script></body>`,
  '/print.html': `<title>PRINT</title><body><h1>Print me</h1></body>`,
  '/plain.html': `<title>PLAIN</title><body>plain</body>`,
};
const server = http.createServer((req, res) => {
  const path = req.url.split('?')[0];
  if (path === '/doc.pdf') {
    res.writeHead(200, { 'Content-Type': 'application/pdf' });
    return res.end(pdf, 'latin1');
  }
  const body = pages[path];
  res.writeHead(body ? 200 : 404, { 'Content-Type': 'text/html' });
  res.end(body || 'nope');
});
await new Promise((r) => server.listen(0, '127.0.0.1', r));
const H = `http://127.0.0.1:${server.address().port}`;

// ---- Unpacked MV3 extension
const extDir = `/tmp/cts-ext-${process.pid}`;
fs.mkdirSync(extDir, { recursive: true });
fs.writeFileSync(`${extDir}/manifest.json`, JSON.stringify({
  manifest_version: 3, name: 'Spike Ext', version: '1.0',
  action: { default_popup: 'popup.html' },
  background: { service_worker: 'sw.js' },
}));
fs.writeFileSync(`${extDir}/popup.html`, '<title>EXTPOPUP</title><body>popup<script src="popup.js"></script></body>');
fs.writeFileSync(`${extDir}/popup.js`, "document.title='EXTPOPUP '+chrome.runtime.id;");
fs.writeFileSync(`${extDir}/sw.js`, "self.addEventListener('install',()=>{});");

// ---- Launch
const port = 9300 + Math.floor(Math.random() * 500);
const profile = `/tmp/cts-${mode}-${process.pid}`;
const logPath = `/tmp/e2e_chrometabs/spike_${mode}_${scenario}.log`;
fs.mkdirSync('/tmp/e2e_chrometabs', { recursive: true });
const urls = scenario === 'memory'
  ? Array.from({ length: 10 }, (_, i) => `${H}/plain.html?${i}`)
  : [`${H}/input.html`];
const args = [`--mode=${mode}`, `--spike-dir=${profile}`, `--remote-debugging-port=${port}`,
  '--use-mock-keychain', `--load-extension=${extDir}`, `--urls=${urls.join('|')}`,
  ...(process.env.SPIKE_ARGS ? process.env.SPIKE_ARGS.split(' ') : [])];
const logFd = fs.openSync(logPath, 'w');
const child = spawn(app, args, { stdio: ['ignore', logFd, logFd] });
console.log(`spawned pid ${child.pid} port ${port} log ${logPath}`);
let exited = null;
child.on('exit', (code, sig) => { exited = { code, sig }; });

// ---- CDP
let ws, nextId = 1;
const pending = new Map();
async function connect() {
  for (let i = 0; i < 100; i++) {
    try {
      const v = await (await fetch(`http://127.0.0.1:${port}/json/version`)).json();
      ws = new WebSocket(v.webSocketDebuggerUrl);
      await new Promise((r, j) => { ws.onopen = r; ws.onerror = j; });
      ws.onclose = () => { for (const [, r] of pending) r({ error: { message: "closed" }, result: {} }); pending.clear(); };
      ws.onmessage = (m) => {
        const d = JSON.parse(m.data);
        if (d.id && pending.has(d.id)) { pending.get(d.id)(d); pending.delete(d.id); }
      };
      return;
    } catch { await sleep(200); }
  }
  throw new Error('no CDP');
}
function send(method, params = {}, sessionId) {
  const id = nextId++;
  ws.send(JSON.stringify({ id, method, params, sessionId }));
  return new Promise((r) => pending.set(id, r));
}
async function targets() { return (await send('Target.getTargets')).result.targetInfos; }
const sessions = new Map();
async function session(targetId) {
  if (!sessions.has(targetId)) {
    const r = await send('Target.attachToTarget', { targetId, flatten: true });
    sessions.set(targetId, r.result.sessionId);
  }
  return sessions.get(targetId);
}
async function evalIn(pred, expr, awaitPromise = false, userGesture = false) {
  const t = (await targets()).find(pred);
  if (!t) return { error: 'no target' };
  const s = await session(t.targetId);
  const r = await send('Runtime.evaluate', { expression: expr, returnByValue: true, awaitPromise, userGesture }, s);
  if (r.error) return { error: r.error.message };
  if (r.result.exceptionDetails) return { error: r.result.exceptionDetails.text + ' ' + JSON.stringify(r.result.exceptionDetails.exception?.description || '') };
  return { value: r.result.result.value };
}
async function waitTarget(pred, ms = 10000) {
  const end = Date.now() + ms;
  while (Date.now() < end) {
    const t = (await targets()).find(pred);
    if (t) return t;
    await sleep(200);
  }
  return null;
}
const isSidebar = (t) => t.type === 'page' && t.title === 'SIDEBAR';
async function cmd(o) {
  const r = await evalIn(isSidebar, `window.cmd(${JSON.stringify(o)})`);
  const id = r.value;
  for (let i = 0; i < 100; i++) {
    const v = await evalIn(isSidebar, `JSON.stringify(window.__r[${id}])`);
    if (v.value !== undefined && v.value !== null && v.value !== 'undefined') return JSON.parse(v.value);
    await sleep(50);
  }
  return null;
}
async function waitFor(fn, ms = 8000) {
  const end = Date.now() + ms;
  let last;
  while (Date.now() < end) {
    last = await fn();
    if (last) return last;
    await sleep(200);
  }
  return last;
}
const byUrl = (part) => (t) => t.url.includes(part);

function tree(pid) {
  const rows = execSync('ps -axo pid=,ppid=,rss=').toString().trim().split('\n')
    .map((l) => l.trim().split(/\s+/).map(Number));
  const kids = new Set([pid]);
  let grew = true;
  while (grew) {
    grew = false;
    for (const [p, pp] of rows) if (kids.has(pp) && !kids.has(p)) { kids.add(p); grew = true; }
  }
  let rss = 0;
  for (const [p, , r] of rows) if (kids.has(p)) rss += r;
  return { procs: kids.size, rssMB: Math.round(rss / 1024) };
}

try {
  await connect();
  await waitTarget(isSidebar);
  await waitFor(async () => (await cmd({ c: 'info' }))?.tabs?.[0]?.style !== 'none' || null);

  if (scenario === 'memory') {
    await sleep(12000);
    const info = await cmd({ c: 'info' });
    const m = tree(child.pid);
    result('memory-10-tabs', true, `tabs=${info.tabs.length} styles=${[...new Set(info.tabs.map((t) => t.style))]} procs=${m.procs} rss=${m.rssMB}MB`);
  } else {
    let info = await cmd({ c: 'info' });
    const tab = info.tabs[0];
    result('tab-is-chrome-style', tab.style === 'chrome', `style=${tab.style} handle=${tab.handleClass}`);
    const activeOk = await waitFor(async () => { await cmd({ c: 'activateapp' }); await sleep(300); const i = await cmd({ c: 'info' }); return (i.appActive && i.keyWindow) || null; }, 10000);
    result('app active with a key window', !!activeOk, '');

    if (mode === 'reparent') {
      await waitTarget(byUrl('/input.html'));
      await sleep(800);
      const r = await cmd({ c: 'reparent', id: tab.id });
      result('reparent-moved', r === 'moved', JSON.stringify(r));
      await sleep(500);
      const vis = await evalIn(byUrl('/input.html'), 'document.visibilityState');
      await sleep(1500);
      result('reparent-page-visible', vis.value === 'visible', JSON.stringify(vis));
    }

    // Typing and clicks (posted NSEvents routed to the topmost own window).
    await waitTarget(byUrl('/input.html'));
    await sleep(800);
    await cmd({ c: 'clickarea', x: 150, y: 40 });
    await sleep(400);
    await cmd({ c: 'type', text: 'hello' });
    const typed = await waitFor(async () => (await evalIn(byUrl('/input.html'), 't.value')).value === 'hello' || null, 3000);
    info = await cmd({ c: 'info' });
    const tw = info.tabs[0].window;
    result('click+type into page', !!typed, `value=${(await evalIn(byUrl('/input.html'), 't.value')).value} key=${info.keyWindow} tabwin=${tw?.num} main=${info.main.num}`);
    if (mode === 'childwin') {
      result('main keeps key appearance while page has keys', info.main.keyAppearance === true, `main.keyAppearance=${info.main.keyAppearance} main.main=${info.main.main} tab.key=${tw?.key}`);
      result('tab window is child of main', tw?.parent === info.main.num, `parent=${tw?.parent} shadow=${tw?.shadow} level=${tw?.level} excludedFromMenu=${tw?.excludedFromMenu} collection=${tw?.collection}`);
      const a = info.area;
      const f = tw.frame;  // Cocoa, bottom-left
      const screenH = info.main.frame[1] + info.main.frame[3] + (info.main.frame[1] >= 0 ? 0 : 0);
      result('tab window covers tab area', f[2] === a[2] && f[3] === a[3], `area=${a} frame=${f}`);
    }

    // Sidebar gets the keys back after a click on it, then the page again.
    await cmd({ c: 'clickmain', x: 100, y: 60 });
    await sleep(400);
    await cmd({ c: 'type', text: 'side' });
    await sleep(500);
    const sv = (await evalIn(isSidebar, 'document.getElementById("q").value')).value;
    result('click+type into sidebar', sv === 'side', `sidebar=${sv}`);
    await evalIn(byUrl('/input.html'), 'window.moves=0');
    for (let i = 0; i < 5; i++) { await cmd({ c: 'hoverarea', x: 200 + i * 10, y: 200 }); await sleep(60); }
    await sleep(300);
    const mv = (await evalIn(byUrl('/input.html'), 'window.moves')).value;
    result('hover reaches page while sidebar has keys', mv > 0, `moves=${mv}`);
    await cmd({ c: 'clickarea', x: 150, y: 40 });
    await sleep(400);
    await cmd({ c: 'type', text: 'x' });
    await sleep(500);
    const pv = (await evalIn(byUrl('/input.html'), 't.value')).value;
    result('page gets keys back', pv === 'hellox', `page=${pv}`);

    // Another own window takes key status, then the main window again.
    await cmd({ c: 'otherkey' });
    await sleep(400);
    await cmd({ c: 'otherkey', close: true });
    await cmd({ c: 'activateapp' });
    await sleep(500);
    info = await cmd({ c: 'info' });
    result('after other window: state', true, `key=${info.keyWindow} main.key=${info.main.key}`);

    // Window move / resize.
    if (mode === 'childwin') {
      const before = (await cmd({ c: 'info' })).tabs[0].window.frame;
      await cmd({ c: 'move', dx: 40, dy: 30 });
      await sleep(400);
      info = await cmd({ c: 'info' });
      const after = info.tabs[0].window.frame;
      result('tab window follows a move', after[0] === before[0] + 40 && after[1] === before[1] - 30, `before=${before} after=${after}`);
      await cmd({ c: 'resize', w: 1000, h: 640 });
      await sleep(600);
      info = await cmd({ c: 'info' });
      result('tab window follows a resize', info.tabs[0].window.frame[2] === info.area[2] && info.tabs[0].window.frame[3] === info.area[3], `area=${info.area} frame=${info.tabs[0].window.frame}`);
    }

    // Permission request: Chrome's bubble (policy default) or the embedder.
    await cmd({ c: 'newtab', url: `${H}/perm.html` });
    await waitTarget(byUrl('/perm.html'));
    await sleep(800);
    info = await cmd({ c: 'info' });
    const permTab = info.tabs.find((t) => t.url.includes('perm.html'));
    await evalIn(byUrl('/perm.html'), 'ask()', false, true);
    await sleep(2000);
    info = await cmd({ c: 'info' });
    const permWin = info.tabs.find((t) => t.id === permTab.id).window;
    const bubbles = info.windows.filter((w) => w.visible && w.num !== info.main.num && (!permWin || w.num !== permWin.num) && w.cls.includes('NativeWidget'));
    const log = fs.readFileSync(logPath, 'utf8');
    result('permission prompt reaches embedder (OnShowPermissionPrompt)', /permission-prompt origin=/.test(log), '');
    result('permission bubble window shown', bubbles.length > 0, JSON.stringify(bubbles.map((b) => ({ cls: b.cls, frame: b.frame, parent: b.parent }))));

    if (mode === 'reparent') {
      await cmd({ c: 'reparent', id: permTab.id });
      await sleep(500);
      await evalIn(byUrl('/perm.html'), 'ask()', false, true);
      await sleep(2000);
      info = await cmd({ c: 'info' });
      const vis2 = info.windows.filter((w) => w.visible && w.cls.includes('NativeWidgetMacNSWindow'));
      result('reparent: bubble visible for a moved page', vis2.length > 0, JSON.stringify(info.windows.filter((w) => w.cls.includes('NativeWidgetMacNSWindow')).map((b) => ({ vis: b.visible, frame: b.frame, parent: b.parent }))));
    }
    // Print preview.
    await cmd({ c: 'newtab', url: `${H}/print.html` });
    await waitTarget(byUrl('/print.html'));
    await sleep(800);
    info = await cmd({ c: 'info' });
    const printTab = info.tabs.find((t) => t.url.includes('print.html'));
    await evalIn(byUrl('/print.html'), 'setTimeout(()=>window.print(),0)', false, true);
    const pp = await waitTarget(byUrl('chrome://print'), 8000);
    result('print preview opens', !!pp, pp ? pp.url : 'no chrome://print target');

    // PDF viewer.
    await cmd({ c: 'newtab', url: `${H}/doc.pdf` });
    const pdfv = await waitTarget(byUrl('mhjfbmdgcfjbbpaeojofohoefgiehjai'), 10000);
    result('PDF viewer (Chrome UI)', !!pdfv, pdfv ? `${pdfv.type} ${pdfv.url}` : 'no viewer frame');

    // chrome://extensions and the unpacked extension.
    await cmd({ c: 'newtab', url: 'chrome://extensions' });
    const ext = await waitTarget(byUrl('chrome://extensions'), 8000);
    await sleep(1500);
    const mgr = await evalIn(byUrl('chrome://extensions'), "!!document.querySelector('extensions-manager')");
    result('chrome://extensions loads', mgr.value === true, JSON.stringify(mgr));
    const list = await evalIn(byUrl('chrome://extensions'), 'chrome.developerPrivate.getExtensionsInfo().then(l=>l.map(e=>e.name+"|"+e.id+"|"+e.state))', true);
    const spikeExt = (list.value || []).find((s) => s.startsWith('Spike Ext|'));
    result('unpacked extension registered', !!spikeExt, JSON.stringify(list));
    if (spikeExt) {
      const id = spikeExt.split('|')[1];
      await cmd({ c: 'newtab', url: `chrome-extension://${id}/popup.html` });
      const pt = await waitFor(async () => (await targets()).find((t) => t.title.startsWith('EXTPOPUP ')) || null, 6000);
      result('extension page runs (chrome.runtime)', !!pt, pt ? pt.title : 'no title');
    }

    // Minimize / restore / full screen (main window).
    if (mode === 'childwin') {
      await cmd({ c: 'minimize' });
      await sleep(1500);
      info = await cmd({ c: 'info' });
      const act = info.tabs.find((t) => t.id === info.active);
      result('minimize hides tab window', info.main.miniaturized && !act.window.visible, `main.mini=${info.main.miniaturized} tab.visible=${act.window.visible}`);
      await cmd({ c: 'restore' });
      await sleep(1500);
      info = await cmd({ c: 'info' });
      const act2 = info.tabs.find((t) => t.id === info.active);
      result('restore shows tab window', !info.main.miniaturized && act2.window.visible && act2.window.frame[0] === info.area[0], `main.mini=${info.main.miniaturized} tab.visible=${act2.window.visible} frame=${act2.window.frame} area=${info.area}`);
      await cmd({ c: 'fullscreen' });
      await sleep(3000);
      info = await cmd({ c: 'info' });
      const act3 = info.tabs.find((t) => t.id === info.active);
      result('full screen: tab window on the space, over the area', info.main.fullscreen && act3.window.visible && act3.window.onActiveSpace && act3.window.frame[2] === info.area[2], `main.fs=${info.main.fullscreen} tab.vis=${act3.window.visible} space=${act3.window.onActiveSpace} frame=${act3.window.frame} area=${info.area}`);
      await cmd({ c: 'fullscreen' });
      await sleep(3000);
      info = await cmd({ c: 'info' });
      result('full screen left', !info.main.fullscreen, `main.fs=${info.main.fullscreen}`);
    }

    info = await cmd({ c: 'info' });
    console.log('FINAL-INFO ' + JSON.stringify(info));
  }

  // Close everything; the app must quit.
  evalIn(isSidebar, `window.cmd({c:'quit'})`).catch(() => {});
  const t0 = Date.now();
  while (!exited && Date.now() - t0 < 15000) await sleep(100);
  result('quits cleanly', !!exited && exited.code === 0, JSON.stringify(exited));
} catch (e) {
  result('driver', false, String(e && e.stack || e));
} finally {
  if (!exited) { try { process.kill(child.pid, 'SIGKILL'); } catch {} }
  server.close();
  try { ws?.close(); } catch {}
  fs.rmSync(extDir, { recursive: true, force: true });
  await sleep(500);
  fs.rmSync(profile, { recursive: true, force: true });
  const fails = results.filter((r) => !r.ok).length;
  console.log(`SUMMARY ${mode} ${scenario}: ${results.length - fails}/${results.length} pass`);
  process.exit(0);
}
