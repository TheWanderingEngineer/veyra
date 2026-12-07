// New tab widgets phase of tests/newtab/widgets_e2e.ps1 and widgets_e2e_mac.sh (NTP-004 reading list widget, MEM-008
// usage meters). One Veyra instance on a fresh profile showing veyra://newtab/, driven over its test-only CDP port
// through the pages' own bridge and DOM events (no desktop input); a loopback HTTP server stands in for web pages (nothing is downloaded to disk).
//   node widgets_cdp.mjs <port> <shotsDir|"">
// Checks: the reading list widget is hidden while the list is empty, shows the newest unread items (title, site,
// reading time, progress) and "Show all (n)", follows read state, "Show all" opens the sidebar sheet, a click opens
// the item; the Customize switches turn the widgets on and off at once; the meters show live values, network bytes
// of a page load and an upload are counted; the meters' own CPU cost is measured (METERS_CPU line).
// Prints "PASS|FAIL <what>" lines and exits 1 on any failure.
import { createServer } from 'node:http';
import { mkdirSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';

const [port, shotsDir] = process.argv.slice(2);
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
let failed = 0;
const check = (ok, what, detail = '') => {
  console.log(`${ok ? 'PASS' : 'FAIL'}  ${what}${!ok && detail ? ` (${detail})` : ''}`);
  if (!ok) failed++;
  return ok;
};
if (shotsDir) mkdirSync(shotsDir, { recursive: true });

// ---------------------------------------------------------------------------------------------------- web pages
const BIG = 24 * 1024 * 1024;
const server = createServer((req, res) => {
  if (req.url.startsWith('/article/')) {
    const n = req.url.split('/')[2];
    const p = '<p>' + 'Calm words about cats, coffee and books. '.repeat(30) + '</p>';
    res.writeHead(200, { 'content-type': 'text/html; charset=utf-8' });
    res.end(`<!doctype html><html lang="en"><head><title>Widget item ${n}</title></head><body><article><h1>Widget item ${n}</h1>${p.repeat(12)}</article></body></html>`);
  } else if (req.url === '/big') {
    res.writeHead(200, { 'content-type': 'application/octet-stream', 'content-length': BIG });
    const chunk = Buffer.alloc(1024 * 1024, 7);
    let sent = 0;
    const pump = () => {
      while (sent < BIG) {
        sent += chunk.length;
        if (!res.write(chunk)) return res.once('drain', pump);
      }
      res.end();
    };
    pump();
  } else if (req.url === '/upload') {
    let n = 0;
    req.on('data', (d) => (n += d.length));
    req.on('end', () => {
      res.writeHead(200, { 'content-type': 'text/plain', 'access-control-allow-origin': '*' });
      res.end(String(n));
    });
  } else {
    res.writeHead(200, { 'content-type': 'text/html' });
    res.end('<!doctype html><title>blank</title><p>blank</p>');
  }
});
await new Promise((r) => server.listen(0, '127.0.0.1', r));
const base = `http://127.0.0.1:${server.address().port}`;

// ---------------------------------------------------------------------------------------------------- CDP
async function connect(wsUrl, name) {
  const ws = new WebSocket(wsUrl);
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
    if (r.exceptionDetails) throw new Error(`${name}: ${JSON.stringify(r.exceptionDetails).slice(0, 300)}`);
    return r.result.value;
  };
  const call = (cmd, args = {}) =>
    js(`new Promise((res) => window.cefQuery({ request: JSON.stringify({ v: 1, cmd: ${JSON.stringify(cmd)}, args: ${JSON.stringify(args)} }),
      persistent: false, onSuccess: (r) => res(JSON.parse(r)), onFailure: (c, m) => res({ error: c, message: m }) }))`);
  const until = async (fn, ms = 15000, step = 250) => {
    for (let waited = 0; waited < ms; waited += step) {
      try {
        if (await fn()) return true;
      } catch {
        /* Navigating. */
      }
      await sleep(step);
    }
    return false;
  };
  const shot = async (file) => {
    if (!shotsDir) return;
    await sleep(400);
    const r = await send('Page.captureScreenshot', { format: 'png' });
    writeFileSync(join(shotsDir, file), Buffer.from(r.data, 'base64'));
    console.log(`      screenshot ${file}`);
  };
  return { send, js, call, until, shot, close: () => ws.close() };
}
const list = async () => (await fetch(`http://127.0.0.1:${port}/json/list`)).json();
async function target(name, pick) {
  let t;
  for (let i = 0; i < 150 && !t; i++) {
    try {
      t = (await list()).find((x) => x.type === 'page' && pick(x.url));
    } catch {
      /* Not up yet. */
    }
    if (!t) await sleep(300);
  }
  if (!t) throw new Error(`${name}: no matching page`);
  return connect(t.webSocketDebuggerUrl, name);
}
const ntp = await target('new tab', (u) => u.startsWith('veyra://newtab'));
const side = await target('sidebar', (u) => u.startsWith('veyra://ui'));
const browser = await connect((await (await fetch(`http://127.0.0.1:${port}/json/version`)).json()).webSocketDebuggerUrl, 'browser');

