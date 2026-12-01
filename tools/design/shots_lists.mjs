// Design screenshots of the list pages with realistic content (tools/design/shots_lists.ps1 starts the browser on a
// fresh temp profile with --veyra-download-dir in that profile):
//   node shots_lists.mjs <cdp port> <out dir> <tag> [sets]
// [sets]: history, bookmarks, downloads, profiles, error, sync, aurora, private, narrow. The content is created
// through the bridge only: visits to pages of a loopback site (host names under .localhost, which Chromium resolves
// to the loopback address), bookmarks and folders, extra profiles, and downloads from the same loopback server
// (finished, risky, one still running, one paused, one cancelled, one failed). Nothing here touches the desktop.
import { mkdirSync, writeFileSync } from 'node:fs';
import { createServer } from 'node:http';

const [port, outDir, tag = 'lists', setsArg = 'history,bookmarks,downloads,profiles,error,sync,aurora,private,narrow'] = process.argv.slice(2);
const sets = new Set(setsArg.split(','));
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
mkdirSync(outDir, { recursive: true });

// ---------------------------------------------------------------------------------------------- loopback site
const SITES = {
  fernmail: ['Inbox (3) - Fernmail', '#d93025', 'M'],
  docs: ['Q4 planning notes - Docs', '#1a73e8', 'D'],
  gitforge: ['veyra/ui: tab list motion by moy - Pull Request #212', '#24292f', 'G'],
  streamtube: ['Lo-fi beats to focus to - StreamTube', '#ff0033', 'S'],
  briefing: ['Morning briefing: the stories that matter today', '#0b6e4f', 'N'],
  maps: ['Lisbon to Porto - Directions', '#34a853', 'L'],
  keywerk: ['Mechanical keyboards - Keywerk', '#f59e0b', 'K'],
  wiki: ['Aurora - Encyclopedia', '#6b7280', 'W'],
  tunely: ['Discover Weekly - Tunely', '#1db954', 'T'],
  calendar: ['Calendar - Week 49', '#ea4335', 'C'],
  longform: ['How compositors schedule frames - Longform', '#111827', 'L'],
  recipes: ['Pastéis de nata, the slow way - Recipes', '#c2410c', 'R'],
};
const FILES = {
  'Q4-planning-notes.pdf': { size: 1_840_000 },
  'Veyra-Setup-0.2.4.exe': { size: 2_600_000 },
  'lisbon-photos.zip': { size: 3_200_000 },
  'keyboard-layout.svg': { size: 48_000 },
  'dataset-2026-11.csv': { size: 64_000_000, rate: 160_000 },
  'conference-talk.mp4': { size: 90_000_000, rate: 400_000 },
  'budget-draft.xlsx': { size: 30_000_000, rate: 50_000 },
  'distro-24.10.iso': { size: 40_000_000, rate: 2_000_000, failAt: 6_000_000 },
};
const page = (title, color) => `<!doctype html><html><head><meta charset="utf-8"><title>${title}</title>
<link rel="icon" type="image/svg+xml" href="favicon.svg"><style>body{margin:0;font:16px/1.6 system-ui,sans-serif;color:#1f2330;background:#fafafa}
header{height:64px;background:${color}}main{max-width:720px;margin:48px auto;padding:0 24px}</style></head>
<body><header></header><main><h1>${title}</h1><p>A local page for Veyra's design screenshots.</p></main></body></html>`;
const icon = (color, letter) =>
  `<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 32 32"><rect width="32" height="32" rx="8" fill="${color}"/>` +
  `<text x="16" y="23" font-family="Arial,sans-serif" font-size="20" font-weight="700" text-anchor="middle" fill="#fff">${letter}</text></svg>`;
