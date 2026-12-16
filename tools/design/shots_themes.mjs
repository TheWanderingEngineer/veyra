// Design screenshots of every built-in theme (THM-007) on the key surfaces, light and dark: the sidebar with the tab
// menu and its "Add to group" submenu open (the submenu link, UI-052), Settings > Appearance (the theme picker), the
// new tab page and the Quick Wheel with a wedge selected (its overlay's own frame, wheel.testFrame). Started by
// shots_themes.ps1 (a test build with --veyra-wheel-test on a fresh temp profile, the test-only CDP port):
//   node shots_themes.mjs <cdp port> <out dir> [themes, comma list; default all]
// Themes are chosen the way a user does: a click on the theme's card in the settings page. No OS input: bridge
// commands, CDP input events to Veyra's own pages and mouse events posted to Veyra's own window queue (wheel.test*).
import { mkdirSync, writeFileSync } from 'node:fs';
import { createServer } from 'node:http';

const ALL = ['veyra', 'porcelain', 'fjord', 'sandstone', 'sage', 'nightfall', 'onyx', 'contrast'];
const [port, outDir, themesArg] = process.argv.slice(2);
const themes = themesArg ? themesArg.split(',') : ALL;
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
mkdirSync(outDir, { recursive: true });
let failures = 0;
const fail = (what, e) => {
  failures++;
  console.log(`FAIL  ${what}: ${String(e).slice(0, 200)}`);
};

