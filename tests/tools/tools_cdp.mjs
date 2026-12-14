// Driver of tests/tools/tools_e2e.ps1 and tools_e2e_mac.sh. Phases (one browser run can do several, in order):
//   node tools_cdp.mjs <port> <fixtureBase> <browserPid> <shotsDir|-> <phase>[,<phase>...]
//   ext        EXT-011: the extension button's menu with tests/fixtures/extensions/menu_options (header, Options,
//              Manage extension, site access on www.example.com, keyboard, Remove: Cancel then Remove in Chromium's
//              own dialog, answered by confirm_dialog.ps1 through the dialog's own message queue)
//              (macOS: Remove is not checked, Chromium's dialog there is not answered by this test)
//   noext      no extension row, the menu's commands answer 404/409 (macOS with --veyra-alloy-tabs: no extensions)
//   intent     UI-023: Settings search "Best matches" (jump + flash, an action runs, Arabic) and the palette
//   downloads  DL-008/DL-009: categories from signatures, chips with counts, Today section, search (English, Arabic,
//              category words), group by site, keyboard
//   pill       UPD-001: the sidebar's Update pill and Settings > Updates "Update now" (installed test copy), then
//              a click on the pill (the browser restarts into the staged version)
// Prints "PASS|FAIL <what>" lines; exits 1 on any failure. Drives the pages' own bridge and DOM over a test-only CDP
// port (and, on Windows, posts one key to Chromium's remove dialog of this test browser); no desktop input.
import { spawnSync } from 'node:child_process';
import { mkdirSync, writeFileSync } from 'node:fs';
import { dirname, join } from 'node:path';
import { fileURLToPath } from 'node:url';

const [port, fixture, browserPid, shotsArg, phaseList] = process.argv.slice(2);
const shotsDir = shotsArg && shotsArg !== '-' ? shotsArg : '';
const phases = (phaseList ?? '').split(',').filter(Boolean);
const here = dirname(fileURLToPath(import.meta.url));
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const os = process.platform === 'darwin' ? 'mac' : 'win';
let failed = 0;
const check = (ok, what, detail = '') => {
  console.log(`${ok ? 'PASS' : 'FAIL'}  ${what}${!ok && detail ? ` (${detail})` : ''}`);
  if (!ok) failed++;
  return ok;
};
if (shotsDir) mkdirSync(shotsDir, { recursive: true });
// Never hang a test run: everything here takes about two minutes.
setTimeout(() => {
  console.log('FAIL  driver watchdog: still running after 10 minutes');
  process.exit(1);
}, 600000).unref();

const targets = async () => {
  try {
    return await (await fetch(`http://127.0.0.1:${port}/json/list`)).json();
  } catch {
    return [];
  }
};
async function waitTarget(pick, ms = 30000) {
  for (let waited = 0; waited < ms; waited += 300) {
    const t = (await targets()).find((x) => x.type === 'page' && pick(x.url));
    if (t) return t;
    await sleep(300);
  }
  return null;
}