const sockets = new Set();
const server = createServer((req, res) => {
  const [, a, b] = decodeURIComponent(req.url.split('?')[0]).split('/');
  if (a === 'dl' && FILES[b]) {
    const f = FILES[b];
    // Chromium resumes an interrupted download with a Range request: refuse it, so the failed one stays failed.
    if (req.headers.range || f.failed) return res.writeHead(404).end('gone');
    if (f.failAt) f.failed = true;
    res.writeHead(200, { 'content-type': 'application/octet-stream', 'content-length': f.size, 'content-disposition': `attachment; filename="${b}"` });
    const chunk = Buffer.alloc(64 * 1024, 7);
    let sent = 0;
    const tick = () => {
      if (res.destroyed) return;
      if (f.failAt && sent >= f.failAt) return req.socket.destroy();
      if (sent >= f.size) return res.end();
      const n = Math.min(chunk.length, f.size - sent);
      sent += n;
      res.write(chunk.subarray(0, n));
      setTimeout(tick, f.rate ? (n / f.rate) * 1000 : 0);
    };
    tick();
  } else if (SITES[a] && b === 'favicon.svg') {
    res.writeHead(200, { 'content-type': 'image/svg+xml' }).end(icon(SITES[a][1], SITES[a][2]));
  } else if (SITES[a]) {
    res.writeHead(200, { 'content-type': 'text/html; charset=utf-8' }).end(page(SITES[a][0], SITES[a][1]));
  } else {
    res.writeHead(404).end('not found');
  }
});
server.on('connection', (s) => (sockets.add(s), s.on('close', () => sockets.delete(s))));
await new Promise((r) => server.listen(0, '127.0.0.1', r));
const sitePort = server.address().port;
const siteUrl = (name) => `http://${name}.localhost:${sitePort}/${name}/`;
const fileUrl = (name) => `http://files.localhost:${sitePort}/dl/${encodeURIComponent(name)}`;

// ---------------------------------------------------------------------------------------------- CDP
const targets = async () => (await fetch(`http://127.0.0.1:${port}/json/list`)).json();
class Page {
  static async open(find, ms = 15000) {
    for (let waited = 0; waited < ms; waited += 200) {
      try {
        const t = (await targets()).filter((x) => x.type === 'page').find(find);
        if (t) return await new Page(t).connect();
      } catch {
        /* Not up yet. */
      }
      await sleep(200);
    }
    throw new Error('target not found');
  }
  constructor(target) {
    this.target = target;
    this.seq = 0;
    this.pending = new Map();
  }
  async connect() {
    this.ws = new WebSocket(this.target.webSocketDebuggerUrl);
    await new Promise((res, rej) => ((this.ws.onopen = res), (this.ws.onerror = rej)));
    this.ws.onmessage = (m) => {
      const msg = JSON.parse(m.data);
      const p = msg.id && this.pending.get(msg.id);
      if (!p) return;
      this.pending.delete(msg.id);
      msg.error ? p.rej(new Error(JSON.stringify(msg.error))) : p.res(msg.result);
    };
    return this;
  }
  send(method, params = {}) {
    return new Promise((res, rej) => {
      const id = ++this.seq;
      this.pending.set(id, { res, rej });
      this.ws.send(JSON.stringify({ id, method, params }));
    });
  }
  async js(expression) {
    const r = await this.send('Runtime.evaluate', { expression, awaitPromise: true, returnByValue: true });
    if (r.exceptionDetails) throw new Error(JSON.stringify(r.exceptionDetails).slice(0, 400));
    return r.result.value;
  }
  async until(expr, ms = 8000) {
    for (let waited = 0; waited < ms; waited += 100) {
      try {
        if (await this.js(expr)) return true;
      } catch {
        /* Reloading. */
      }
      await sleep(100);
    }
    return false;
  }
  bridge(cmd, args = {}) {
    return this.js(`new Promise((res) => window.cefQuery({ request: JSON.stringify({ v: 1, cmd: ${JSON.stringify(cmd)}, args: ${JSON.stringify(args)} }),
      persistent: false, onSuccess: (r) => { try { res(JSON.parse(r)); } catch { res(r || true); } }, onFailure: (c, m) => res(c + ' ' + m) }))`);
  }
  async shot(name, clip) {
    try {
      const r = await this.send('Page.captureScreenshot', { format: 'png', ...(clip ? { clip } : {}) });
      writeFileSync(`${outDir}/${tag}-${name}.png`, Buffer.from(r.data, 'base64'));
      console.log(`shot  ${tag}-${name}.png`);
    } catch (e) {
      console.log(`FAIL  ${name}: ${String(e).slice(0, 200)}`);
    }
  }
  rect(selector) {
    return this.js(`(() => { const e = document.querySelector(${JSON.stringify(selector)}); if (!e) return null;
      e.scrollIntoView({ block: 'nearest' }); const r = e.getBoundingClientRect(); return { x: r.left, y: r.top, width: r.width, height: r.height }; })()`);
  }
  async move(x, y) {
    await this.send('Input.dispatchMouseEvent', { type: 'mouseMoved', x, y });
  }
  async hover(selector) {
    const r = await this.rect(selector);
    if (r) await this.move(r.x + r.width / 2, r.y + r.height / 2);
    await sleep(300);
    return r;
  }
  async click(selector) {
    const r = await this.rect(selector);
    if (!r) return false;
    const at = { x: r.x + r.width / 2, y: r.y + r.height / 2, button: 'left', clickCount: 1 };
    await this.send('Input.dispatchMouseEvent', { type: 'mouseMoved', ...at });
    await this.send('Input.dispatchMouseEvent', { type: 'mousePressed', ...at });
    await this.send('Input.dispatchMouseEvent', { type: 'mouseReleased', ...at });
    await sleep(450);
    return true;
  }
  key(key, code = key, vk = 0) {
    return this.send('Input.dispatchKeyEvent', { type: 'keyDown', key, code, windowsVirtualKeyCode: vk }).then(() =>
      this.send('Input.dispatchKeyEvent', { type: 'keyUp', key, code, windowsVirtualKeyCode: vk }),
    );
  }
  close() {
    this.ws.close();
  }
}

