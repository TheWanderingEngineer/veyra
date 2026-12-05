// Design screenshots of veyra://settings/ over the test-only CDP port (tools/design/shots_settings.ps1 starts a test
// build on a fresh temp profile):
//   node shots_settings.mjs <cdp port> <out dir> <tag> [sets] [themes] [only]
// [sets] is a comma list of sections, states, dialogs, narrow, aurora, private; [themes] light,dark; [only] a comma
// list of section ids (empty: all). Files are <tag>-<what>-<theme>.png. Nothing here touches the desktop: the page
// is driven through the bridge and CDP only.
import { mkdirSync, writeFileSync } from 'node:fs';

const [port, outDir, tag = 'shot', setsArg = 'sections,states,dialogs,narrow,aurora,private', themesArg = 'light,dark', onlyArg = ''] =
  process.argv.slice(2);
const sets = new Set(setsArg.split(','));
const themes = themesArg.split(',').filter(Boolean);
const only = new Set(onlyArg.split(',').filter(Boolean));
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
mkdirSync(outDir, { recursive: true });

const SECTIONS = ['profiles', 'sync', 'vault', 'appearance', 'search', 'default', 'startup', 'newtab', 'privacy', 'passwords',
  'shields', 'ambient', 'sounds', 'downloads', 'memory', 'updates', 'system', 'about'].filter((s) => !only.size || only.has(s));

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
  async shot(name, opts = {}) {
    try {
      const params = { format: 'png' };
      if (opts.full) {
        const h = await this.js('Math.max(document.documentElement.scrollHeight, innerHeight)');
        const w = await this.js('innerWidth');
        Object.assign(params, { captureBeyondViewport: true, clip: { x: 0, y: 0, width: w, height: Math.min(h, 6000), scale: 1 } });
      } else if (opts.clip) params.clip = opts.clip;
      const r = await this.send('Page.captureScreenshot', params);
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
    await sleep(400);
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

async function openSettings(side = sidebar) {
  const before = new Set((await targets()).map((t) => t.id));
  await side.bridge('tabs.new', { url: 'veyra://settings/' });
  const page = await Page.open((t) => !before.has(t.id) && t.url.startsWith('veyra://settings'));
  await page.until(`document.readyState === 'complete' && !!document.querySelector('.st .page')`);
  await sleep(600);
  return page;
}

const settled = `!document.querySelector('#settings-main .spinner, #settings-main [aria-busy="true"]')`;
async function go(page, id) {
  await page.js(`location.hash = '#${id}'`);
  await page.until(`document.querySelector('.st .page')?.id === '${id}'`, 4000);
  await page.until(settled, 3000);
  await page.js('scrollTo(0, 0)');
  await sleep(500);
}
const away = (page) => page.move(1, 1).then(() => sleep(250));

const page = await openSettings();

for (const theme of themes) {
  await setTheme(theme);

  if (sets.has('sections')) {
    for (const id of SECTIONS) {
      await go(page, id);
      await away(page);
      await page.shot(`${id}-${theme}`);
      const tall = await page.js('document.documentElement.scrollHeight > innerHeight + 4');
      if (tall) await page.shot(`${id}-${theme}-full`, { full: true });
    }
  }

  if (sets.has('site')) {
    // The site settings route (veyra://settings/site/), then back to the sections.
    await page.js(`history.pushState(null, '', '/site/'); dispatchEvent(new Event('veyra:route'))`);
    await sleep(1200);
    await away(page);
    await page.shot(`site-${theme}`);
    await page.js(`history.pushState(null, '', '/#privacy'); dispatchEvent(new Event('veyra:route'))`);
    await page.until(`!!document.querySelector('.st .page')`, 4000);
    await sleep(500);
  }

  if (sets.has('states')) {
    await go(page, 'privacy');
    // Hover on a navigation row and a button; focus ring on a button; the search with results.
    await page.hover('nav a.item:not(.current)');
    await page.shot(`state-navhover-${theme}`, { clip: { x: 0, y: 0, width: 760, height: 520, scale: 2 } });
    await page.hover('#clear-history .button');
    const r = await page.rect('#clear-history');
    if (r) await page.shot(`state-buttonhover-${theme}`, { clip: { x: r.x - 20, y: r.y - 20, width: r.width + 40, height: r.height + 40, scale: 2 } });
    await away(page);
    await page.js(`document.querySelector('#clear-history .button')?.focus({ focusVisible: true })`);
    await page.key('Tab', 'Tab', 9);
    await page.key('Tab', 'Tab', 9);
    await page.key('Shift', 'ShiftLeft', 16);
    await sleep(200);
    await page.shot(`state-focus-${theme}`);
    await page.js(`document.activeElement?.blur()`);
    await page.click('#settings-search');
    await page.send('Input.insertText', { text: 'cookie' });
    await sleep(900);
    await page.shot(`state-search-${theme}`);
    await page.js(`(() => { const i = document.getElementById('settings-search'); i.value = 'zzzq'; i.dispatchEvent(new Event('input', { bubbles: true })); })()`);
    await sleep(500);
    await page.shot(`state-search-empty-${theme}`);
    await page.key('Escape', 'Escape', 27);
    await page.js(`document.activeElement?.blur()`);
    await sleep(300);
  }

  if (sets.has('dialogs')) {
    const dialog = async (name, section, selector) => {
      await go(page, section);
      if (!(await page.click(selector))) return console.log(`skip  dialog ${name}`);
      await page.until(`!!document.querySelector('dialog[open]')`, 3000);
      await sleep(500);
      await away(page);
      await page.shot(`dialog-${name}-${theme}`);
      await page.key('Escape', 'Escape', 27);
      await sleep(400);
    };
    await dialog('clear', 'privacy', '#clear-history .button');
    await dialog('cleardata', 'privacy', '#clear-data .button');
    await dialog('sync', 'sync', '.button.primary');
    await dialog('pwadd', 'passwords', '#passwords-list + .card .toolbar .button');
    await dialog('pwguide', 'passwords', '#passwords-import-guide .button');
  }

  if (sets.has('narrow')) {
    await page.send('Emulation.setDeviceMetricsOverride', { width: 640, height: 900, deviceScaleFactor: 1, mobile: false });
    await sleep(500);
    for (const id of ['appearance', 'privacy']) {
      await go(page, id);
      await page.shot(`narrow-${id}-${theme}`);
    }
    await page.send('Emulation.clearDeviceMetricsOverride');
    await sleep(500);
  }
}

if (sets.has('aurora')) {
  await setPref('appearance.finish', 'aurora');
  await setPref('appearance.aurora.glass', 100);
  for (const theme of themes) {
    await setTheme(theme);
    for (const id of ['appearance', 'privacy', 'passwords'].filter((s) => !only.size || only.has(s))) {
      await go(page, id);
      await away(page);
      await page.shot(`aurora-${id}-${theme}`);
    }
    await go(page, 'privacy');
    if (await page.click('#clear-history .button')) {
      await sleep(600);
      await away(page);
      await page.shot(`aurora-dialog-${theme}`);
      await page.key('Escape', 'Escape', 27);
      await sleep(300);
    }
  }
  for (const finish of ['glossy', 'frosted', 'satin', 'paper']) {
    await setPref('appearance.finish', finish);
    await setTheme('light');
    await go(page, 'appearance');
    await page.shot(`finish-${finish}-light`);
    await setTheme('dark');
    await page.shot(`finish-${finish}-dark`);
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
    const p = await openSettings(side);
    await go(p, 'appearance');
    await p.shot('private-appearance-dark');
    await setTheme('light');
    await sleep(500);
    await p.shot('private-appearance-light');
    await side.bridge('window.close', {});
    p.close();
    side.close();
  } catch (e) {
    console.log(`FAIL  private: ${String(e).slice(0, 200)}`);
  }
}

page.close();
sidebar.close();
console.log('done');
process.exit(0);