async function attach(name, pick, ms = 45000) {
  const t = await waitTarget(pick, ms);
  if (!t) throw new Error(`${name}: no matching page`);
  const ws = new WebSocket(t.webSocketDebuggerUrl);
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
  // A page that closes (the palette closes when its window loses activation) fails its calls instead of hanging.
  let closed = false;
  ws.onclose = () => {
    closed = true;
    for (const p of pending.values()) p.rej(new Error(`${name}: page closed`));
    pending.clear();
  };
  const send = (method, params = {}) =>
    new Promise((res, rej) => {
      if (closed) return rej(new Error(`${name}: page closed`));
      const id = ++seq;
      const timer = setTimeout(() => {
        if (pending.delete(id)) rej(new Error(`${name}: ${method} timed out`));
      }, 30000);
      pending.set(id, { res: (v) => (clearTimeout(timer), res(v)), rej: (e) => (clearTimeout(timer), rej(e)) });
      ws.send(JSON.stringify({ id, method, params }));
    });
  const js = async (expression) => {
    const r = await send('Runtime.evaluate', { expression, awaitPromise: true, returnByValue: true, userGesture: true });
    if (r.exceptionDetails) throw new Error(`${name}: ${JSON.stringify(r.exceptionDetails).slice(0, 300)}`);
    return r.result.value;
  };
  const call = (cmd, args = {}) =>
    js(`new Promise((res) => window.cefQuery({ request: JSON.stringify({ v: 1, cmd: ${JSON.stringify(cmd)}, args: ${JSON.stringify(args)} }),
      persistent: false, onSuccess: (r) => res(JSON.parse(r)), onFailure: (c, m) => res({ error: c, message: m }) }))`);
  const until = async (fn, wait = 15000) => {
    for (let waited = 0; waited < wait; waited += 250) {
      try {
        if (await fn()) return true;
      } catch {
        /* Navigating or not there yet. */
      }
      await sleep(250);
    }
    return false;
  };
  const key = async (k, code, keyCode, modifiers = 0) => {
    await send('Input.dispatchKeyEvent', { type: 'rawKeyDown', key: k, code, windowsVirtualKeyCode: keyCode, nativeVirtualKeyCode: keyCode, modifiers });
    await send('Input.dispatchKeyEvent', { type: 'keyUp', key: k, code, windowsVirtualKeyCode: keyCode, nativeVirtualKeyCode: keyCode, modifiers });
  };
  const shot = async (file) => {
    if (!shotsDir) return;
    await sleep(400);
    const r = await send('Page.captureScreenshot', { format: 'png' });
    writeFileSync(join(shotsDir, `${os}-${file}`), Buffer.from(r.data, 'base64'));
    console.log(`      screenshot ${os}-${file}`);
  };
  // Types into a field the way the page sees typing: value, then an input event.
  const type = (selector, value) =>
    js(`(() => { const el = document.querySelector(${JSON.stringify(selector)}); if (!el) return false; el.focus();
      el.value = ${JSON.stringify(value)}; el.dispatchEvent(new Event('input', { bubbles: true })); return true; })()`);
  const click = (selector) =>
    js(`(() => { const el = document.querySelector(${JSON.stringify(selector)}); if (!el) return false; el.click(); return true; })()`);
  return { name, js, call, until, key, shot, type, click, send, close: () => ws.close() };
}

const side = await attach('sidebar', (u) => u.startsWith('veyra://ui'));

// ------------------------------------------------------------------ EXT-011: the extension menu

const EXT_NAME = 'Veyra Menu Fixture';
const EXT_BUTTON = `[role="toolbar"][aria-label="Extensions"] > button[aria-label^="${EXT_NAME}"]`;
const MENU = '[data-extension-menu]';
const openMenu = async () => {
  await side.js(`(() => { const b = document.querySelector(${JSON.stringify(EXT_BUTTON)}); b.focus();
    b.dispatchEvent(new MouseEvent('contextmenu', { bubbles: true, cancelable: true, button: 2 })); })()`);
  return side.until(() => side.js(`!!document.querySelector('${MENU}')`), 8000);
};
const menuGone = () => side.until(() => side.js(`!document.querySelector('${MENU}')`), 8000);
const siteRows = () => side.js(`[...document.querySelectorAll('${MENU} [data-site]')].map((b) => b.dataset.site + (b.getAttribute('aria-checked') === 'true' ? '*' : ''))`);
function answerDialog(keyName) {
  const r = spawnSync('powershell', ['-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', join(here, 'confirm_dialog.ps1'), '-BrowserPid', browserPid, '-Key', keyName], {
    encoding: 'utf8',
  });
  return { ok: r.status === 0, out: (r.stdout || '').trim() };
}