const sidebar = await Page.open((t) => t.url.startsWith('veyra://ui/'));
await sidebar.until(`!!document.querySelector('.tabs')`);
const tabIds = () => sidebar.js(`[...document.querySelectorAll('[data-key^="t"]')].map((e) => Number(e.dataset.key.slice(1)))`);
const setPref = async (key, value) => {
  await sidebar.bridge('settings.set', { key, value });
  await sleep(700);
};
const setTheme = (theme) => setPref('appearance.theme', theme);
let last = null;
/** Opens |url| in a new tab (closing the previous page tab opened here) and returns its page once loaded. */
async function openTab(url, match = url, side = sidebar) {
  if (last) {
    last.close();
    const ids = await tabIds();
    if (ids.length > 1) await sidebar.bridge('tabs.close', { id: ids.at(-1) });
    last = null;
  }
  const before = new Set((await targets()).map((t) => t.id));
  await side.bridge('tabs.new', { url });
  const p = await Page.open((t) => !before.has(t.id) && t.url.startsWith(match));
  await p.until(`document.readyState === 'complete'`);
  await sleep(900);
  last = p;
  return p;
}
const away = (p) => p.move(2, 2).then(() => sleep(250));

// ---------------------------------------------------------------------------------------------- content
for (const name of Object.keys(SITES)) {
  await sidebar.bridge('tabs.new', { url: siteUrl(name), background: true });
  await sleep(350);
}
await sleep(2500);
for (const id of (await tabIds()).slice(1)) await sidebar.bridge('tabs.close', { id });

