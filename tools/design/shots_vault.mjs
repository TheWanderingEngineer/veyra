// Design screenshots of the command palette, the find bar and the Vault page (tools/design/shots_vault.ps1 starts the
// browser on a fresh temp profile and the Vite dev server of this checkout on 127.0.0.1:5183):
//   node shots_vault.mjs <cdp port> <out dir> <tag> [sets] [themes]
// [sets]: palette, vault, states, dialogs, aurora, narrow, findbar. The palette is the real overlay window (opened
// with palette.open through the sidebar's bridge, captured through its own CDP target). The Vault page and the find
// bar run their dev mocks in ordinary tabs of the dev server (no bridge there, so their mocks answer). Every input
// goes through CDP to the test browser; nothing here touches the desktop.
import { mkdirSync, writeFileSync } from 'node:fs';

const [port, outDir, tag = 'shot', setsArg = 'palette,vault,states,dialogs,aurora,narrow,findbar', themesArg = 'light,dark'] = process.argv.slice(2);
const sets = new Set(setsArg.split(','));
const themes = themesArg.split(',');
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const DEV = 'http://127.0.0.1:5183';
mkdirSync(outDir, { recursive: true });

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
      const r = await this.send('Page.captureScreenshot', { format: 'png', ...(clip ? { clip: { scale: 1, ...clip } } : {}) });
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
  async click(selector, button = 'left', mods = 0) {
    const r = await this.rect(selector);
    if (!r) {
      console.log(`miss  ${selector}`);
      return false;
    }
    const at = { x: r.x + Math.min(r.width / 2, 40), y: r.y + Math.min(r.height / 2, 40), button, clickCount: 1, modifiers: mods };
    await this.send('Input.dispatchMouseEvent', { type: 'mouseMoved', ...at });
    await this.send('Input.dispatchMouseEvent', { type: 'mousePressed', ...at });
    await this.send('Input.dispatchMouseEvent', { type: 'mouseReleased', ...at });
    await sleep(450);
    return true;
  }
  /** Clicks the first element matching |selector| whose text includes |text|. */
  async clickText(selector, text) {
    const ok = await this.js(`(() => { const e = [...document.querySelectorAll(${JSON.stringify(selector)})].find((x) => x.textContent.includes(${JSON.stringify(text)}));
      if (!e) return false; e.setAttribute('data-shot', '1'); return true; })()`);
    if (!ok) {
      console.log(`miss  ${selector} "${text}"`);
      return false;
    }
    const r = await this.click('[data-shot="1"]');
    await this.js(`document.querySelector('[data-shot="1"]')?.removeAttribute('data-shot')`).catch(() => {});
    return r;
  }
  key(key, code = key, vk = 0, modifiers = 0, text = undefined) {
    return this.send('Input.dispatchKeyEvent', { type: 'keyDown', key, code, windowsVirtualKeyCode: vk, modifiers, ...(text ? { text } : {}) }).then(() =>
      this.send('Input.dispatchKeyEvent', { type: 'keyUp', key, code, windowsVirtualKeyCode: vk, modifiers }),
    );
  }
  size(width, height, scale = 1) {
    return this.send('Emulation.setDeviceMetricsOverride', { width, height, deviceScaleFactor: scale, mobile: false });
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
let last = null;
async function openTab(url, match = url) {
  if (last) {
    last.close();
    const ids = await tabIds();
    if (ids.length > 1) await sidebar.bridge('tabs.close', { id: ids.at(-1) });
    last = null;
  }
  const before = new Set((await targets()).map((t) => t.id));
  await sidebar.bridge('tabs.new', { url });
  const p = await Page.open((t) => !before.has(t.id) && t.url.startsWith(match));
  await p.until(`document.readyState === 'complete'`);
  await sleep(1200);
  last = p;
  return p;
}
const away = (p) => p.move(2, 2).then(() => sleep(250));

// ---------------------------------------------------------------------------------------------- palette
async function palette(mode = 'all') {
  await sidebar.bridge('palette.open', { mode });
  const p = await Page.open((t) => t.url.startsWith('veyra://palette/'));
  await p.until(`document.querySelectorAll('[role=option]').length > 1 || !!document.querySelector('.key-row')`);
  await sleep(600);
  await p.js(`document.getElementById('palette-input')?.focus()`);
  return p;
}
async function typeIn(p, text) {
  await p.js(`(() => { const i = document.getElementById('palette-input'); i.value = ${JSON.stringify(text)}; i.dispatchEvent(new Event('input', { bubbles: true })); })()`);
  await sleep(700);
}
async function closePalette(p) {
  // The page goes away while it handles the call: its reply never comes, so do not wait for it.
  void p.bridge('palette.close').catch(() => {});
  await sleep(600);
  p.close();
  await sleep(300);
}
async function paletteSet(prefix) {
  let p = await palette();
  await p.shot(`${prefix}-all`);
  await p.key('ArrowDown', 'ArrowDown', 40);
  await p.key('ArrowDown', 'ArrowDown', 40);
  await sleep(250);
  await p.shot(`${prefix}-all-sel3`);
  const r = await p.rect('li[aria-selected="false"]:nth-child(5)');
  if (r) {
    await p.move(r.x + 40, r.y + r.height / 2);
    await sleep(250);
  }
  await typeIn(p, 'theme');
  await p.shot(`${prefix}-query`);
  await typeIn(p, '@');
  await p.shot(`${prefix}-tabs`);
  await typeIn(p, 'qqqzzz');
  await p.shot(`${prefix}-none`);
  await typeIn(p, '?');
  await p.shot(`${prefix}-ai`);
  await closePalette(p);
  p = await palette('keys');
  await p.shot(`${prefix}-keys`);
  await closePalette(p);
}

if (sets.has('palette')) {
  for (const theme of themes) {
    await setPref('appearance.theme', theme);
    await paletteSet(`palette-${theme}`);
  }
  if (sets.has('aurora')) {
    await setPref('appearance.finish', 'aurora');
    await setPref('appearance.aurora.glass', 100);
    for (const theme of themes) {
      await setPref('appearance.theme', theme);
      const p = await palette();
      await p.key('ArrowDown', 'ArrowDown', 40);
      await sleep(250);
      await p.shot(`palette-aurora-${theme}`);
      await closePalette(p);
    }
    await setPref('appearance.finish', 'matte');
  }
  await setPref('appearance.theme', 'light');
}

// The palette window as the screen shows it (its corners and edge over the browser window): reads the pixels of the
// window's own rectangle plus a 12 px margin (no input).
if (sets.has('screen')) {
  const { execFileSync } = await import('node:child_process');
  for (const theme of themes) {
    await setPref('appearance.theme', theme);
    const p = await palette();
    await sleep(400);
    const b = await p.js('({ left: screenX, top: screenY, width: outerWidth, height: outerHeight })');
    const dpr = await p.js('devicePixelRatio');
    if (b) {
      const [x, y, w, h] = [b.left, b.top, b.width, b.height].map((v) => Math.round(v * dpr));
      const out = `${outDir}/${tag}-palette-screen-${theme}.png`;
      const ps = `Add-Type -AssemblyName System.Drawing; $b = New-Object System.Drawing.Bitmap ${w + 24}, ${h + 24};
        $g = [System.Drawing.Graphics]::FromImage($b); $g.CopyFromScreen(${x - 12}, ${y - 12}, 0, 0, $b.Size); $b.Save('${out}'); $g.Dispose(); $b.Dispose()`;
      execFileSync('powershell', ['-NoProfile', '-Command', ps]);
      console.log(`shot  ${out} (${JSON.stringify(b)} dpr ${dpr})`);
    } else console.log('FAIL  palette window bounds');
    await closePalette(p);
  }
}

// ---------------------------------------------------------------------------------------------- vault (dev mock)
async function vault(query = '', hash = '', theme = 'light', finish = '') {
  const qs = new URLSearchParams({ theme });
  if (query) qs.set('vault', query);
  if (finish) qs.set('finish', finish);
  const p = await openTab(`${DEV}/vault.html?${qs}${hash}`, `${DEV}/vault.html`);
  if (finish === 'aurora') await p.js(`document.documentElement.setAttribute('data-fx-glass', '100')`);
  await p.until(`!!document.querySelector('.content')`, 10000);
  await sleep(1200);
  await p.js(`document.querySelector('.mock')?.remove()`).catch(() => {});
  return p;
}
const esc = (p) => p.key('Escape', 'Escape', 27);

if (sets.has('vault')) {
  for (const theme of themes) {
    let p = await vault('', '', theme);
    await p.hover('.pin');
    await p.shot(`vault-${theme}-home`);
    p = await vault('', '#/files', theme);
    await p.hover('.vcard:nth-child(3)');
    await p.shot(`vault-${theme}-files-grid`);
    await p.click('.vcard:nth-child(2)');
    await p.click('.vcard:nth-child(4)', 'left', 2);
    await away(p);
    await p.shot(`vault-${theme}-files-selection`);
    await p.click('[aria-label="Details"]');
    await sleep(500);
    await p.click('.vcard:nth-child(4)');
    await sleep(600);
    await p.shot(`vault-${theme}-details`);
    await p.click('[aria-label="List"]');
    await sleep(500);
    await p.hover('.lrow:nth-child(6)');
    await p.shot(`vault-${theme}-list`);
    await p.click('[aria-label="Grid"]');
    await p.click('[aria-label="Details"]');
    await sleep(300);
    // A folder: crumbs.
    await p.js(`(() => { const c = [...document.querySelectorAll('.vcard')].find((x) => x.querySelector('.k-folder')); c && c.dispatchEvent(new MouseEvent('dblclick', { bubbles: true })); })()`);
    await sleep(1200);
    await away(p);
    await p.shot(`vault-${theme}-folder`);
    // Context menu.
    p = await vault('', '#/files', theme);
    const r = await p.rect('.vcard:nth-child(3)');
    if (r) {
      const at = { x: r.x + 60, y: r.y + 60, button: 'right', clickCount: 1 };
      await p.send('Input.dispatchMouseEvent', { type: 'mouseMoved', ...at });
      await p.send('Input.dispatchMouseEvent', { type: 'mousePressed', ...at });
      await p.send('Input.dispatchMouseEvent', { type: 'mouseReleased', ...at });
      await sleep(600);
      await p.hover('.vmenu button:nth-child(3)');
      await p.shot(`vault-${theme}-menu`);
      await esc(p);
    }
    // Sort menu and the search field with a #tag suggestion.
    await p.click('[aria-label^="Sort"]');
    await sleep(400);
    await p.shot(`vault-${theme}-sort`);
    await esc(p);
    await p.click('.search input');
    await p.js(`(() => { const i = document.querySelector('.search input'); i.focus(); })()`);
    await p.send('Input.insertText', { text: '#t' });
    await sleep(900);
    await p.shot(`vault-${theme}-search`);
    // Quick look.
    p = await vault('', '#/recent', theme);
    await p.click('.vcard:nth-child(1)');
    await p.key(' ', 'Space', 32, 0, ' ');
    await sleep(900);
    await p.shot(`vault-${theme}-quicklook`);
    await esc(p);
    // Transfers: download two files.
    p = await vault('', '#/files', theme);
    await p.js(`document.querySelector('.tray .head')?.click()`);
    await sleep(800);
    await p.shot(`vault-${theme}-transfers`);
  }
}

if (sets.has('dialogs')) {
  for (const theme of themes) {
    let p = await vault('', '#/files', theme);
    await p.click('.vcard:nth-child(3)');
    await p.click('.vcard:nth-child(3)', 'right');
    await p.clickText('.vmenu button', 'Tags');
    await sleep(700);
    await p.shot(`vault-${theme}-dlg-tags`);
    await esc(p);
    await sleep(300);
    await p.click('.vcard:nth-child(3)', 'right');
    await p.clickText('.vmenu button', 'Move to');
    await sleep(900);
    await p.shot(`vault-${theme}-dlg-move`);
    await esc(p);
    await sleep(300);
    await p.click('.new');
    await sleep(300);
    await p.shot(`vault-${theme}-newmenu`);
    await p.clickText('.vmenu button', 'Link');
    await sleep(600);
    await p.shot(`vault-${theme}-dlg-link`);
    await esc(p);
    p = await vault('', '#/trash', theme);
    await p.click('.vcard:nth-child(1)');
    await p.key('Delete', 'Delete', 46);
    await sleep(700);
    await p.shot(`vault-${theme}-dlg-confirm`);
    await esc(p);
    p = await vault('', '#/files', theme);
    await p.click('.new');
    await p.clickText('.vmenu button', 'Note');
    await sleep(900);
    await p.shot(`vault-${theme}-note`);
  }
}

if (sets.has('states')) {
  for (const theme of themes) {
    for (const s of ['empty', 'signed_out', 'unavailable', 'private', 'error', 'down', 'offline', 'full']) {
      const p = await vault(s, s === 'empty' ? '#/files' : '', theme);
      await p.shot(`vault-${theme}-state-${s}`);
    }
    const p = await vault('loading', '#/files', theme);
    await p.shot(`vault-${theme}-state-loading`);
    const q = await vault('', '#/trash', theme);
    await q.shot(`vault-${theme}-trash`);
    const c = await vault('', '#/collections', theme);
    await c.shot(`vault-${theme}-collections`);
  }
}

if (sets.has('aurora') && sets.has('vault')) {
  for (const theme of themes) {
    let p = await vault('', '', theme, 'aurora');
    await p.shot(`vault-aurora-${theme}-home`);
    p = await vault('', '#/files', theme, 'aurora');
    await p.click('.vcard:nth-child(2)');
    await p.click('[aria-label="Details"]');
    await sleep(600);
    await p.click('.vcard:nth-child(3)', 'right');
    await p.shot(`vault-aurora-${theme}-files`);
    await esc(p);
    await p.click('[aria-label="Details"]');
    await p.click('.vcard:nth-child(3)', 'right');
    await p.clickText('.vmenu button', 'Tags');
    await sleep(700);
    await p.shot(`vault-aurora-${theme}-dialog`);
    await esc(p);
    p = await vault('signed_out', '', theme, 'aurora');
    await p.shot(`vault-aurora-${theme}-signed_out`);
  }
}

if (sets.has('narrow')) {
  for (const [w, h] of [
    [820, 760],
    [520, 760],
  ]) {
    let p = await vault('', '#/files', 'light');
    await p.size(w, h);
    await sleep(800);
    await p.shot(`vault-narrow${w}-files`);
    p = await vault('', '', 'dark');
    await p.size(w, h);
    await sleep(800);
    await p.shot(`vault-narrow${w}-home-dark`);
  }
}

// ---------------------------------------------------------------------------------------------- find bar (dev mock)
if (sets.has('findbar')) {
  for (const theme of themes) {
    const p = await openTab(`${DEV}/findbar.html`, `${DEV}/findbar.html`);
    await p.size(360, 44, 2);
    await p.js(`document.documentElement.dataset.theme = ${JSON.stringify(theme)}`);
    await sleep(500);
    await p.shot(`findbar-${theme}`);
    await p.hover('button[aria-label="Next match"]');
    await p.shot(`findbar-${theme}-hover`);
    await p.js(`(() => { const i = document.querySelector('input'); i.value = 'qqzz'; i.dispatchEvent(new Event('input', { bubbles: true })); })()`);
    await sleep(300);
    await p.shot(`findbar-${theme}-typed`);
    await p.js(`(() => { const i = document.querySelector('input'); i.value = ''; i.dispatchEvent(new Event('input', { bubbles: true })); })()`);
    await sleep(300);
    await p.shot(`findbar-${theme}-empty`);
    for (const f of ['aurora']) {
      await p.js(`(() => { const r = document.documentElement; r.dataset.finish = '${f}'; r.setAttribute('data-fx-glass', '100');
        if (!document.getElementById('veyra-finish')) document.head.insertAdjacentHTML('beforeend', '<link id="veyra-finish" rel="stylesheet" href="/finish.css">'); })()`);
      await sleep(600);
      await p.shot(`findbar-${theme}-${f}`);
    }
  }
}

last?.close();
sidebar.close();
console.log('done');
process.exit(0);