async function extPhase() {
  console.log('== extension menu (EXT-011)');
  // Chromium writes the profile's extension list a little after start: ask again until the button is there.
  const found = await side.until(async () => {
    await side.call('extensions.refresh');
    return side.js(`!!document.querySelector(${JSON.stringify(EXT_BUTTON)})`);
  }, 45000);
  if (!check(found, 'the test extension has its button in the sidebar')) return;

  check(await openMenu(), 'right-click on the button opens its menu');
  const head = await side.js(`document.querySelector('${MENU} .head')?.textContent.trim()`);
  check(head === EXT_NAME, 'the menu starts with the extension name', head);
  const acts = await side.js(`[...document.querySelectorAll('${MENU} [data-act]')].map((b) => b.dataset.act).join(',')`);
  check(acts === 'options,manage,remove', 'Options, Manage extension, Remove from Veyra…', acts);
  check(await side.js(`document.querySelector('${MENU}').contains(document.activeElement) && document.activeElement.dataset.act === 'options'`), 'keyboard focus is on the first item');
  check(await side.until(async () => (await siteRows()).length === 2, 8000), 'site access on a page that is not a website: "When you click it" and "On all sites"', JSON.stringify(await siteRows()));
  await side.shot('extmenu-newtab.png');
  await side.key('ArrowDown', 'ArrowDown', 40);
  const second = await side.js(`document.activeElement?.getAttribute('role')`);
  check(second === 'menuitemradio', 'Down moves to the next item', second);
  await side.key('Escape', 'Escape', 27);
  check(await menuGone(), 'Esc closes the menu');
  check(await side.js(`document.activeElement?.matches(${JSON.stringify(EXT_BUTTON)})`), 'focus goes back to the extension button');
  // The context menu key path: Shift+F10 on the focused button (Windows; Blink makes no contextmenu event of it
  // on macOS, which has no such key).
  if (os === 'win') {
    await side.key('F10', 'F10', 121, 8);
    const byKey = await side.until(() => side.js(`!!document.querySelector('${MENU}')`), 4000);
    check(byKey, 'Shift+F10 on the button opens the menu');
    if (byKey) {
      await side.key('Escape', 'Escape', 27);
      await menuGone();
    }
  }

  // Options: the extension's options page in a new tab; its id from there.
  await openMenu();
  await side.click(`${MENU} [data-act="options"]`);
  const options = await waitTarget((u) => /^chrome-extension:\/\/[a-p]{32}\/options\.html/.test(u), 15000);
  check(!!options, 'Options opens the options page in a tab', options?.url);
  check(await menuGone(), 'the menu closes after choosing');
  const id = options ? /^chrome-extension:\/\/([a-p]{32})/.exec(options.url)[1] : '';
  if (options) {
    const page = await attach('options', (u) => u === options.url, 5000);
    check(await page.until(() => page.js(`!!document.getElementById('fixture-options')`), 10000), 'the options page loaded');
    page.close();
  }

  // Manage extension: its details page.
  await openMenu();
  await side.click(`${MENU} [data-act="manage"]`);
  check(!!(await waitTarget((u) => u === `chrome://extensions/?id=${id}`, 15000)), 'Manage extension opens chrome://extensions/?id=<id>');

  // Site access on www.example.com (mapped to the fixture server): the extension asks for *.example.com.
  const site = `http://www.example.com:${new URL(fixture).port}/page`;
  await side.call('tabs.new', { url: site });
  await waitTarget((u) => u.startsWith('http://www.example.com'), 15000);
  await sleep(800);
  await openMenu();
  check(await side.until(async () => (await siteRows()).length === 3, 10000), 'on www.example.com: three site access choices', JSON.stringify(await siteRows()));
  const label = await side.js(`document.querySelector('${MENU} [data-site="site"]')?.textContent.trim()`);
  check(label === 'On www.example.com', 'the site choice names the site', label);
  await side.shot('extmenu-site.png');
  for (const [choice, want] of [
    ['click', (s) => s.access === 'click' && !s.onSite],
    ['site', (s) => s.onSite === true && s.access !== 'all'],
    ['all', (s) => s.access === 'all'],
  ]) {
    if (!(await side.js(`!!document.querySelector('${MENU}')`))) await openMenu();
    await side.until(async () => (await siteRows()).length === 3, 8000);
    await side.click(`${MENU} [data-site="${choice}"]`);
    let s = null;
    const ok = await side.until(async () => want((s = await side.call('extensions.siteAccess', { id }))), 10000);
    check(ok, `site access set to "${choice}" through Chromium`, JSON.stringify(s));
    check(await side.until(async () => (await siteRows()).some((r) => r === `${choice}*`), 6000), `the menu shows "${choice}" checked`, JSON.stringify(await siteRows()));
  }
  await side.key('Escape', 'Escape', 27);
  await menuGone();

  // Remove from Veyra…: Chromium's own dialog asks. Cancel first, then Remove.
  if (os === 'win') {
    await openMenu();
    await side.click(`${MENU} [data-act="remove"]`);
    const cancel = answerDialog('Escape');
    check(cancel.ok, 'Remove: Chromium shows its "Remove …?" dialog', cancel.out);
    await sleep(1500);
    const still = await side.call('extensions.siteAccess', { id });
    check(!still.error && (await side.js(`!!document.querySelector(${JSON.stringify(EXT_BUTTON)})`)), 'Cancel keeps the extension', JSON.stringify(still));

    await openMenu();
    await side.click(`${MENU} [data-act="remove"]`);
    const confirm = answerDialog('Enter');
    check(confirm.ok, 'Remove: dialog answered with Remove', confirm.out);
    check(await side.until(() => side.js(`!document.querySelector(${JSON.stringify(EXT_BUTTON)})`), 15000), 'the button is gone from the sidebar');
    check(await side.until(() => side.js(`document.body.innerText.includes('Removed ${EXT_NAME}')`), 8000), 'a "Removed …" toast confirms');
    const gone = await side.call('extensions.siteAccess', { id });
    check(gone.error === 404, 'the extension is unknown afterwards', JSON.stringify(gone));
    await side.call('extensions.refresh');
    await sleep(1500);
    check(await side.js(`!document.querySelector(${JSON.stringify(EXT_BUTTON)})`), 'a rescan does not bring it back');
  }
}

