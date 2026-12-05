// Design screenshots of a Veyra test build over its test-only CDP port (tools/design/shots.ps1 starts the browser on
// a fresh temp profile and the demo site):
//   node shots_cdp.mjs <cdp port> <demo site base url> <out dir> <tag> [sets]
// <tag> prefixes every file (e.g. "before", "after"); [sets] is a comma list of sidebar, menus, pages, newtab,
// private, motion (default: all but motion). Every set is captured in the light and the dark theme. Nothing here
// touches the desktop: the pages are driven through the bridge and CDP only.
import { mkdirSync, writeFileSync } from 'node:fs';

const [port, base, outDir, tag = 'shot', setsArg = 'sidebar,menus,pages,newtab,private'] = process.argv.slice(2);
const sets = new Set(setsArg.split(','));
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
  /** A bridge command of the sidebar or an internal page; resolves to its reply (or "<code> <message>"). */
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
  async hover(selector) {
    const r = await this.rect(selector);
    if (r) await this.send('Input.dispatchMouseEvent', { type: 'mouseMoved', x: r.x + r.width / 2, y: r.y + r.height / 2 });
    await sleep(250);
    return r;
  }
  async click(selector) {
    const r = await this.rect(selector);
    if (!r) return false;
    const at = { x: r.x + r.width / 2, y: r.y + r.height / 2, button: 'left', clickCount: 1 };
    await this.send('Input.dispatchMouseEvent', { type: 'mouseMoved', ...at });
    await this.send('Input.dispatchMouseEvent', { type: 'mousePressed', ...at });
    await this.send('Input.dispatchMouseEvent', { type: 'mouseReleased', ...at });
    await sleep(350);
    return true;
  }
  async rightClick(selector) {
    const r = await this.rect(selector);
    if (!r) return false;
    const at = { x: r.x + r.width / 2, y: r.y + r.height / 2, button: 'right', clickCount: 1 };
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
const idByTitle = (part) =>
  sidebar.js(`(() => { const e = [...document.querySelectorAll('[data-key^="t"]')].find((e) => (e.getAttribute('title') || e.textContent).includes(${JSON.stringify(part)}));
    return e ? Number(e.dataset.key.slice(1)) : 0; })()`);
const setTheme = async (theme) => {
  await sidebar.bridge('settings.set', { key: 'appearance.theme', value: theme });
  await sleep(600);
};
const escape = (page = sidebar) => page.key('Escape', 'Escape', 27).then(() => sleep(250));

/** Opens |url| in a new tab and returns its page once loaded. */
async function openTab(url, match = url) {
  await sidebar.bridge('tabs.new', { url });
  const page = await Page.open((t) => t.url.startsWith(match));
  await page.until(`document.readyState === 'complete'`);
  await sleep(500);
  return page;
}

// ---------------------------------------------------------------------------------------------- demo tabs
const demo = ['mail', 'cal', 'docs', 'code', 'video', 'music', 'news', 'maps', 'shop', 'wiki', 'read'];
if (sets.has('sidebar') || sets.has('menus') || sets.has('motion')) {
  for (const name of demo) await sidebar.bridge('tabs.new', { url: `${base}${name}/` });
  await sleep(2500);
  for (const t of ['Fernmail', 'Calendar']) await sidebar.bridge('tabs.pin', { id: await idByTitle(t), pinned: true });
  await sidebar.bridge('groups.create', { ids: [await idByTitle('Docs'), await idByTitle('Pull Request')], title: 'Work', color: 'blue' });
  await sidebar.bridge('groups.create', { ids: [await idByTitle('StreamTube'), await idByTitle('Tunely')], title: 'Media', color: 'pink' });
  await sidebar.bridge('tabs.new', { url: `${base}chat/slow` });
  await sleep(600);
  await sidebar.bridge('tabs.activate', { id: await idByTitle('Morning briefing') });
  await sleep(800);
}

async function sidebarShots(theme) {
  await sidebar.js('document.activeElement?.blur?.(), 1');
  const w = await sidebar.js('innerWidth');
  const h = await sidebar.js('innerHeight');
  await sidebar.send('Input.dispatchMouseEvent', { type: 'mouseMoved', x: w - 2, y: h / 2 });
  await sleep(300);
  await sidebar.shot(`sidebar-${theme}`);
  await sidebar.shot(`sidebar-${theme}-top@2x`, { x: 0, y: 0, width: w, height: Math.min(h, 470), scale: 2 });
  await sidebar.shot(`sidebar-${theme}-bottom@2x`, { x: 0, y: Math.max(0, h - 300), width: w, height: Math.min(h, 300), scale: 2 });
  await sidebar.hover('.row:not(.cell, .newrow, .gh) .tab:not(.active)');
  await sidebar.shot(`sidebar-${theme}-hover@2x`, { x: 0, y: 0, width: w, height: Math.min(h, 470), scale: 2 });
  await sidebar.send('Input.dispatchMouseEvent', { type: 'mouseMoved', x: w - 2, y: h / 2 });
}

if (sets.has('sidebar')) {
  for (const theme of ['light', 'dark']) {
    await setTheme(theme);
    await sidebarShots(theme);
  }
  // The minimum width and the collapsed rail (dark only: the layout is the point).
  await sidebar.bridge('sidebar.setWidth', { width: 200 });
  await sleep(700);
  await sidebar.shot('sidebar-dark-200');
  await sidebar.bridge('sidebar.setWidth', { width: 264 });
  await sidebar.bridge('sidebar.setCollapsed', { collapsed: true });
  await sidebar.until(`document.documentElement.hasAttribute('data-rail')`);
  await sleep(700);
  await sidebar.shot('sidebar-dark-rail');
  await sidebar.shot('sidebar-dark-rail@2x', { x: 0, y: 0, width: await sidebar.js('innerWidth'), height: 420, scale: 2 });
  await setTheme('light');
  await sidebar.shot('sidebar-light-rail');
  await sidebar.bridge('sidebar.setCollapsed', { collapsed: false });
  await sidebar.until(`!document.documentElement.hasAttribute('data-rail')`);
  await sleep(500);
}

// ---------------------------------------------------------------------------------------------- menus, popovers
if (sets.has('menus')) {
  for (const theme of ['light', 'dark']) {
    await setTheme(theme);
    const open = async (name, how) => {
      try {
        if ((await how()) === false) return console.log(`skip  ${name}`);
        await sleep(450);
        await sidebar.shot(`menu-${name}-${theme}`);
      } catch (e) {
        console.log(`FAIL  menu ${name}: ${String(e).slice(0, 160)}`);
      }
      await escape();
      await sleep(200);
    };
    await open('main', () => sidebar.click('.nav [aria-label="Menu"], .nav [aria-haspopup="menu"]:last-of-type'));
    await open('tab', () => sidebar.rightClick('.row:not(.cell, .newrow, .gh) .tab.active'));
    await open('group', () => sidebar.rightClick('.row.gh [data-key]'));
    await open('profile', () => sidebar.click('.footer .profile'));
    await open('ambient', () => sidebar.click('.footer .amb-x'));
    await open('stash', () => sidebar.click('.footer [data-stash]'));
    await open('shields', () => sidebar.click('.nav [aria-label^="Shields"], .nav .shields'));
    await open('omnibox', async () => {
      if (!(await sidebar.click('.address input, input[aria-label*="ddress"]'))) return false;
      await sidebar.send('Input.insertText', { text: 've' });
    });
  }
}

// ---------------------------------------------------------------------------------------------- internal pages
const PAGES = ['settings', 'history', 'bookmarks', 'downloads', 'vault', 'profiles'];
if (sets.has('pages')) {
  for (const theme of ['light', 'dark']) {
    await setTheme(theme);
    for (const name of PAGES) {
      try {
        const page = await openTab(`veyra://${name}/`);
        await page.shot(`page-${name}-${theme}`);
        if (name === 'settings') {
          for (const section of ['appearance', 'sounds', 'newtab', 'privacy']) {
            await page.js(`location.hash = ''; history.replaceState(null, '', 'veyra://settings/${section}'); dispatchEvent(new PopStateEvent('popstate'))`);
            await sleep(500);
            await page.shot(`page-settings-${section}-${theme}`);
          }
        }
        page.close();
        await sidebar.bridge('tabs.close', { id: (await tabIds()).at(-1) });
      } catch (e) {
        console.log(`FAIL  page ${name}: ${String(e).slice(0, 160)}`);
      }
    }
    // An error page (the demo server knows no such host name).
    try {
      const page = await openTab('http://veyra-design-shots.invalid/', 'veyra://error');
      await page.shot(`page-error-${theme}`);
      page.close();
      await sidebar.bridge('tabs.close', { id: (await tabIds()).at(-1) });
    } catch (e) {
      console.log(`FAIL  page error: ${String(e).slice(0, 160)}`);
    }
  }
}

// ---------------------------------------------------------------------------------------------- new tab page
if (sets.has('newtab')) {
  for (const theme of ['light', 'dark']) {
    await setTheme(theme);
    await sidebar.bridge('tabs.new', {});
    const page = await Page.open((t) => t.url.startsWith('veyra://newtab'));
    await page.until(`document.readyState === 'complete'`);
    await sleep(1500);
    await page.shot(`newtab-${theme}`);
    page.close();
    await sidebar.bridge('tabs.close', { id: (await tabIds()).at(-1) });
    await sleep(300);
  }
}

// ---------------------------------------------------------------------------------------------- private window
if (sets.has('private')) {
  await setTheme('dark');
  const before = new Set((await targets()).map((t) => t.id));
  await sidebar.bridge('window.newPrivate', {});
  await sleep(2500);
  try {
    const fresh = (t) => !before.has(t.id);
    const side = await Page.open((t) => fresh(t) && t.url.startsWith('veyra://ui/'));
    await side.until(`!!document.querySelector('.tabs')`);
    await sleep(800);
    await side.shot('private-sidebar-dark');
    const ntp = await Page.open((t) => fresh(t) && t.url.startsWith('veyra://newtab'));
    await ntp.shot('private-newtab-dark');
    await setTheme('light');
    await sleep(500);
    await side.shot('private-sidebar-light');
    await ntp.shot('private-newtab-light');
    await side.bridge('window.close', {});
    side.close();
    ntp.close();
  } catch (e) {
    console.log(`FAIL  private: ${String(e).slice(0, 200)}`);
  }
}

sidebar.close();
console.log('done');
process.exit(0);
