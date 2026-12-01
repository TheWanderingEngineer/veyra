// Design screenshots of every overlay that opens over the sidebar (menus, popovers, dropdowns, toasts, inline editors)
// from a Veyra test build over its test-only CDP port (tools/design/shots_overlays.ps1 starts the browser on a fresh
// temp profile with --veyra-download-dir inside it):
//   node shots_overlays.mjs <cdp port> <out dir> <tag> [themes] [widths] [sets]
// [themes] light,dark; [widths] e.g. 264 or 200,264,320; [sets] a comma list of menus, footer, nav, omnibox, toast,
// editors, synced, private (default: all). Every overlay is captured whole (the sidebar) and as a 2x clip around it,
// some with a hovered item. Content comes from a loopback server started here (pages, favicons, downloads); sync
// and YouTube sources are mocked inside the sidebar page (a cefQuery wrapper installed before its scripts run):
// nothing is fetched from the network and nothing plays (null sinks + --mute-audio). The desktop is never touched.
import { createServer } from 'node:http';
import { mkdirSync, writeFileSync } from 'node:fs';

const [port, outDir, tag = 'ov', themesArg = 'light,dark', widthsArg = '264', setsArg = 'menus,footer,nav,omnibox,toast,editors,synced,private'] =
  process.argv.slice(2);
const themes = themesArg.split(',');
const widths = widthsArg.split(',').map(Number);
const sets = new Set(setsArg.split(','));
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
mkdirSync(outDir, { recursive: true });

// ---------------------------------------------------------------------------------------------- loopback site
const SITES = {
  mail: ['Inbox (3) - Fernmail', '#d93025', 'M'],
  docs: ['Q4 planning notes - Docs', '#1a73e8', 'D'],
  code: ['veyra/ui: tab list motion by moy - Pull Request #212', '#24292f', 'G'],
  video: ['Lo-fi beats to focus to - StreamTube', '#ff0033', 'S'],
  news: ['Morning briefing: the stories that matter today', '#0b6e4f', 'N'],
  maps: ['Lisbon to Porto - Directions', '#34a853', 'L'],
  shop: ['Mechanical keyboards - Keywerk', '#f59e0b', 'K'],
  wiki: ['Aurora - Encyclopedia', '#6b7280', 'W'],
  music: ['Discover Weekly - Tunely', '#1db954', 'T'],
  cal: ['Calendar - Week 49', '#ea4335', 'C'],
  read: ['How compositors schedule frames - Longform', '#111827', 'L'],
};
const FILES = {
  'Q4-planning-notes.pdf': { size: 1_840_000 },
  'lisbon-photos.zip': { size: 3_200_000 },
  'dataset-2026-11.csv': { size: 90_000_000, rate: 150_000 },
};
const icon = (color, letter) =>
  `<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 32 32"><rect width="32" height="32" rx="8" fill="${color}"/>` +
  `<text x="16" y="23" font-family="Arial,sans-serif" font-size="20" font-weight="700" text-anchor="middle" fill="#fff">${letter}</text></svg>`;