if (sets.has('bookmarks')) {
  const bm = await openTab('veyra://bookmarks/');
  const add = (args) => bm.bridge('bookmarks.add', args);
  const work = (await add({ type: 'folder', parentId: 2, title: 'Work' })).id;
  const reading = (await add({ type: 'folder', parentId: 2, title: 'Reading list' })).id;
  await add({ type: 'folder', parentId: work, title: 'Design references' });
  await add({ type: 'folder', parentId: 1, title: 'Daily' });
  for (const [t, n] of [
    ['Fernmail', 'fernmail'],
    ['Calendar', 'calendar'],
    ['Docs: Q4 planning notes', 'docs'],
    ['Pull Request #212: tab list motion', 'gitforge'],
    ['Lisbon to Porto', 'maps'],
    ['Keywerk keyboards', 'keywerk'],
    ['Discover Weekly', 'tunely'],
  ])
    await add({ parentId: 2, title: t, url: siteUrl(n) });
  await add({ parentId: reading, title: 'How compositors schedule frames', url: siteUrl('longform') });
  await add({ parentId: reading, title: 'Aurora - Encyclopedia', url: siteUrl('wiki') });
  await add({ parentId: work, title: 'Morning briefing', url: siteUrl('briefing') });
}

if (sets.has('profiles')) {
  const pr = await openTab('veyra://profiles/');
  await pr.bridge('profiles.create', { name: 'Work', color: 'teal' });
  await pr.bridge('profiles.create', { name: 'Personal', color: 'orange', avatar: '🌿' });
}

if (sets.has('downloads')) {
  for (const name of Object.keys(FILES)) {
    await sidebar.bridge('tabs.new', { url: fileUrl(name), background: true });
    await sleep(500);
  }
  await sleep(4000);
  const list = (await sidebar.bridge('downloads.list', {})).items ?? [];
  const byName = (n) => list.find((d) => d.fileName === n);
  if (byName('conference-talk.mp4')) await sidebar.bridge('downloads.pause', { id: byName('conference-talk.mp4').id });
  if (byName('budget-draft.xlsx')) await sidebar.bridge('downloads.cancel', { id: byName('budget-draft.xlsx').id });
  for (const id of (await tabIds()).slice(1)) await sidebar.bridge('tabs.close', { id });
  console.log(`downloads: ${list.map((d) => `${d.fileName}=${d.state}`).join(', ')}`);
}

// ---------------------------------------------------------------------------------------------- captures
async function historyShots(theme, finish) {
  const p = await openTab('veyra://history/');
  await p.until(`!!document.querySelector('.row')`);
  await p.js('document.activeElement.blur()');
  await away(p);
  await p.shot(`history-${finish}-${theme}`);
  if (finish !== 'matte') return;
  await p.hover('.days .row:nth-child(3)');
  await p.shot(`history-${theme}-hover`);
  await p.click('.days .row:nth-child(3) [aria-haspopup]');
  await sleep(300);
  await p.shot(`history-${theme}-menu`);
  await p.key('Escape', 'Escape', 27);
  await p.click('header .button');
  await sleep(500);
  await p.shot(`history-${theme}-dialog`);
  await p.key('Escape', 'Escape', 27);
  await sleep(300);
  await p.js(`document.querySelector('header input').value = 'zzzz'; document.querySelector('header input').dispatchEvent(new Event('input', { bubbles: true }))`);
  await sleep(700);
  await p.js('document.activeElement.blur()');
  await p.shot(`history-${theme}-empty`);
}
async function downloadsShots(theme, finish) {
  const p = await openTab('veyra://downloads/');
  await p.until(`!!document.querySelector('.row')`);
  await p.js('document.activeElement.blur()');
  await away(p);
  await p.shot(`downloads-${finish}-${theme}`);
  if (finish !== 'matte') return;
  await p.hover('.row:not(.active)');
  await p.shot(`downloads-${theme}-hover`);
}
async function bookmarksShots(theme, finish) {
  const p = await openTab('veyra://bookmarks/#2');
  await p.until(`!!document.querySelector('[role=option]')`);
  await p.click('[role=option]:nth-child(5)');
  await away(p);
  await p.shot(`bookmarks-${finish}-${theme}`);
  if (finish !== 'matte') return;
  await p.hover('[role=option]:nth-child(7)');
  await p.shot(`bookmarks-${theme}-hover`);
  await p.click('[role=option]:nth-child(5)');
  await p.key('F2', 'F2', 113);
  await sleep(600);
  await p.shot(`bookmarks-${theme}-dialog`);
  await p.key('Escape', 'Escape', 27);
  await sleep(300);
  await p.click('.deleted-link');
  await sleep(500);
  await away(p);
  await p.shot(`bookmarks-${theme}-empty`);
}
async function profilesShots(theme, finish) {
  const p = await openTab('veyra://profiles/');
  await p.until(`!!document.querySelector('.card')`);
  await p.js('document.activeElement.blur()');
  await away(p);
  await p.shot(`profiles-${finish}-${theme}`);
  if (finish !== 'matte') return;
  await p.hover('.grid [role=listitem]:nth-child(2) .card');
  await sleep(200);
  await p.shot(`profiles-${theme}-hover`);
}
async function errorShots(theme, finish) {
  const p = await openTab('http://veyra-design-shots.invalid/', 'veyra://error');
  await p.js('document.activeElement.blur()');
  await p.shot(`error-${finish}-${theme}`);
  if (finish !== 'matte') return;
  await p.js(`document.querySelector('details').open = true`);
  await sleep(300);
  await p.shot(`error-${theme}-details`);
}
async function syncShots(theme, finish) {
  const p = await openTab('veyra://sync-internals/');
  await sleep(800);
  await p.shot(`sync-${finish}-${theme}`);
}
const ALL = { history: historyShots, downloads: downloadsShots, bookmarks: bookmarksShots, profiles: profilesShots, error: errorShots, sync: syncShots };