async function noExtPhase() {
  console.log('== no extensions on this platform (KNOWN_GAPS #14)');
  await sleep(3000);
  check(await side.js(`!document.querySelector('[role="toolbar"][aria-label="Extensions"]')`), 'no extension row in the sidebar');
  const r = await side.call('extensions.siteAccess', { id: 'a'.repeat(32) });
  check(r.error === 404 || r.error === 409, 'the menu commands refuse (no extensions)', JSON.stringify(r));
}

// ------------------------------------------------------------------ UI-023: intent search

async function intentPhase() {
  console.log('== intent search (UI-023)');
  await side.call('commands.run', { id: 'settings.open' });
  const st = await attach('settings', (u) => u.startsWith('veyra://settings'), 20000);
  await st.until(() => st.js(`!!document.getElementById('settings-search')`), 15000);
  const hit = (t) => `.best .hit[data-target="${t}"]`;

  await st.type('#settings-search', 'dark mode');
  check(await st.until(() => st.js(`!!document.querySelector('${hit('setting:theme')}')`), 10000), 'Settings: "dark mode" -> Best matches: Theme');
  await st.shot('intent-settings.png');
  await st.click(hit('setting:theme'));
  check(await st.until(() => st.js(`location.hash === '#theme' && document.getElementById('settings-search').value === ''`), 8000), 'choosing it leaves the search and opens #theme');
  check(await st.until(() => st.js(`!!document.querySelector('#theme.flash')`), 8000), 'the Theme row is highlighted');

  await st.type('#settings-search', 'stop sites tracking me');
  check(await st.until(() => st.js(`!!document.querySelector('${hit('setting:shields-level')}')`), 8000), 'Settings: "stop sites tracking me" -> Shields');
  check(await st.until(() => st.js(`!!document.querySelector('.result #shields-level, .result [id="shields-level"]')`), 8000), 'the Shields row is among the results');

  await st.type('#settings-search', 'الوضع الليلي');
  check(await st.until(() => st.js(`!!document.querySelector('${hit('setting:theme')}')`), 8000), 'Settings: Arabic "الوضع الليلي" -> Theme');

  await st.type('#settings-search', 'where are my downloads');
  check(await st.until(() => st.js(`!!document.querySelector('${hit('cmd:downloads.open')}')`), 8000), 'Settings: "where are my downloads" -> the Downloads page action');
  await st.click(hit('cmd:downloads.open'));
  check(!!(await waitTarget((u) => u.startsWith('veyra://downloads'), 10000)), 'running it opens veyra://downloads/');
  st.close();

  // The palette (its own overlay window). It closes like a menu when its window loses activation, which another
  // window on a shared test machine can cause: each query gets a fresh palette, up to three tries.
  let shotTaken = false;
  for (const [q, want] of [
    ['make text bigger', 'cmd:page.zoomIn'],
    ['أين التنزيلات', 'cmd:downloads.open'],
    ['/dark mode', 'setting:theme'],
    ['clear cookies for this site', 'setting:clear-data'],
  ]) {
    let got = '';
    let ok = false;
    for (let attempt = 0; attempt < 3 && !ok; attempt++) {
      let pal = null;
      try {
        await side.call('palette.open', { mode: 'all' });
        pal = await attach('palette', (u) => u.startsWith('veyra://palette'), 10000);
        await pal.until(() => pal.js(`!!document.querySelector('input')`), 5000);
        await pal.type('input', q);
        ok = await pal.until(async () => (got = await pal.js(`document.getElementById('opt-0')?.dataset.key`)) === want, 6000);
        if (ok && !shotTaken) {
          await pal.shot('intent-palette.png');
          shotTaken = true;
        }
        await pal.call('palette.close').catch(() => {});
      } catch (e) {
        got = e instanceof Error ? e.message : String(e);
      }
      pal?.close();
      await sleep(400);
    }
    check(ok, `palette: "${q}" -> ${want} first`, got);
  }
}