check(await ntp.until(() => ntp.js(`!!document.querySelector('main.page.ready')`), 20000), 'the new tab page is ready');
const cfg = await ntp.call('newtab.getConfig');
check(cfg.widgets?.readingList === true && cfg.widgets?.meters === false, 'defaults: reading list on, meters off', JSON.stringify(cfg.widgets));

// ---------------------------------------------------------------------------------------------------- reading list
await sleep(1500);
check(!(await ntp.js(`!!document.querySelector('[data-widget=readinglist]')`)), 'reading list widget hidden while the list is empty');
const ids = [];
for (let i = 1; i <= 5; i++) {
  const r = await side.call('readinglist.add', { url: `${base}/article/${i}`, title: `Widget item ${i}` });
  ids.push(r.id);
  await sleep(30);
}
check(ids.every((id) => /^[0-9a-f]{32}$/.test(id ?? '')), 'five pages saved', JSON.stringify(ids));
await side.call('readinglist.setProgress', { id: ids[4], permille: 400 });
const rows = () =>
  ntp.js(`[...document.querySelectorAll('[data-widget=readinglist] li')].map((li) => li.querySelector('.title').textContent + '|' + li.querySelector('.meta').textContent + '|' + (li.querySelector('progress')?.value ?? ''))`);
const allText = () => ntp.js(`document.querySelector('[data-widget=readinglist] .all')?.textContent.trim()`);
// The widget reloads when the page takes the focus (back from the sidebar) or becomes visible.
await ntp.js(`window.dispatchEvent(new Event('focus'))`);
let r = [];
check(await ntp.until(async () => (r = await rows()).length === 4), 'the widget shows the four newest unread items', JSON.stringify(r));
check(r[0]?.startsWith('Widget item 5|127.0.0.1') && r[3]?.startsWith('Widget item 2|'), 'newest first, with the site', JSON.stringify(r));
check(r[0]?.endsWith('|400') && r[0]?.includes('40% read'), 'reading progress shown (bar and text)', r[0]);
check((await allText()) === 'Show all (5)', '"Show all (5)"', await allText());
await ntp.shot('ntp-readinglist.png');
await side.call('readinglist.setRead', { id: ids[4], read: true });
await sleep(1100);
await ntp.js(`window.dispatchEvent(new Event('focus'))`);
check(await ntp.until(async () => (r = await rows())[0]?.startsWith('Widget item 4|') && r.length === 4 && (await allText()) === 'Show all'), 'a read item leaves the widget', JSON.stringify(r));

// "Show all": the sidebar's sheet opens.
await ntp.js(`document.querySelector('[data-widget=readinglist] .all').click()`);
check(await side.until(() => side.js(`!!document.querySelector('.sheet')`), 8000), '"Show all" opens the reading list sheet in the sidebar');
await ntp.js(`document.querySelector('[data-widget=readinglist] .all').click()`);
await sleep(500);
check(await side.js(`!!document.querySelector('.sheet')`), '"Show all" again keeps the sheet open');
await side.js(`document.querySelector('.sheet .icon-btn[aria-label=Close]')?.click()`);

// ---------------------------------------------------------------------------------------------------- Customize
const flip = (label) =>
  ntp.js(`(() => { const l = [...document.querySelectorAll('dialog label.check')].find((x) => x.querySelector('span')?.textContent === ${JSON.stringify(label)}); if (!l) return false; l.querySelector('input').click(); return true; })()`);
