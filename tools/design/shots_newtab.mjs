// Design screenshots of veyra://newtab/ over the test-only CDP port (tools/design/shots_newtab.ps1 starts a test
// build on a fresh temp profile and the demo site):
//   node shots_newtab.mjs <cdp port> <demo base url> <out dir> <tag> [sets] [themes]
// [sets] is a comma list of default, tiles, styles, bgs, states, customize, dialog, widgets, small, aurora, private;
// [themes] light,dark. Files are <tag>-<what>-<theme>.png. The page is configured through its own bridge commands
// (docs/bridge/newtab.md) and driven through CDP only; nothing touches the desktop.
import { mkdirSync, writeFileSync } from 'node:fs';

const [port, base, outDir, tag = 'shot', setsArg = 'default,tiles,styles,bgs,states,customize,dialog,widgets,small,aurora,private', themesArg = 'light,dark'] =
  process.argv.slice(2);
const sets = new Set(setsArg.split(','));
const themes = themesArg.split(',').filter(Boolean);
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
mkdirSync(outDir, { recursive: true });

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
    const r = await this.send('Runtime.evaluate', { expression, awaitPromise: true, returnByValue: true, userGesture: true });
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
  move(x, y) {
    return this.send('Input.dispatchMouseEvent', { type: 'mouseMoved', x, y });
  }
  async hover(selector) {
    const r = await this.rect(selector);
    if (r) await this.move(r.x + r.width / 2, r.y + r.height / 2);
    await sleep(350);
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
const setPref = async (key, value) => {
  await sidebar.bridge('settings.set', { key, value });
  await sleep(500);
};
const setTheme = (theme) => setPref('appearance.theme', theme);

async function openNewTab(side = sidebar) {
  const before = new Set((await targets()).map((t) => t.id));
  await side.bridge('tabs.new', {});
  const page = await Page.open((t) => !before.has(t.id) && t.url.startsWith('veyra://newtab'));
  await page.until(`document.readyState === 'complete' && !!document.querySelector('main.page.ready')`);
  await sleep(700);
  return page;
}

const ntp = await openNewTab();
const away = () => ntp.move(2, 2).then(() => ntp.js('document.activeElement?.blur()')).then(() => sleep(250));
const DEFAULTS = {
  style: 'search',
  recentlyClosed: false,
  search: { rows: 2, density: 'comfortable', shortcuts: true, topSites: false, background: 'none' },
  clock: { rows: 1, density: 'comfortable', shortcuts: true, topSites: false, background: 'dusk', weight: 'light', size: 'large', greeting: true, seconds: false },
  minimal: { background: 'none' },
  layout: { align: 'top', searchBox: 'solid' },
  backdrop: { dim: 0, blur: 0, brightness: 100, motion: 'normal', text: 'auto' },
  tiles: { shape: 'rounded', labels: true },
  widgets: { focus: false, quote: false },
  focus: { text: '', done: false, day: 0 },
};
async function config(patch) {
  const r = await ntp.bridge('newtab.setConfig', patch);
  if (typeof r === 'string') console.log(`WARN  setConfig ${JSON.stringify(patch)}: ${r}`);
  await sleep(700);
}
const reset = () => config(DEFAULTS);

const SITES = [
  ['GitHub', 'https://github.com/'],
  ['Fernmail', 'https://mail.fern.example/'],
  ['Calendar', 'https://calendar.example.com/'],
  ['Docs', 'https://docs.example.org/'],
  ['Wikipedia', 'https://www.wikipedia.org/'],
  ['Morning News', 'https://news.example.net/'],
  ['Maps', 'https://maps.example.com/'],
  ['Tunely', 'https://tunely.example/'],
  ['StreamTube', 'https://stream.example.tv/'],
  ['Keywerk', 'https://keywerk.example/'],
  ['Longform', 'https://longform.example/'],
  ['Notes', 'https://notes.example.app/'],
  ['Weather', 'https://weather.example/'],
  ['Photos', 'https://photos.example/'],
  ['Translate', 'https://translate.example/'],
  ['Hacker News', 'https://news.ycombinator.com/'],
];
let count = -1;
async function tiles(n) {
  if (n === count) return;
  const list = await ntp.bridge('newtab.listShortcuts');
  for (const s of list?.items ?? []) await ntp.bridge('newtab.removeShortcut', { id: s.id });
  for (const [title, url] of SITES.slice(0, n)) await ntp.bridge('newtab.addShortcut', { title, url });
  count = n;
  await sleep(700);
}
const today = () => {
  const d = new Date();
  return d.getFullYear() * 10000 + (d.getMonth() + 1) * 100 + d.getDate();
};

async function customizeShots(prefix, theme) {
  await away();
  if (!(await ntp.click('.customize'))) return console.log('skip  customize');
  await ntp.until(`!!document.querySelector('dialog.panel[open]')`, 3000);
  await sleep(700);
  await away();
  await ntp.shot(`${prefix}-top-${theme}`);
  for (const sec of ['sec-bg', 'sec-adjust', 'sec-tiles', 'sec-clock', 'sec-widgets']) {
    const there = await ntp.js(`(() => { const h = document.getElementById('${sec}'); if (!h) return false; h.scrollIntoView({ block: 'start' }); return true; })()`);
    if (!there) continue;
    await sleep(350);
    await ntp.shot(`${prefix}-${sec.slice(4)}-${theme}`);
  }
  await ntp.key('Escape', 'Escape', 27);
  await sleep(400);
}

async function themeShots(theme) {
  await setTheme(theme);
  await reset();

  if (sets.has('default')) {
    await tiles(8);
    await away();
    await ntp.shot(`default-${theme}`);
  }

  if (sets.has('tiles')) {
    for (const n of [0, 3, 16]) {
      await tiles(n);
      if (n === 16) await config({ search: { rows: 3 } });
      await away();
      await ntp.shot(`tiles${n}-${theme}`);
    }
    await config({ search: { rows: 2, density: 'compact' } });
    await ntp.shot(`tiles16-compact-${theme}`);
    await config({ search: { rows: 2, density: 'comfortable' }, tiles: { shape: 'circle', labels: true } });
    await tiles(8);
    await ntp.shot(`tiles8-circle-${theme}`);
    await config({ tiles: { shape: 'square', labels: false } });
    await ntp.shot(`tiles8-square-nolabels-${theme}`);
    await config({ tiles: { shape: 'rounded', labels: true } });
  }

  if (sets.has('styles')) {
    await tiles(8);
    await config({ style: 'minimal' });
    await ntp.shot(`style-minimal-${theme}`);
    await config({ style: 'clock' });
    await ntp.shot(`style-clock-${theme}`);
    await config({ clock: { background: 'none' } });
    await ntp.shot(`style-clock-none-${theme}`);
    if (theme === themes[0]) {
      await config({ clock: { background: 'dusk', weight: 'thin', size: 'small', seconds: true } });
      await ntp.shot(`style-clock-thin-small-${theme}`);
      await config({ clock: { weight: 'bold', size: 'medium', seconds: false } });
      await ntp.shot(`style-clock-bold-medium-${theme}`);
    }
    await reset();
  }

  if (sets.has('bgs')) {
    await tiles(8);
    for (const bg of ['dusk', 'ocean', 'graphite', 'mist', 'linen', 'midnight']) {
      await config({ search: { background: bg } });
      await ntp.shot(`bg-${bg}-${theme}`);
    }
    await config({ search: { background: 'rain' } });
    await sleep(2500);
    await ntp.shot(`bg-rain-${theme}`);
    await config({ layout: { searchBox: 'glass' } });
    await ntp.shot(`bg-rain-glass-${theme}`);
    await config({ search: { background: 'clouds' } });
    await sleep(2500);
    await ntp.shot(`bg-clouds-glass-${theme}`);
    await config({ search: { background: 'none' } });
    await ntp.shot(`glass-none-${theme}`);
    await config({ layout: { searchBox: 'outline' } });
    await ntp.shot(`outline-none-${theme}`);
    await config({ search: { background: 'dusk' } });
    await ntp.shot(`outline-dusk-${theme}`);
    await config({ layout: { searchBox: 'solid', align: 'center' }, search: { background: 'none' } });
    await ntp.shot(`align-center-${theme}`);
    await reset();
  }

  if (sets.has('states')) {
    await tiles(8);
    for (const bg of ['none', 'rain']) {
      await config({ search: { background: bg } });
      if (bg === 'rain') await sleep(2500);
      const r = await ntp.rect('.stage');
      const clip = r ? { x: r.x + r.width / 2 - 420, y: 140, width: 840, height: 520, scale: 2 } : undefined;
      await ntp.hover('.tiles .tile:nth-child(2) .link');
      await ntp.shot(`state-hover-${bg}-${theme}`, clip);
      await away();
      await ntp.js(`document.querySelector('.search input').focus()`);
      await ntp.send('Input.insertText', { text: 'veyra design' });
      await sleep(300);
      await ntp.shot(`state-focus-${bg}-${theme}`, clip);
      await ntp.js(`(() => { const i = document.querySelector('.search input'); i.value = ''; i.dispatchEvent(new Event('input')); i.blur(); })()`);
      await ntp.hover('.tiles .tile:nth-child(3) .link');
      await ntp.click('.tiles .tile:nth-child(3) .more');
      await sleep(400);
      await ntp.shot(`state-menu-${bg}-${theme}`, clip);
      await ntp.key('Escape', 'Escape', 27);
      await ntp.hover('.tiles .tile:last-child .link');
      await ntp.shot(`state-addhover-${bg}-${theme}`, clip);
      await ntp.hover('.customize');
      const vw = await ntp.js('innerWidth');
      const vh = await ntp.js('innerHeight');
      await ntp.shot(`state-customize-btn-${bg}-${theme}`, { x: vw - 260, y: vh - 90, width: 260, height: 90, scale: 2 });
      await away();
    }
    await reset();
  }

  if (sets.has('customize')) {
    await tiles(8);
    await customizeShots('customize', theme);
    await config({ search: { background: 'aurora' } });
    await customizeShots('customize-aurora-bg', theme);
    await config({ style: 'clock' });
    await customizeShots('customize-clock', theme);
    await reset();
  }

  if (sets.has('dialog')) {
    await tiles(3);
    await away();
    if (await ntp.click('.tiles button.link')) {
      await ntp.until(`!!document.querySelector('dialog.nt-shortcut[open]')`, 3000);
      await sleep(500);
      await ntp.shot(`dialog-add-${theme}`);
      await ntp.send('Input.insertText', { text: 'Weather' });
      await ntp.key('Tab', 'Tab', 9);
      await ntp.send('Input.insertText', { text: 'not a url' });
      await sleep(200);
      await ntp.shot(`dialog-focus-${theme}`);
      await ntp.click('dialog .btn.primary');
      await sleep(500);
      await ntp.shot(`dialog-error-${theme}`);
      await ntp.key('Escape', 'Escape', 27);
      await sleep(400);
    }
  }

  if (sets.has('widgets')) {
    await tiles(8);
    // Recently closed: a few demo pages opened and closed.
    for (const name of ['docs', 'news', 'maps']) {
      await sidebar.bridge('tabs.new', { url: `${base}${name}/` });
      await sleep(900);
      const ids = await sidebar.js(`[...document.querySelectorAll('[data-key^="t"]')].map((e) => Number(e.dataset.key.slice(1)))`);
      await sidebar.bridge('tabs.close', { id: ids.at(-1) });
      await sleep(400);
    }
    await sidebar.bridge('tabs.activate', { id: Number((await sidebar.js(`[...document.querySelectorAll('[data-key^="t"]')].map((e) => e.dataset.key.slice(1))`)).at(-1)) });
    await config({ recentlyClosed: true, widgets: { focus: true, quote: true } });
    await sleep(800);
    await ntp.shot(`widgets-${theme}`);
    await config({ focus: { text: 'Finish the new tab redesign', done: false, day: today() } });
    await ntp.shot(`widgets-focusset-${theme}`);
    await ntp.hover('.focus .note');
    await ntp.shot(`widgets-focushover-${theme}`);
    await config({ search: { background: 'dusk' } });
    await ntp.shot(`widgets-dusk-${theme}`);
    await config({ style: 'clock', focus: { done: true } });
    await ntp.shot(`widgets-clock-${theme}`);
    await reset();
  }

  if (sets.has('small')) {
    await tiles(8);
    for (const [w, h] of [[800, 600], [480, 760]]) {
      await ntp.send('Emulation.setDeviceMetricsOverride', { width: w, height: h, deviceScaleFactor: 1, mobile: false });
      await sleep(500);
      await ntp.shot(`small-${w}-${theme}`);
    }
    await ntp.send('Emulation.clearDeviceMetricsOverride');
    await sleep(400);
  }
}

for (const theme of themes) await themeShots(theme);

if (sets.has('aurora')) {
  await setPref('appearance.finish', 'aurora');
  await setPref('appearance.aurora.glass', 100);
  await tiles(8);
  for (const theme of themes) {
    await setTheme(theme);
    await reset();
    await away();
    await ntp.shot(`aurora-default-${theme}`);
    await ntp.hover('.tiles .tile:nth-child(2) .link');
    await ntp.shot(`aurora-hover-${theme}`);
    await away();
    await config({ search: { background: 'dusk' } });
    await ntp.shot(`aurora-dusk-${theme}`);
    await config({ search: { background: 'rain' }, layout: { searchBox: 'glass' } });
    await sleep(2500);
    await ntp.shot(`aurora-rain-glass-${theme}`);
    await reset();
    await customizeShots('aurora-customize', theme);
    if (await ntp.click('.tiles .tile:nth-child(2) .more')) {
      await sleep(400);
      await ntp.shot(`aurora-menu-${theme}`);
      await ntp.key('Escape', 'Escape', 27);
    }
    await tiles(3);
    if (await ntp.click('.tiles button.link')) {
      await sleep(600);
      await away();
      await ntp.shot(`aurora-dialog-${theme}`);
      await ntp.key('Escape', 'Escape', 27);
      await sleep(300);
    }
    await tiles(8);
  }
  await setPref('appearance.finish', 'matte');
}

if (sets.has('private')) {
  await setTheme('dark');
  const before = new Set((await targets()).map((t) => t.id));
  await sidebar.bridge('window.newPrivate', {});
  await sleep(2500);
  try {
    const side = await Page.open((t) => !before.has(t.id) && t.url.startsWith('veyra://ui/'));
    await side.until(`!!document.querySelector('.tabs')`);
    const p = await Page.open((t) => !before.has(t.id) && t.url.startsWith('veyra://newtab'));
    await p.until(`!!document.querySelector('main.page.ready')`);
    await sleep(800);
    await p.shot('private-dark');
    await setTheme('light');
    await sleep(600);
    await p.shot('private-light');
    await side.bridge('window.close', {});
    p.close();
    side.close();
  } catch (e) {
    console.log(`FAIL  private: ${String(e).slice(0, 200)}`);
  }
}

// The crash restore card and the quiet restore offer exist only after a crash or with a saved session, so they are
// captured from the Vite dev server with the page's dev mock (?mock=crashed): pass its base URL as the 7th argument
// (e.g. http://127.0.0.1:5184/). The page's cefQuery is removed before it runs, so the dev mock answers.
const mockBase = process.argv[8];
if (sets.has('mock') && mockBase) {
  for (const theme of themes) {
    await setTheme(theme);
    for (const mode of ['crashed', '']) {
      const before = new Set((await targets()).map((t) => t.id));
      await sidebar.bridge('tabs.new', { url: `${base}docs/` });
      const p = await Page.open((t) => !before.has(t.id) && t.url.startsWith(base));
      await p.send('Page.enable');
      await p.send('Page.addScriptToEvaluateOnNewDocument', { source: 'delete window.cefQuery; delete window.cefQueryCancel;' });
      await p.send('Page.navigate', { url: `${mockBase}newtab.html?mock=${mode}` });
      await p.until(`!!document.querySelector('main.page.ready .nt-session')`, 8000);
      await sleep(800);
      await p.shot(`mock-restore${mode ? '-' + mode : ''}-${theme}`);
      p.close();
      const ids = await sidebar.js(`[...document.querySelectorAll('[data-key^="t"]')].map((e) => Number(e.dataset.key.slice(1)))`);
      await sidebar.bridge('tabs.close', { id: ids.at(-1) });
      await sleep(300);
    }
  }
}

ntp.close();
sidebar.close();
console.log('done');
process.exit(0);