// A few plain local pages to fill the tab list (nothing from the network).
const NAMES = ['Inbox', 'Calendar', 'Design notes', 'Pull request 812', 'Weekly plan', 'Reading'];
const server = createServer((req, res) => {
  const n = Number(/\/(\d+)/.exec(req.url)?.[1] ?? 0);
  res.writeHead(200, { 'content-type': 'text/html; charset=utf-8' });
  res.end(`<!doctype html><title>${NAMES[n % NAMES.length]}</title><body style="margin:0;font:16px system-ui;background:#f6f5f2;color:#222">
<div style="padding:48px 64px"><h1 style="font-weight:600">${NAMES[n % NAMES.length]}</h1><p>A local page for design screenshots.</p></div></body>`);
});
await new Promise((r) => server.listen(0, '127.0.0.1', r));
const base = `http://127.0.0.1:${server.address().port}/`;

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
    if (r.exceptionDetails) throw new Error(JSON.stringify(r.exceptionDetails).slice(0, 300));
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
      persistent: false, onSuccess: (r) => { try { res(JSON.parse(r)); } catch { res(r || true); } }, onFailure: (c, m) => res({ error: c, message: m }) }))`);
  }
  async shot(name, clip) {
    try {
      const r = await this.send('Page.captureScreenshot', { format: 'png', ...(clip ? { clip } : {}) });
      writeFileSync(`${outDir}/${name}.png`, Buffer.from(r.data, 'base64'));
      console.log(`shot  ${name}.png`);
    } catch (e) {
      fail(name, e);
    }
  }
  async mouse(type, x, y, button = 'left') {
    return this.send('Input.dispatchMouseEvent', { type, x, y, button, clickCount: type === 'mouseMoved' ? 0 : 1 });
  }
  async click(selector, button = 'left') {
    const r = await this.js(`(() => { const e = document.querySelector(${JSON.stringify(selector)}); if (!e) return null;
      const r = e.getBoundingClientRect(); return { x: r.left + r.width / 2, y: r.top + r.height / 2 }; })()`);
    if (!r) return false;
    await this.mouse('mouseMoved', r.x, r.y);
    await this.mouse('mousePressed', r.x, r.y, button);
    await this.mouse('mouseReleased', r.x, r.y, button);
    return true;
  }
  key(key, code = key, vk = 0) {
    return this.send('Input.dispatchKeyEvent', { type: 'keyDown', key, code, windowsVirtualKeyCode: vk }).then(() =>
      this.send('Input.dispatchKeyEvent', { type: 'keyUp', key, code, windowsVirtualKeyCode: vk }),
    );
  }
}

const sidebar = await Page.open((t) => t.url.startsWith('veyra://ui/'));
await sidebar.until(`!!document.querySelector('.tabs')`, 15000);
const state = () => sidebar.bridge('wheel.testState');
const tabs = async () => (await state()).tabs;
const tabIdByUrl = async (prefix) => (await tabs()).find((t) => t.url.startsWith(prefix))?.id;

// The tab list: six local pages, two in a group (so "Add to group" lists one), the first pinned.
for (let i = 0; i < NAMES.length; i++) await sidebar.bridge('tabs.new', { url: `${base}${i}` });
await sleep(1500);
const ids = (await tabs()).filter((t) => t.url.startsWith(base)).map((t) => t.id);
await sidebar.bridge('tabs.pin', { id: ids[0], pinned: true });
await sidebar.bridge('groups.create', { ids: [ids[2], ids[3]], title: 'Work', color: 'blue' });
await sidebar.bridge('tabs.new', { url: 'veyra://newtab/' });
await sidebar.bridge('tabs.new', { url: 'veyra://settings/#appearance' });
const settings = await Page.open((t) => t.url.startsWith('veyra://settings'));
await settings.until(`!!document.querySelector('input[name="color-theme"]')`, 15000);
// The new tab page shown in the tab (there can be more than one veyra://newtab target, e.g. one kept ready in the
// background that never draws): the one whose document is visible once its tab is active.
const pages = new Map();
// When none is visible (a window behind others reports hidden), the first that answers.
async function shownPage(prefix) {
  let alive = null;
  for (let i = 0; i < 12; i++) {
    for (const t of (await targets()).filter((x) => x.type === 'page' && x.url.startsWith(prefix))) {
      try {
        if (!pages.has(t.id)) pages.set(t.id, await new Page(t).connect());
        const p = pages.get(t.id);
        const v = await Promise.race([p.js('document.visibilityState'), sleep(1000).then(() => '')]);
        if (v === 'visible') return p;
        if (v && !alive) alive = p;
      } catch {
        /* Gone. */
      }
    }
    await sleep(250);
  }
  return alive;
}
const setup = await sidebar.bridge('wheel.testSetup');
const wheelOk = !!setup?.ok;
if (!wheelOk) console.log('info  wheel test mode off: no wheel shots (start with --veyra-wheel-test)');

async function activate(prefix) {
  const id = await tabIdByUrl(prefix);
  if (id) await sidebar.bridge('tabs.activate', { id });
  await sleep(500);
}

// Waits until a page shows the mode and the theme's palette (a background tab repaints only once it is shown): its
// <html data-theme> is the mode and its page background has stopped changing (a View Transition can still be fading).
// Note: the background can be the same color before and after a switch; a few frames more then cover the repaint.
async function settled(page, mode) {
  let last = '';
  for (let i = 0; i < 30; i++) {
    const now = await Promise.race([sleep(1500).then(() => ''), page.js(`(document.documentElement.dataset.theme || '') + '|' + getComputedStyle(document.documentElement).backgroundColor + getComputedStyle(document.body).backgroundColor`).catch(() => '')]);
    if (now.startsWith(mode + '|') && now === last) break;
    last = now;
    await sleep(150);
  }
  // Two frames, or 600 ms when none come (a window behind others draws no frames; the screenshot forces one).
  await page.js('new Promise((r) => { requestAnimationFrame(() => requestAnimationFrame(() => r(1))); setTimeout(() => r(0), 600); })').catch(() => 0);
  await sleep(400);
}

async function wheelShot(name) {
  await activate(`${base}4`);
  const p = await sidebar.bridge('wheel.testTabPoint', { x: 640, y: 360 });
  // A press can get lost right after a tab switch (seen on the Mac, as in tests/wheel/wheel_cdp.mjs): released and tried
  // again.
  let s = null;
  for (let attempt = 0; attempt < 4 && !s; attempt++) {
    const before = (await state()).opens;
    await sidebar.bridge('wheel.testMouse', { type: 'move', x: p.x, y: p.y });
    await sidebar.bridge('wheel.testMouse', { type: 'down', x: p.x, y: p.y });
    for (let i = 0; i < 25 && !s; i++) {
      const st = await state();
      if (st.opens > before && st.open && st.visible) s = st;
      else await sleep(75);
    }
    if (!s) {
      await sidebar.bridge('wheel.testMouse', { type: 'up', x: p.x, y: p.y });
      await sleep(500);
    }
  }
  if (!s) return fail(name, 'the wheel did not open');
  // Wedge 1 (up-right) selected; the selection glides there and settles.
  const a = ((1 * 360) / s.wedges.length) * (Math.PI / 180);
  await sidebar.bridge('wheel.testMouse', { type: 'move', x: s.cx + Math.sin(a) * s.radius * 0.6, y: s.cy - Math.cos(a) * s.radius * 0.6 });
  await sleep(450);
  const frame = await sidebar.bridge('wheel.testFrame');
  if (frame?.png) {
    writeFileSync(`${outDir}/${name}.png`, Buffer.from(frame.png, 'base64'));
    console.log(`shot  ${name}.png`);
  } else fail(name, 'no frame');
  // Back to the centre and release: cancelled, nothing runs.
  await sidebar.bridge('wheel.testMouse', { type: 'move', x: s.cx, y: s.cy });
  await sidebar.bridge('wheel.testMouse', { type: 'up', x: s.cx, y: s.cy });
  await sleep(400);
}

async function menuShot(name) {
  await activate(`${base}1`);
  await sidebar.send('Input.dispatchMouseEvent', { type: 'mouseMoved', x: 2, y: 2 });
  if (!(await sidebar.click('.row:not(.cell, .newrow, .gh) .tab.active', 'right'))) return fail(name, 'no active tab row');
  await sleep(450);
  // The first item with a submenu ("Add to group"): rest on it, the flyout opens after the hover delay.
  const sub = await sidebar.js(`(() => { const e = document.querySelector('[role^="menuitem"][aria-haspopup="menu"]'); if (!e) return null;
    const r = e.getBoundingClientRect(); return { x: r.left + r.width * 0.6, y: r.top + r.height / 2 }; })()`);
  if (sub) {
    await sidebar.mouse('mouseMoved', sub.x - 6, sub.y);
    await sidebar.mouse('mouseMoved', sub.x, sub.y);
    await sleep(600);
  } else console.log(`info  ${name}: no submenu item`);
  await sidebar.shot(name);
  const w = await sidebar.js('innerWidth');
  await sidebar.shot(`${name}@2x`, { x: 0, y: 0, width: w, height: Math.min(await sidebar.js('innerHeight'), 560), scale: 2 });
  await sidebar.key('Escape', 'Escape', 27);
  await sleep(150);
  await sidebar.key('Escape', 'Escape', 27);
  await sleep(250);
}

for (const theme of themes) {
  // A click on the theme's card, as a user would (the page writes appearance.palette).
  await activate('veyra://settings');
  const ok = await settings.js(`(() => { const i = document.querySelector('input[name="color-theme"][value="${theme}"]'); if (!i) return false;
    i.scrollIntoView({ block: 'center' }); i.click(); return true; })()`);
  if (!ok) {
    fail(theme, 'no theme card');
    continue;
  }
  await sleep(700);
  for (const mode of ['light', 'dark']) {
    await sidebar.bridge('settings.set', { key: 'appearance.theme', value: mode });
    await sleep(800);
    const tag = `${theme}-${mode}`;
    await activate('veyra://settings');
    await settings.js(`document.getElementById('color-theme')?.scrollIntoView({ block: 'start' }), 1`);
    await settled(settings, mode);
    await settings.shot(`${tag}-settings`);
    await activate('veyra://newtab');
    const newtab = await shownPage('veyra://newtab');
    if (!newtab) {
      fail(`${tag}-newtab`, 'no visible new tab page');
    } else {
      await settled(newtab, mode);
      await newtab.shot(`${tag}-newtab`);
    }
    await menuShot(`${tag}-sidebar-menu`);
    if (wheelOk) await wheelShot(`${tag}-wheel`);
  }
}
await sidebar.bridge('settings.set', { key: 'appearance.theme', value: 'system' });
server.close();
console.log(failures ? `DONE with ${failures} failure(s)` : 'DONE');
process.exit(failures ? 1 : 0);