const finishes = sets.has('aurora') ? ['matte', 'aurora'] : ['matte'];
for (const finish of finishes) {
  if (finish === 'aurora') {
    await setPref('appearance.finish', 'aurora');
    await setPref('appearance.aurora.glass', 100);
  }
  for (const theme of ['light', 'dark']) {
    await setTheme(theme);
    for (const [name, fn] of Object.entries(ALL)) {
      if (!sets.has(name)) continue;
      try {
        await fn(theme, finish);
      } catch (e) {
        console.log(`FAIL  ${name} ${finish} ${theme}: ${String(e).slice(0, 200)}`);
      }
    }
  }
}
if (sets.has('aurora')) await setPref('appearance.finish', 'matte');

if (sets.has('narrow')) {
  await setTheme('light');
  for (const name of ['history', 'downloads', 'bookmarks']) {
    try {
      const p = await openTab(`veyra://${name}/${name === 'bookmarks' ? '#2' : ''}`);
      await p.send('Emulation.setDeviceMetricsOverride', { width: 420, height: 860, deviceScaleFactor: 1, mobile: false });
      await sleep(600);
      await p.js('document.activeElement.blur()');
      await p.shot(`${name}-narrow`);
      await p.send('Emulation.clearDeviceMetricsOverride');
    } catch (e) {
      console.log(`FAIL  narrow ${name}: ${String(e).slice(0, 200)}`);
    }
  }
}

if (sets.has('private')) {
  for (const theme of ['dark', 'light']) {
    await setTheme(theme);
    const before = new Set((await targets()).map((t) => t.id));
    await sidebar.bridge('window.newPrivate', {});
    await sleep(2500);
    try {
      const side = await Page.open((t) => !before.has(t.id) && t.url.startsWith('veyra://ui/'));
      await side.until(`!!document.querySelector('.tabs')`);
      for (const name of ['history', 'downloads', 'bookmarks']) {
        const b2 = new Set((await targets()).map((t) => t.id));
        await side.bridge('tabs.new', { url: `veyra://${name}/` });
        const p = await Page.open((t) => !b2.has(t.id) && t.url.startsWith(`veyra://${name}`));
        await p.until(`document.readyState === 'complete'`);
        await sleep(1200);
        await p.js('document.activeElement.blur()');
        await p.shot(`private-${name}-${theme}`);
        p.close();
      }
      await side.bridge('window.close', {});
      side.close();
      await sleep(800);
    } catch (e) {
      console.log(`FAIL  private: ${String(e).slice(0, 200)}`);
    }
  }
}

last?.close();
sidebar.close();
for (const s of sockets) s.destroy();
server.close();
console.log('done');
process.exit(0);