// ------------------------------------------------------------------ DL-008 / DL-009: Smart Downloads

const EXPECT = {
  'report.pdf': 'documents',
  'تقرير سنوي.docx': 'documents',
  'notes.txt': 'documents',
  'photo.png': 'images',
  'mystery.bin': 'images', // PNG bytes under a .bin name: the signature decides.
  'song.mp3': 'audio',
  'clip.mp4': 'video',
  'archive.zip': 'archives',
  'data.json': 'code',
};

async function downloadsPhase() {
  console.log('== Smart Downloads (DL-008, DL-009)');
  // The files are started from the sidebar (nav.go: browser-initiated, so Chromium's "multiple automatic downloads"
  // block does not apply) while a web page's tab is active, before veyra://downloads/ opens: a navigation of that
  // page's own tab would end its event subscription (CEF cancels a page's persistent queries when its tab navigates).
  await side.call('tabs.new', { url: `${fixture}/page` });
  const web = await attach('web page', (u) => u === `${fixture}/page`, 15000);
  await web.until(() => web.js(`document.readyState === 'complete' && location.protocol === 'http:'`), 10000);
  for (const name of Object.keys(EXPECT)) {
    await side.call('nav.go', { text: `${fixture}/dl/${encodeURIComponent(name)}` });
    await sleep(700);
  }
  let items = [];
  const done = await side.until(async () => {
    items = (await side.call('downloads.list')).items ?? [];
    return Object.keys(EXPECT).every((n) => items.some((i) => i.fileName === n && i.state === 'complete'));
  }, 30000);
  check(done, 'all nine fixture files downloaded under their own names', JSON.stringify(items.map((i) => [i.fileName, i.state])));
  for (const [name, want] of Object.entries(EXPECT)) {
    const it = items.find((i) => i.fileName === name);
    check((it?.fileKind ?? it?.kind) === want, `${name}: ${want}`, JSON.stringify(it && { kind: it.kind, fileKind: it.fileKind, mime: it.mime }));
  }
  const bin = items.find((i) => i.fileName === 'mystery.bin');
  check(bin?.kind === 'other' && bin?.fileKind === 'images', 'mystery.bin: name says other, its first bytes say image', JSON.stringify(bin && { kind: bin.kind, fileKind: bin.fileKind }));

  await side.call('commands.run', { id: 'downloads.open' });
  const dl = await attach('downloads', (u) => u.startsWith('veyra://downloads'), 20000);
  const ready = await dl.until(() => dl.js(`document.querySelectorAll('main li.row').length >= 9 && !!document.querySelector('.chips')`), 15000);
  check(ready, 'the list shows the downloads with category chips');
  const count = (k) => dl.js(`document.querySelector('.chip[data-kind="${k}"] .count')?.textContent.trim()`);
  const counts = { all: '9', documents: '3', images: '2', video: '1', audio: '1', archives: '1', code: '1' };
  for (const [k, n] of Object.entries(counts)) check((await count(k)) === n, `chip ${k}: ${n}`, await count(k));
  check(await dl.js(`!document.querySelector('.chip[data-kind="other"]')`), 'no "Other" chip when nothing is other');
  check(await dl.js(`document.getElementById('sec-today')?.textContent.trim().startsWith('Today')`), 'a "Today" section');
  await dl.shot('downloads-all.png');
  const rows = () => dl.js(`document.querySelectorAll('main li.row').length`);
  await dl.click('.chip[data-kind="images"]');
  check(await dl.until(async () => (await rows()) === 2, 5000), 'the Images chip shows the two images', String(await rows()));
  check(await dl.js(`document.querySelector('.chip[data-kind="images"]').getAttribute('aria-pressed') === 'true'`), 'the chip is pressed');
  await dl.click('.chip[data-kind="images"]');
  check(await dl.until(async () => (await rows()) === 9, 5000), 'the chosen chip again: back to all');

  for (const [q, n, what] of [
    ['pdf', 1, 'file type'],
    ['تقرير', 1, 'Arabic name'],
    ['صور', 2, 'Arabic category word (images)'],
    ['music', 1, 'category word (audio)'],
    ['127.0.0.1 zip', 1, 'site and extension'],
  ]) {
    await dl.type('header input', q);
    check(await dl.until(async () => (await rows()) === n, 5000), `search "${q}": ${n} (${what})`, String(await rows()));
  }
  await dl.type('header input', 'nothing-like-this');
  check(await dl.until(() => dl.js(`document.body.innerText.includes('No downloads match')`), 5000), 'no match: a clear empty state');
  await dl.type('header input', '');
  await dl.until(async () => (await rows()) === 9, 5000);

  await dl.click('[data-by-site]');
  check(await dl.until(() => dl.js(`[...document.querySelectorAll('.group h2')].some((h) => h.textContent.trim().startsWith('127.0.0.1'))`), 5000), 'Group by site: a 127.0.0.1 section');
  await dl.shot('downloads-by-site.png');
  await dl.click('[data-by-site]');

  await dl.js(`document.querySelector('header input').focus()`);
  await dl.key('ArrowDown', 'ArrowDown', 40);
  check(await dl.js(`document.activeElement?.matches('li.row')`), 'Down from the search field moves into the list');
  const firstId = await dl.js(`document.activeElement?.dataset.id`);
  await dl.key('ArrowDown', 'ArrowDown', 40);
  check(await dl.js(`document.activeElement?.matches('li.row') && document.activeElement.dataset.id !== ${JSON.stringify(firstId)}`), 'Down again: the next row');
  await dl.key('ArrowUp', 'ArrowUp', 38);
  await dl.key('ArrowUp', 'ArrowUp', 38);
  check(await dl.js(`document.activeElement?.matches('header input')`), 'Up from the first row: back to the search field');

  // A new download shows up live, in its category (the page is open; the file comes from a new tab).
  await side.call('tabs.new', { url: `${fixture}/dl/photo.png` });
  check(await dl.until(async () => (await count('images')) === '3' && (await count('all')) === '10', 15000), 'a new download appears live (Images 3, All 10)', `${await count('images')}/${await count('all')}`);
  web.close();
  dl.close();
}