await ntp.js(`document.querySelector('button.customize').click()`);
check(await ntp.until(() => ntp.js(`[...document.querySelectorAll('dialog label.check span')].some((s) => s.textContent === 'Usage meters')`), 8000), 'Customize lists "Reading list" and "Usage meters"');
check(await flip('Reading list'), 'Customize: reading list switched off');
check(await ntp.until(() => ntp.js(`!document.querySelector('[data-widget=readinglist]')`), 3000), 'the reading list widget goes at once');
await flip('Reading list');
check(await ntp.until(() => ntp.js(`!!document.querySelector('[data-widget=readinglist]')`), 5000), 'and comes back when switched on');
await ntp.js(`document.querySelector('dialog .icon[aria-label=Close]').click()`);
await sleep(800);

// ---------------------------------------------------------------------------------------------------- meters: CPU cost
const cpuTotal = async () => {
  const info = await browser.send('SystemInfo.getProcessInfo');
  return info.processInfo.reduce((n, p) => n + (p.cpuTime ?? 0), 0);
};
const MEASURE = 20;
let t0 = await cpuTotal();
await sleep(MEASURE * 1000);
const idleCpu = ((await cpuTotal()) - t0) / MEASURE;
await ntp.js(`document.querySelector('button.customize').click()`);
await ntp.until(() => ntp.js(`!!document.querySelector('dialog label.check')`), 5000);
check(await flip('Usage meters'), 'Customize: usage meters switched on');
await ntp.js(`document.querySelector('dialog .icon[aria-label=Close]').click()`);
check(await ntp.until(() => ntp.js(`!!document.querySelector('[data-widget=meters]')`), 5000), 'the meters widget appears');
const meter = (id) => ntp.js(`document.querySelector('[data-widget=meters] [data-meter=${id}] .value')?.textContent`);
let vals = {};
check(
  await ntp.until(async () => {
    vals = { cpu: await meter('cpu'), mem: await meter('mem'), down: await meter('down'), up: await meter('up') };
    return /^\d+(\.\d)?%$/.test(vals.cpu) && /^\d+(\.\d+)? (MB|GB)of [\d.]+ GB$/.test(vals.mem) && /KB\/s|MB\/s/.test(vals.down);
  }, 8000),
  'live values: CPU %, memory (with the machine total), network',
  JSON.stringify(vals),
);
check(await ntp.until(() => ntp.js(`document.querySelectorAll('[data-widget=meters] polyline').length >= 3`), 5000), 'sparklines drawn');
const first = await ntp.call('meters.sample');
check(first.mem > 50e6 && first.totalMem > first.mem && first.cores >= 1 && first.processes >= 3, 'meters.sample: memory of several processes, machine totals', JSON.stringify(first));
await ntp.shot('ntp-meters.png');
t0 = await cpuTotal();
await sleep(MEASURE * 1000);
const metersCpu = ((await cpuTotal()) - t0) / MEASURE;
console.log(`METERS_CPU idle ${(idleCpu * 100).toFixed(2)}% of one core, with meters ${(metersCpu * 100).toFixed(2)}%, cost ${((metersCpu - idleCpu) * 100).toFixed(2)}%`);

// ---------------------------------------------------------------------------------------------------- meters: network
await side.call('tabs.new', { url: `${base}/blank` });
const page = await target('web page', (u) => u.startsWith(`${base}/`));
await page.until(() => page.js(`document.title === 'blank'`), 8000);
const rate = async (key, run) => {
  await ntp.call('meters.sample');
  await sleep(600);
  const job = page.js(run);
  let max = 0;
  for (let i = 0; i < 10 && max <= 0; i++) {
    await sleep(450);
    const s = await ntp.call('meters.sample');
    if (s.hasRates) max = Math.max(max, s[key]);
  }
  await job;
  return max;
};
const maxDown = await rate('down', `fetch('/big').then((r) => r.arrayBuffer()).then((b) => b.byteLength)`);
check(maxDown > 1e6, 'a 24 MB fetch shows as download rate', `max ${Math.round(maxDown)} B/s`);
const maxUp = await rate('up', `fetch('/upload', { method: 'POST', body: new Uint8Array(6 * 1024 * 1024) }).then((r) => r.text())`);
check(maxUp > 1e6, 'a 6 MB upload shows as upload rate', `max ${Math.round(maxUp)} B/s`);
page.close();


// ---------------------------------------------------------------------------------------------------- open an item
await ntp.js(`document.querySelector('[data-widget=readinglist] a.open').click()`);
let urls = [];
check(
  await ntp.until(async () => (urls = (await list()).map((t) => t.url)).some((u) => u.startsWith(`${base}/article/4`) || u.startsWith('veyra://reader')), 10000),
  'a click opens the item in the tab',
  JSON.stringify(urls),
);

server.close();
process.exit(failed ? 1 : 0);