const page = (title, color) => `<!doctype html><html><head><meta charset="utf-8"><title>${title}</title>
<link rel="icon" type="image/svg+xml" href="favicon.svg"><style>body{margin:0;font:16px/1.6 system-ui,sans-serif;color:#1f2330;background:#fafafa}
header{height:64px;background:${color}}main{max-width:720px;margin:48px auto;padding:0 24px}</style></head>
<body><header></header><main><h1>${title}</h1><p>A local page for Veyra's design screenshots.</p>
<form><input name="user" autocomplete="username"><input type="password" name="pw"></form></main></body></html>`;
const server = createServer((req, res) => {
  const [, a, b] = decodeURIComponent(req.url.split('?')[0]).split('/');
  if (a === 'dl' && FILES[b]) {
    const f = FILES[b];
    if (req.headers.range) return res.writeHead(404).end('gone');
    res.writeHead(200, { 'content-type': 'application/octet-stream', 'content-length': f.size, 'content-disposition': `attachment; filename="${b}"` });
    const chunk = Buffer.alloc(64 * 1024, 7);
    let sent = 0;
    const tick = () => {
      if (res.destroyed) return;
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
    res.writeHead(200, { 'content-type': 'text/html; charset=utf-8', 'cache-control': 'no-store' }).end(page(SITES[a][0], SITES[a][1]));
  } else {
    res.writeHead(404).end('not found');
  }
});
const sockets = new Set();
server.on('connection', (s) => (sockets.add(s), s.on('close', () => sockets.delete(s))));
await new Promise((r) => server.listen(0, '127.0.0.1', r));
const sitePort = server.address().port;
const siteUrl = (name) => `http://${name}.localhost:${sitePort}/${name}/`;
const fileUrl = (name) => `http://files.localhost:${sitePort}/dl/${encodeURIComponent(name)}`;

// ---------------------------------------------------------------------------------------------- mocks in the page
// A tiny JPEG-free poster: a gradient PNG would need an encoder, so the posters are SVG rendered by the page into
// data:image/png through a canvas (the parser accepts png data: URLs only).
const MOCK = String.raw`(() => {
  const NOW = Date.now(), MIN = 60000;
  const tab = (url, title, more = {}) => ({ url, title, pinned: false, group: '', active: false, ...more });
  const devices = [
    { id: 'mac-AbC123_x', name: 'MacBook Air', platform: 'macos-arm64', updated: NOW - 3 * MIN, lastSeen: NOW - MIN, stale: false, removed: false,
      windows: [{ tabs: [
        tab('https://mail.example.com/inbox', 'Inbox (3) - Mail', { pinned: true }),
        tab('https://developer.mozilla.org/en-US/docs/Web/CSS/container-type', 'container-type - CSS | MDN', { group: 'r1' }),
        tab('https://en.wikipedia.org/wiki/Chromium_(web_browser)', 'Chromium (web browser) - Wikipedia', { group: 'r1', active: true }),
        tab('https://news.ycombinator.com/', 'Hacker News'),
        tab('https://www.example.org/recipes/pasteis', 'Pasteis de nata, the slow way - Recipes'),
      ], groups: [{ id: 'r1', title: 'Research', color: 'blue', collapsed: false }] }] },
    { id: 'phone-Zz9', name: 'Pixel 9', platform: 'android', updated: NOW - 40 * MIN, lastSeen: NOW - 30 * MIN, stale: false, removed: false,
      windows: [{ tabs: [tab('https://maps.example.com/lisbon', 'Lisbon to Porto - Maps', { active: true }), tab('https://shop.example.com/kb', 'Mechanical keyboards - Keywerk')], groups: [] }] },
    { id: 'old-laptop', name: 'ThinkPad', platform: 'windows-x64', updated: NOW - 9 * 86400000, lastSeen: NOW - 9 * 86400000, stale: true, removed: false,
      windows: [{ tabs: [tab('https://example.com/a', 'An old tab')], groups: [] }] },
  ];
  const poster = (a, b) => { const c = document.createElement('canvas'); c.width = 96; c.height = 54; const g = c.getContext('2d');
    const gr = g.createLinearGradient(0, 0, 96, 54); gr.addColorStop(0, a); gr.addColorStop(1, b); g.fillStyle = gr; g.fillRect(0, 0, 96, 54); return c.toDataURL('image/png'); };
  const yt = () => [
    { id: 1, videoId: 'aaaaaaaaaaa', name: 'Rain on a tin roof', title: 'Rain on a tin roof, 10 hours', duration: 36000, thumb: poster('#2b4a6f', '#89a8c8'), url: 'https://www.youtube.com/watch?v=aaaaaaaaaaa', options: {} },
    { id: 2, videoId: 'bbbbbbbbbbb', name: 'Cafe in Lisbon', title: 'Cafe ambience, Lisbon', duration: 5400, thumb: poster('#6b3f1f', '#e0a96d'), url: 'https://www.youtube.com/watch?v=bbbbbbbbbbb', options: {} },
  ];
  // CEF's cefQuery is a read-only, non-configurable property, so the replies are rewritten where the bridge parses
  // them (JSON.parse), recognized by their shape.
  const has = (o, ...keys) => o && typeof o === 'object' && !Array.isArray(o) && keys.every((k) => k in o);
  const rewrite = (o) => {
    if (!window.__mock) return o;
    if (has(o, 'state', 'devices', 'sidebar')) return { state: 'ok', devices, sidebar: true, folded: { 'old-laptop': true } };
    if (has(o, 'signedIn', 'devices')) return { signedIn: true, devices: devices.slice(0, 2).map((d) => ({ id: d.id, name: d.name, platform: d.platform, lastSeen: d.lastSeen })) };
    if (has(o, 'sounds', 'presets', 'mixes')) return { ...o, youtube: yt() };
    if (has(o, 'windowId', 'activeWindowId', 'items')) return { ...o, activeWindowId: 0, items: [
      { id: 'r1', url: 'https://www.example.org/recipes/pasteis', title: 'Pasteis de nata, the slow way - Recipes', sent: NOW - 2 * MIN, from: 'Pixel 9', platform: 'android' }] };
    if (has(o, 'playing', 'pausedBy', 'mix') && o.mix) return { ...o, mix: { ...o.mix, yt: [{ source: 1, volume: 0.55, muted: false, solo: false }] },
      youtube: [{ source: 1, status: 'playing', error: '', message: '', position: 1234, duration: 36000, speed: 1, at: Date.now() }] };
    return o;
  };
  const parse = JSON.parse;
  JSON.parse = function (text, reviver) {
    const v = parse.call(this, text, reviver);
    try { return rewrite(v); } catch { return v; }
  };
  window.__mock = true;
})();`;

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
      const r = e.getBoundingClientRect(); return { x: r.left, y: r.top, width: r.width, height: r.height }; })()`);
  }
  async move(x, y) {
    await this.send('Input.dispatchMouseEvent', { type: 'mouseMoved', x, y });
  }
  async hover(selector) {
    const r = await this.rect(selector);
    if (r) await this.move(r.x + r.width / 2, r.y + r.height / 2);
    await sleep(250);
    return r;
  }
  async click(selector, button = 'left') {
    const r = await this.rect(selector);
    if (!r) return false;
    const at = { x: r.x + r.width / 2, y: r.y + r.height / 2, button, clickCount: 1 };
    await this.send('Input.dispatchMouseEvent', { type: 'mouseMoved', ...at });
    await this.send('Input.dispatchMouseEvent', { type: 'mousePressed', ...at });
    await this.send('Input.dispatchMouseEvent', { type: 'mouseReleased', ...at });
    await sleep(button === 'right' ? 450 : 350);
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

let sidebar = await Page.open((t) => t.url.startsWith('veyra://ui/'));
await sidebar.until(`!!document.querySelector('.tabs')`);
// The mocks go in before the sidebar's own scripts: reload it with them.
await sidebar.send('Page.enable');
await sidebar.send('Page.addScriptToEvaluateOnNewDocument', { source: MOCK });
await sidebar.send('Page.reload', { ignoreCache: false });
await sleep(1500);
await sidebar.until(`!!document.querySelector('.tabs')`);

const tabIds = () => sidebar.js(`[...document.querySelectorAll('[data-key^="t"]')].map((e) => Number(e.dataset.key.slice(1)))`);
const idByTitle = (part) =>
  sidebar.js(`(() => { const e = [...document.querySelectorAll('[data-key^="t"]')].find((e) => (e.getAttribute('title') || e.textContent).includes(${JSON.stringify(part)}));
    return e ? Number(e.dataset.key.slice(1)) : 0; })()`);
const setTheme = async (theme) => {
  await sidebar.bridge('settings.set', { key: 'appearance.theme', value: theme });
  await sleep(500);
};
const escape = async (p = sidebar) => {
  await p.key('Escape', 'Escape', 27);
  await sleep(200);
  // Anything still open (a popover that ignores Esc while the focus is elsewhere): a press outside it, focus away.
  await p.js(`document.body.dispatchEvent(new PointerEvent('pointerdown', { bubbles: true })); document.activeElement?.blur?.()`);
  await p.key('Escape', 'Escape', 27);
  await sleep(150);
};

// ---------------------------------------------------------------------------------------------- content
for (const name of ['mail', 'cal', 'docs', 'code', 'video', 'music', 'shop', 'read']) await sidebar.bridge('tabs.new', { url: siteUrl(name) });
await sleep(2500);
for (const t of ['Fernmail', 'Calendar']) await sidebar.bridge('tabs.pin', { id: await idByTitle(t), pinned: true });
await sidebar.bridge('groups.create', { ids: [await idByTitle('Docs'), await idByTitle('Pull Request')], title: 'Work', color: 'blue' });
await sidebar.bridge('groups.create', { ids: [await idByTitle('StreamTube'), await idByTitle('Tunely')], title: 'Media', color: 'pink' });
// History for the back button: maps -> wiki -> news in the active tab.
const first = (await tabIds())[0];
for (const id of await tabIds()) if (id && (await sidebar.js(`document.querySelector('[data-key="t${id}"]')?.textContent || ''`)).match(/new tab/i)) await sidebar.bridge('tabs.close', { id });
await sidebar.bridge('tabs.new', { url: siteUrl('maps') });
await sleep(1200);
await sidebar.bridge('nav.go', { text: siteUrl('wiki') });
await sleep(1200);
await sidebar.bridge('nav.go', { text: siteUrl('news') });
await sleep(1500);
void first;
// Downloads: two finished, one running (the folder is inside the temp profile).
if (sets.has('nav')) {
  for (const name of Object.keys(FILES)) {
    await sidebar.bridge('tabs.new', { url: fileUrl(name), background: true });
    await sleep(700);
  }
  await sleep(2500);
  const keep = await idByTitle('Morning briefing');
  for (const id of await tabIds()) {
    const text = await sidebar.js(`document.querySelector('[data-key="t${id}"]')?.textContent || ''`);
    if (/files\.localhost|\.csv|\.zip|\.pdf/.test(text)) await sidebar.bridge('tabs.close', { id });
  }
  await sidebar.bridge('tabs.activate', { id: keep });
  await sleep(500);
}
// Ambient: two sounds layered and playing.
const lib = await sidebar.bridge('ambient.getLibrary', {});
const soundIds = (lib?.sounds ?? []).map((s) => s.id);
console.log(`sounds: ${soundIds.join(', ')}`);
for (const [i, id] of soundIds.filter((s) => /rain|fire|forest|cafe|wind/.test(s)).slice(0, 2).entries()) await sidebar.bridge('ambient.setSound', { sound: id, volume: i ? 0.35 : 0.7 });
const st = await sidebar.bridge('ambient.getState', {});
if (st && !st.playing) await sidebar.bridge('ambient.toggle', {});
await sleep(600);

// ---------------------------------------------------------------------------------------------- capture helpers
let suffix = '';
async function cap(p, name, sel, { hover, pad = 14 } = {}) {
  if (hover) await p.hover(hover);
  else {
    const h = await p.js('innerHeight');
    const w = await p.js('innerWidth');
    // Park the pointer on the page side of the sidebar (outside it): no hover.
    await p.move(w - 1, h - 1);
  }
  await sleep(320);
  await p.shot(`${name}${suffix}`, await p.js(`({ x: 0, y: 0, width: innerWidth, height: innerHeight, scale: 1 })`));
  const r = sel && (await p.rect(sel));
  if (r && r.width) {
    const w = await p.js('innerWidth');
    const h = await p.js('innerHeight');
    const x = Math.max(0, r.x - pad);
    const y = Math.max(0, r.y - pad);
    await p.shot(`${name}${suffix}@2x`, { x, y, width: Math.min(w - x, r.width + 2 * pad), height: Math.min(h - y, r.height + 2 * pad), scale: 2 });
  } else if (sel) console.log(`miss  ${name}: ${sel}`);
}

async function overlays(p, which) {
  await p.js(`document.querySelector('.incoming')?.style.setProperty('display', 'none')`);
  const run = async (name, fn) => {
    try {
      await fn();
    } catch (e) {
      console.log(`FAIL  ${name}: ${String(e).slice(0, 200)}`);
    }
    await escape(p);
  };
  if (which.has('menus')) {
    await run('main', async () => {
      await p.click('.main-menu .icon-button');
      await cap(p, 'main', '#main-menu', { hover: '#main-menu button[role="menuitem"]:nth-of-type(2)' });
    });
    await run('tab', async () => {
      await p.click('.row:not(.cell, .newrow, .gh) .tab.active', 'right');
      await cap(p, 'tab', '.menu[role="menu"]', { hover: '.menu[role="menu"] button:nth-of-type(3)' });
    });
    await run('group', async () => {
      await p.click('.row.gh [data-key]', 'right');
      await cap(p, 'group', '.menu[role="menu"]');
    });
    await run('history', async () => {
      await p.click('.nav [aria-label="Back"]', 'right');
      await sleep(300);
      await cap(p, 'history', '#history-menu', { hover: '#history-menu [role="menuitem"]:nth-of-type(2)' });
    });
  }
  if (which.has('footer')) {
    await run('profile', async () => {
      await p.click('.footer .profile');
      await cap(p, 'profile', '.footer [role="menu"]');
    });
    await run('ambient', async () => {
      await p.click('.footer .amb-x');
      await sleep(500);
      await cap(p, 'ambient', '.footer .pop');
      // A YouTube source's options unfolded.
      if (await p.click('.footer .pop .yt li.on .more')) await cap(p, 'ambient-yt', '.footer .pop');
    });
    await run('stash', async () => {
      await p.click('.footer [data-stash]');
      await sleep(600);
      await cap(p, 'stash', '.footer .pop, .stash-pop');
    });
  }
  if (which.has('nav')) {
    await run('shields', async () => {
      await p.click('.nav .sh button');
      await cap(p, 'shields', '.nav .pop');
    });
    await run('downloads', async () => {
      await p.click('.nav .dl button');
      await cap(p, 'downloads', '.nav .pop', { hover: '.nav .pop li:nth-child(2), .nav .pop .item:nth-child(2)' });
    });
    await run('passwords', async () => {
      await p.click('.nav .pw-key button');
      await cap(p, 'passwords', '.nav .pop');
    });
    await run('star', async () => {
      await p.click('.nav .star, .nav [aria-label*="avorite"]');
      await sleep(400);
      await cap(p, 'bookmark-editor', '.editor[role="dialog"]');
    });
    await run('favorites', async () => {
      await p.click('.nav .star, .nav [aria-label*="avorite"]', 'right');
      await sleep(400);
      await cap(p, 'favorites', '.nav .pop');
    });
  }
  if (which.has('omnibox')) {
    await run('omnibox', async () => {
      await p.click('.omnibox input');
      await sleep(700); // The suggestion chunk loads on the first focus.
      for (const ch of 'lo') {
        await p.send('Input.dispatchKeyEvent', { type: 'keyDown', key: ch, text: ch, unmodifiedText: ch });
        await p.send('Input.dispatchKeyEvent', { type: 'keyUp', key: ch });
        await sleep(120);
      }
      await sleep(700);
      await cap(p, 'omnibox', '.omnibox .dropdown', { hover: '.omnibox .dropdown .row:nth-child(2)' });
      // Esc twice: the list closes, then the typed text goes (the field shows the page again).
      await p.key('Escape', 'Escape', 27);
      await p.key('Escape', 'Escape', 27);
    });
  }
  if (which.has('editors')) {
    await run('rename', async () => {
      await p.click('.row:not(.cell, .newrow, .gh) .tab.active', 'right');
      const ok = await p.js(`(() => { const b = [...document.querySelectorAll('.menu[role="menu"] button')].find((b) => /^Rename/.test(b.textContent.trim())); b?.click(); return !!b; })()`);
      await sleep(400);
      if (ok) await cap(p, 'rename', '.tab.active, .rename');
    });
  }
  if (which.has('toast')) {
    await run('toast', async () => {
      const pickItem = (re) => p.js(`[...document.querySelectorAll('.menu[role="menu"] button')].find((b) => ${re}.test(b.textContent.trim()))?.click()`);
      await p.click('.row:not(.cell, .newrow, .gh) .tab.active', 'right');
      await pickItem('/favorites/');
      await sleep(250);
      await p.click('.row:not(.cell, .newrow, .gh) .tab.active', 'right');
      await pickItem('/^Copy link/');
      await sleep(250);
      // An error: sending to a (mocked) device fails, the profile is not signed in.
      await p.click('.row:not(.cell, .newrow, .gh) .tab.active', 'right');
      await sleep(300);
      await pickItem('/^Send to/');
      await sleep(250);
      await pickItem('/MacBook/');
      await sleep(700);
      await cap(p, 'toast', '.toasts');
      await cap(p, 'toast-hover', '.toasts', { hover: '.toasts .toast:last-child .act, .toasts .toast:last-child .close' });
      await p.js(`document.querySelectorAll('.toasts .close').forEach((b) => b.click())`);
      await sleep(300);
    });
  }
  if (which.has('synced')) {
    await p.js(`document.querySelectorAll('.toasts .close').forEach((b) => b.click())`);
    await sleep(300);
    await run('incoming', async () => {
      await p.js(`document.querySelector('.incoming')?.style.removeProperty('display')`);
      await cap(p, 'incoming', '.incoming');
      await p.js(`document.querySelector('.incoming')?.style.setProperty('display', 'none')`);
    });
    await run('synced-section', async () => {
      await p.js(`document.querySelector('[data-synctabs-slot]')?.scrollIntoView({ block: 'end' })`);
      await sleep(300);
      await cap(p, 'synced-section', '[data-synctabs-slot]', { hover: '[data-synctabs-slot] li:nth-of-type(2), [data-synctabs-slot] a:nth-of-type(2)' });
    });
    await run('synced', async () => {
      await p.js(`document.dispatchEvent(new Event('veyra:synced-tabs'))`);
      await sleep(900);
      await cap(p, 'synced', '.sheet[role="dialog"]');
    });
  }
}

// ---------------------------------------------------------------------------------------------- runs
for (const width of widths) {
  await sidebar.bridge('sidebar.setWidth', { width });
  await sleep(600);
  for (const theme of themes) {
    await setTheme(theme);
    suffix = `-${theme}-${width}`;
    await overlays(sidebar, sets);
  }
}
await sidebar.bridge('sidebar.setWidth', { width: 264 });

if (sets.has('private')) {
  const before = new Set((await targets()).map((t) => t.id));
  await sidebar.bridge('window.newPrivate', {});
  await sleep(2500);
  try {
    const side = await Page.open((t) => !before.has(t.id) && t.url.startsWith('veyra://ui/'));
    await side.until(`!!document.querySelector('.tabs')`);
    await side.bridge('tabs.new', { url: siteUrl('wiki') });
    await sleep(1200);
    for (const theme of themes) {
      await setTheme(theme);
      suffix = `-${theme}-private`;
      await overlays(side, new Set(['menus', 'footer', 'omnibox']));
    }
    await side.bridge('window.close', {});
    side.close();
  } catch (e) {
    console.log(`FAIL  private: ${String(e).slice(0, 200)}`);
  }
}

// The sidebar's development mock (npm run dev; lib/mock.ts) in a tab of this test browser, at sidebar size: the
// states the test profile cannot reach offline (a Stash with items, saved passwords). SHOTS_DEV_URL names the
// already running dev server (loopback).
const devUrl = process.env.SHOTS_DEV_URL;
if (sets.has('dev') && devUrl) {
  for (const theme of themes) {
    try {
      await sidebar.bridge('tabs.new', { url: `${devUrl}?theme=${theme}` });
      const dev = await Page.open((t) => t.url.startsWith(devUrl));
      // No bridge in a web page: the sidebar code falls back to its mock (lib/bridge.ts).
      await dev.send('Page.enable');
      await dev.send('Page.addScriptToEvaluateOnNewDocument', {
        source: `try { Object.defineProperty(window, 'cefQuery', { value: undefined, writable: false, configurable: false }); } catch {}`,
      });
      await dev.send('Page.reload', {});
      await sleep(1500);
      await dev.send('Emulation.setDeviceMetricsOverride', { width: 264, height: 900, deviceScaleFactor: 1, mobile: false });
      await dev.send('Emulation.setEmulatedMedia', { features: [{ name: 'prefers-color-scheme', value: theme }] });
      await dev.until(`!!document.querySelector('.tabs')`, 15000);
      await sleep(1500);
      suffix = `-${theme}-dev`;
      if (await dev.click('[data-stash]')) {
        await sleep(900);
        await cap(dev, 'stash', '.stash-pop', { hover: '.stash-pop .item:nth-child(2)' });
        await escape(dev);
      }
      if (await dev.click('.nav .pw-key button')) {
        await sleep(600);
        await cap(dev, 'passwords', '.nav .pop', { hover: '.nav .pop .acct' });
        await escape(dev);
      }
      if (await dev.click('.nav .sh button')) {
        await sleep(600);
        await cap(dev, 'shields', '.nav .pop');
        await escape(dev);
      }
      dev.close();
      await sidebar.bridge('tabs.close', { id: (await tabIds()).at(-1) });
    } catch (e) {
      console.log(`FAIL  dev: ${String(e).slice(0, 200)}`);
    }
  }
}

await sidebar.bridge('ambient.stop', {}).catch(() => {});
sidebar.close();
for (const s of sockets) s.destroy();
server.close();
console.log('done');
process.exit(0);