// ------------------------------------------------------------------ UPD-001: the Update pill

async function pillPhase() {
  console.log('== Update pill (UPD-001)');
  const shown = await side.until(() => side.js(`!!document.querySelector('[data-update-pill]')`), 90000);
  if (!check(shown, 'the Update pill appears in the sidebar footer once the update is staged')) return;
  const pill = await side.js(`(() => { const b = document.querySelector('[data-update-pill]'); return { text: b.textContent.trim(), label: b.getAttribute('aria-label'), title: b.title }; })()`);
  check(pill.text === 'Update' && /restarts Veyra/.test(pill.label), 'it says "Update" and that it restarts Veyra', JSON.stringify(pill));
  await side.until(() => side.js(`/\\d/.test(document.querySelector('[data-update-pill]').title)`), 5000);
  await side.shot('update-pill.png');
  await side.call('commands.run', { id: 'settings.open' });
  const st = await attach('settings', (u) => u.startsWith('veyra://settings'), 20000);
  await st.js(`location.hash = 'updates'`);
  check(await st.until(() => st.js(`!!document.querySelector('[data-update-now]')`), 10000), 'Settings > Updates: an "Update now" button');
  check(await st.js(`document.body.innerText.includes('is downloaded')`), 'Settings > Updates: says the new version is downloaded');
  await st.shot('update-settings.png');
  st.close();
  await side.click('[data-update-pill]');
  console.log('      clicked the pill: Veyra restarts into the staged version');
}

const run = { ext: extPhase, noext: noExtPhase, intent: intentPhase, downloads: downloadsPhase, pill: pillPhase };
try {
  for (const p of phases) await run[p]();
} catch (e) {
  check(false, 'driver error', e instanceof Error ? e.message : String(e));
}
side.close();
console.log(failed ? `tools_cdp: ${failed} FAILED` : 'tools_cdp: all checks passed');
process.exit(failed ? 1 : 0);
