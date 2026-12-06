// Driver of tests/readinglist/readinglist_e2e.ps1 (RL-001, RL-003, PG-006). Two phases on the same profile:
//   node readinglist_cdp.mjs online  <port> <fixtureBase> <stateFile> <shotsDir|"">
//   node readinglist_cdp.mjs offline <port> <fixtureBase> <stateFile> <shotsDir|"">
// online: pages are saved (shortcut command, tab, URL), the sidebar sheet lists them, the reader view shows the English
// and Arabic articles in every theme, progress and read state are written, links and leaving work.
// offline (a new run of the browser with every request sent to a dead proxy, the fixture server stopped): the list,
// read state and progress are still there and the saved article opens from its offline copy.
// Prints "PASS|FAIL <what>" lines and exits 1 on any failure. Drives the pages' own bridge (window.cefQuery) and DOM
// through a test-only CDP port; no desktop input.
import { mkdirSync, readFileSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';

const [phase, port, fixture, stateFile, shotsDir] = process.argv.slice(2);
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
let failed = 0;
const check = (ok, what, detail = '') => {
  console.log(`${ok ? 'PASS' : 'FAIL'}  ${what}${!ok && detail ? ` (${detail})` : ''}`);
  if (!ok) failed++;
  return ok;
};
if (shotsDir) mkdirSync(shotsDir, { recursive: true });
const os = process.platform === 'darwin' ? 'mac' : 'win';

async function target(name, pick, ms = 45000) {
  let t;
  for (let waited = 0; waited < ms && !t; waited += 300) {
    try {
      const list = await (await fetch(`http://127.0.0.1:${port}/json/list`)).json();
      t = list.find((x) => x.type === 'page' && pick(x.url));
    } catch {
      /* Not up yet. */
    }
    if (!t) await sleep(300);
  }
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
  await send('Page.enable');
  const call = (cmd, args = {}) =>
    js(`new Promise((res) => window.cefQuery({ request: JSON.stringify({ v: 1, cmd: ${JSON.stringify(cmd)}, args: ${JSON.stringify(args)} }),
      persistent: false, onSuccess: (r) => res(JSON.parse(r)), onFailure: (c, m) => res({ error: c, message: m }) }))`);
  const until = async (fn, wait = 20000) => {
    for (let waited = 0; waited < wait; waited += 300) {
      try {
        if (await fn()) return true;
      } catch {
        /* Navigating. */
      }
      await sleep(300);
    }
    return false;
  };
  const shot = async (file) => {
    if (!shotsDir) return;
    await sleep(500); // Transitions settle.
    const r = await send('Page.captureScreenshot', { format: 'png' });
    writeFileSync(join(shotsDir, `${os}-${file}`), Buffer.from(r.data, 'base64'));
    console.log(`      screenshot ${os}-${file}`);
  };
  const close = () => ws.close();
  return { js, call, until, shot, close, send, name };
}

const side = await target('sidebar', (u) => u.startsWith('veyra://ui'));
const activeTabId = () =>
  side.js(`(() => { const r = document.querySelector('[aria-selected="true"][data-key^="t"]'); return r ? Number(r.dataset.key.slice(1)) : 0; })()`);
async function openTab(url) {
  const before = await activeTabId();
  const r = await side.call('tabs.new', { url });
  check(!r.error, `tab opened: ${url.replace(fixture, '')}`, r.message);
  let id = 0;
  await side.until(async () => (id = await activeTabId()) && id !== before, 10000);
  return id;
}
const list = async () => (await side.call('readinglist.list')).items ?? [];
const itemFor = async (path) => (await list()).find((i) => i.url === `${fixture}${path}`);
const theme = (value) => side.call('settings.set', { key: 'appearance.theme', value });
async function reader(match) {
  const r = await target('reader', (u) => u.startsWith('veyra://reader/') && match(u), 20000);
  const ok = await r.until(async () => r.js(`!!document.querySelector('.article .body p') || !!document.querySelector('.state')`), 20000);
  check(ok, `${r.name}: the reader page rendered`);
  return r;
}

if (phase === 'online') {
  // --- pages, readerable state, the address-field buttons ---
  const enTab = await openTab(`${fixture}/en`);
  let st = null;
  check(await side.until(async () => (st = await side.call('readinglist.tabState', { tabId: enTab })).readerable === true, 20000), 'en: page is readerable', JSON.stringify(st));
  check(st?.minutes >= 3 && st?.canSave === true && st?.saved === false, 'en: reading time and "can save"', JSON.stringify(st));
  check(await side.until(async () => side.js(`document.querySelectorAll('[data-readinglist-slot] button').length === 2`), 10000), 'sidebar: reader and save buttons in the address field');
  // Shortcut path: the command "readinglist.add" (Ctrl/Cmd+Shift+D) on the active tab.
  const run = await side.call('commands.run', { id: 'readinglist.add' });
  check(!run.error, 'add page through the shortcut command', run.message);
  check(await side.until(async () => side.js(`document.body.innerText.includes('Added to reading list')`), 10000), 'sidebar: "Added to reading list" toast');
  let en = null;
  check(await side.until(async () => (en = await itemFor('/en')) && en.offline, 15000), 'en: saved with an offline copy', JSON.stringify(en));
  check(en?.title === 'The Quiet Art of the Morning Cup' && en?.site === 'Fixture Journal' && en?.minutes >= 3 && en?.excerpt === 'Why a slow first cup of the day is worth the wait.', 'en: title, site, excerpt, reading time', JSON.stringify(en).slice(0, 300));
  check(await side.until(async () => (await side.call('readinglist.tabState', { tabId: enTab })).saved === true, 5000), 'en: tab state says saved');
  const again = await side.call('readinglist.add', { tabId: enTab });
  check(again.created === false && again.id === en?.id, 'adding again keeps one item', JSON.stringify(again).slice(0, 200));

  const plainTab = await openTab(`${fixture}/plain`);
  check(await side.until(async () => (st = await side.call('readinglist.tabState', { tabId: plainTab })).canSave === true, 10000) && st.readerable === false, 'plain: not readerable, can be saved', JSON.stringify(st));
  const urlOnly = await side.call('readinglist.add', { url: `${fixture}/plain?later=1`, title: 'Saved link' });
  check(urlOnly.created === true && urlOnly.offline === false, 'add a link by URL (no copy yet)', JSON.stringify(urlOnly).slice(0, 200));
  const bad = await side.call('readinglist.add', { url: 'file:///C:/Windows/win.ini' });
  check(bad.error === 400, 'a file: URL is refused', JSON.stringify(bad));

  const arTab = await openTab(`${fixture}/ar`);
  check(await side.until(async () => (await side.call('readinglist.tabState', { tabId: arTab })).readerable === true, 20000), 'ar: page is readerable');
  const ar = await side.call('readinglist.add', { tabId: arTab });
  check(ar.created === true && ar.offline === true && ar.dir === 'rtl' && ar.lang === 'ar', 'ar: saved with copy, rtl, lang ar', JSON.stringify(ar).slice(0, 300));

  // --- the sheet in the sidebar ---
  const openSheet = async () => {
    await side.js(`document.dispatchEvent(new Event('veyra:reading-list'))`);
    return side.until(async () => (await side.js(`document.querySelectorAll('.sheet[aria-label="Reading list"] .item').length`)) === 3, 8000);
  };
  const closeSheet = async () => {
    await side.js(`document.querySelector('.sheet[aria-label="Reading list"] .icon-btn[aria-label=Close]')?.click()`);
    return side.until(async () => !(await side.js(`!!document.querySelector('.sheet[aria-label="Reading list"]')`)), 5000);
  };
  await theme('light');
  await sleep(1000);
  check(await openSheet(), 'sheet: lists the three items');
  const firstTitle = await side.js(`document.querySelector('.sheet .item .title')?.textContent ?? ''`);
  check(firstTitle === 'فن الفنجان الصباحي الهادئ', 'sheet: newest first', firstTitle);
  await side.shot('readinglist-sheet-light.png');
  check(await closeSheet(), 'sheet: closes');
  await theme('dark');
  await sleep(1000);
  check(await openSheet(), 'sheet: opens again (dark)');
  await side.shot('readinglist-sheet-dark.png');
  await side.js(`(() => { const i = document.querySelector('.sheet input[type=search]'); i.value = 'morning cup'; i.dispatchEvent(new Event('input', { bubbles: true })); })()`);
  check(await side.until(async () => (await side.js(`document.querySelectorAll('.sheet .item').length`)) === 1, 5000), 'sheet: search keeps one item');
  await side.js(`(() => { const i = document.querySelector('.sheet input[type=search]'); i.value = ''; i.dispatchEvent(new Event('input', { bubbles: true })); })()`);
  // Mark read from the sheet (the URL-only item), then back to unread.
  await side.until(async () => (await side.js(`document.querySelectorAll('.sheet .item').length`)) === 3, 5000);
  await side.js(`document.querySelector('.sheet .item[data-id="${urlOnly.id}"] .act[aria-label="Mark as read"]').click()`);
  check(await side.until(async () => (await list()).find((i) => i.id === urlOnly.id)?.read === true, 5000), 'sheet: mark as read');
  check(await side.until(async () => side.js(`document.body.innerText.includes('Read ·') || !!document.querySelector('.sheet .fold')`), 5000), 'sheet: a Read section appears');
  await side.shot('readinglist-sheet-read-dark.png');
  const rem = await side.call('readinglist.remove', { id: urlOnly.id });
  check(rem.ok === true && !(await list()).some((i) => i.id === urlOnly.id), 'remove an item', JSON.stringify(rem));
  await closeSheet();
  await theme('light');

  // --- reader view of the live English page ---
  await side.call('tabs.activate', { id: enTab });
  const tog = await side.call('readinglist.toggleReader', { tabId: enTab });
  check(tog.ok === true, 'reader: toggle accepted', JSON.stringify(tog));
  const r = await reader((u) => u.includes('?t='));
  const info = await r.js(`(() => {
    const a = document.querySelector('.article'); const b = a?.querySelector('.body');
    return { title: a?.querySelector('h1.title')?.textContent, dir: a?.getAttribute('dir'), text: b?.innerText ?? '',
      pre: !!b?.querySelector('pre code'), table: !!b?.querySelector('.table-wrap table'), quote: !!b?.querySelector('blockquote'),
      imgs: [...(b?.querySelectorAll('img') ?? [])].map((i) => i.src.slice(0, 20)), scripts: document.querySelectorAll('.body script, .body style, .body iframe').length,
      ran: !!window.__fixtureScriptRan, links: [...(b?.querySelectorAll('a[href]') ?? [])].length, csp: document.querySelector('meta[http-equiv="Content-Security-Policy"]')?.content ?? '' };
  })()`);
  check(info.title === 'The Quiet Art of the Morning Cup' && info.dir === 'ltr', 'reader: title and direction', JSON.stringify({ t: info.title, d: info.dir }));
  check(info.text.includes('kettle ticks') && !info.text.includes('Subscribe now') && !info.text.includes('Fixture footer'), 'reader: the article without the site chrome');
  check(info.pre && info.table && info.quote, 'reader: code block, table and quote kept', JSON.stringify(info).slice(0, 200));
  check(info.imgs.some((s) => s.startsWith('data:image/png')), 'reader: the inline image is kept', JSON.stringify(info.imgs));
  check(info.scripts === 0 && !info.ran && info.links > 3, 'reader: no page scripts, links kept', JSON.stringify({ s: info.scripts, ran: info.ran, l: info.links }));
  await r.js(`[...document.querySelectorAll('.body img')].find((i) => i.src.startsWith('https:'))?.scrollIntoView()`);
  check(await r.until(async () => r.js(`[...document.querySelectorAll('.body img')].some((i) => i.src.startsWith('https:') && i.classList.contains('broken') && getComputedStyle(i).display === 'none')`), 8000), 'reader: an image that cannot load is hidden');
  await r.js(`scrollTo(0, 0)`);
  check(await r.js(`document.querySelector('.bar .tb.on')?.innerText.includes('Saved') ?? false`), 'reader: shows "Saved"');
  const csp = await r.js(`fetch(location.href).then((x) => x.headers.get('content-security-policy')).catch(() => 'fetch blocked')`);
  check(csp === 'fetch blocked', 'reader: strict CSP (connect-src none blocks fetch)', String(csp));

  // Themes. The reader follows its own setting; "system" follows the OS / browser scheme.
  const bg = () => r.js(`getComputedStyle(document.documentElement).getPropertyValue('--bg').trim()`);
  const expected = { light: '#fbfaf7', sepia: '#f5ecda', dark: '#17191d' };
  for (const t of ['light', 'sepia', 'dark', 'system']) {
    const p = await r.call('readinglist.setPrefs', { theme: t });
    check(p.theme === t, `prefs: theme ${t}`, JSON.stringify(p));
    const want = t === 'system' ? null : t;
    check(await r.until(async () => !want || (await r.js(`document.documentElement.dataset.rt`)) === want, 4000), `reader: theme ${t} applied`);
    await sleep(500);
    const color = await bg();
    if (expected[t]) check(color === expected[t], `reader: ${t} background`, color);
    await r.js(`scrollTo(0, 0)`);
    await r.shot(`reader-en-${t}.png`);
  }
  // Dark: text contrast is high but not harsh, links readable.
  await r.call('readinglist.setPrefs', { theme: 'dark' });
  await sleep(400);
  const fg = await r.js(`getComputedStyle(document.querySelector('.body p')).color`);
  check(fg === 'rgb(218, 220, 224)', 'reader: dark text color', fg);
  // The settings popover (dark), sans font, bigger text.
  await r.js(`document.querySelector('.bar button[aria-label="Text and theme"]').click()`);
  check(await r.until(async () => r.js(`!!document.querySelector('.pop[role=dialog]')`), 3000), 'reader: "Text and theme" opens');
  await sleep(400);
  const popBg = await r.js(`(() => { const p = document.querySelector('.pop'); const cs = getComputedStyle(p); return cs.backgroundColor + ' / ' + cs.opacity + ' / ' + cs.getPropertyValue('--bg-raised'); })()`);
  check(popBg.startsWith('rgb(32, 35, 41) / 1'), 'reader: the settings popover is opaque (dark: #202329)', popBg);
  await r.shot('reader-en-settings-dark.png');
  await r.js(`document.querySelector('.pop .seg .sans').click()`);
  const before = await r.js(`parseFloat(getComputedStyle(document.querySelector('.body p')).fontSize)`);
  await r.js(`document.querySelector('.pop button[aria-label="Larger text"]').click()`);
  check(await r.until(async () => (await r.js(`parseFloat(getComputedStyle(document.querySelector('.body p')).fontSize)`)) > before, 3000), 'reader: larger text');
  const prefs = await side.call('readinglist.prefs');
  check(prefs.font === 'sans' && prefs.size === 20 /* default 19 + 1 */, 'prefs: font and size kept', JSON.stringify(prefs));
  await r.js(`document.querySelector('.pop button[aria-label="Smaller text"]').click()`);
  await r.js(`document.querySelector('.pop .seg .serif').click()`);
  await r.js(`document.dispatchEvent(new KeyboardEvent('keydown', { key: 'Escape', bubbles: true }))`);
  await r.until(async () => !(await r.js(`!!document.querySelector('.pop')`)), 3000);
  await r.call('readinglist.setPrefs', { theme: 'light' });

  // Progress: half way, then the end (marks it read).
  await r.js(`document.documentElement.style.scrollBehavior = 'auto'; scrollTo(0, (document.documentElement.scrollHeight - innerHeight) / 2)`);
  let item = null;
  check(await side.until(async () => (item = await itemFor('/en')) && item.permille > 400 && item.permille < 600, 8000), 'reader: progress saved (about half)', JSON.stringify(item?.permille));
  await r.shot('reader-en-progress-light.png');
  await r.js(`scrollTo(0, document.documentElement.scrollHeight)`);
  check(await side.until(async () => (item = await itemFor('/en')) && item.read === true, 8000), 'reader: reaching the end marks it read', JSON.stringify(item).slice(0, 200));
  check(await r.until(async () => r.js(`document.querySelector('.end')?.innerText.includes('marked as read') ?? false`), 4000), 'reader: end card says read');
  await r.shot('reader-en-end-light.png');
  // A link opens normally (current tab), then back to the reader; Leave reader goes back to the page.
  await r.js(`document.querySelector('.body a[href*="/plain?from="]').click()`);
  check(await side.until(async () => (await side.js(`document.querySelector('[data-key="t${enTab}"]')?.title ?? ''`)).includes('Fixture topics'), 8000), 'reader: a link opens in the tab');
  r.close();
  await side.call('nav.back');
  const r2 = await reader((u) => u.includes('?t='));
  check(await r2.js(`!!document.querySelector('.article')`), 'reader: back returns to the reader');
  await r2.js(`document.querySelector('.bar button[aria-label="Leave reader view"]').click()`);
  check(await side.until(async () => (await side.call('readinglist.tabState', { tabId: enTab })).reader === false, 8000), 'reader: "Leave reader" goes back to the page');
  r2.close();

  // --- reader view of the Arabic page ---
  await side.call('tabs.activate', { id: arTab });
  await side.call('readinglist.toggleReader', { tabId: arTab });
  const ra = await reader((u) => u.includes('?t='));
  const arInfo = await ra.js(`(() => { const a = document.querySelector('.article'); const p = a?.querySelector('.body p');
    return { dir: a?.getAttribute('dir'), lang: a?.getAttribute('lang'), arabic: a?.classList.contains('arabic'), font: p ? getComputedStyle(p).fontFamily : '',
      lh: p ? parseFloat(getComputedStyle(p).lineHeight) / parseFloat(getComputedStyle(p).fontSize) : 0, align: p ? getComputedStyle(p).textAlign : '' }; })()`);
  check(arInfo.dir === 'rtl' && arInfo.lang === 'ar' && arInfo.arabic, 'reader ar: rtl, lang ar, Arabic typography', JSON.stringify(arInfo));
  const arTitle = await ra.js(`[document.querySelector('h1.title')?.textContent, document.querySelectorAll('.body h1, .body h2').length]`);
  check(arTitle[0] === 'فن الفنجان الصباحي الهادئ' && arTitle[1] === 2, 'reader ar: title without the site name, not repeated', JSON.stringify(arTitle));
  check(/Naskh|Sakkal|Al Nile|Geeza|Arabic/i.test(arInfo.font), 'reader ar: an Arabic font first', arInfo.font);
  // Arabic gets a little more leading than Latin text, but not loose (0.2.8: 1.58 with the Windows serif, 1.8 on the Mac).
  check(arInfo.lh >= 1.5 && arInfo.lh <= 2.0, 'reader ar: comfortable line height', String(arInfo.lh));
  for (const t of ['light', 'sepia', 'dark']) {
    await ra.call('readinglist.setPrefs', { theme: t });
    await ra.until(async () => (await ra.js(`document.documentElement.dataset.rt`)) === t, 3000);
    await ra.shot(`reader-ar-${t}.png`);
  }
  await ra.call('readinglist.setPrefs', { theme: 'system' });
  await ra.js(`document.documentElement.style.scrollBehavior = 'auto'; scrollTo(0, (document.documentElement.scrollHeight - innerHeight) * 0.3)`);
  let arItem = null;
  check(await side.until(async () => (arItem = await itemFor('/ar')) && arItem.permille > 200 && arItem.permille < 400, 8000), 'reader ar: progress saved (about 30 %)', JSON.stringify(arItem?.permille));
  ra.close();

  // --- open a saved item in the reader from its copy (what the sheet's "Open in reader view" does) ---
  const op = await side.call('readinglist.open', { id: arItem.id, reader: true });
  check(op.ok === true, 'open saved item in reader', JSON.stringify(op));
  const rc = await reader((u) => u.includes(`?id=${arItem.id}`));
  check(await rc.js(`document.querySelector('.saved-note')?.innerText.includes('Offline copy') ?? false`), 'reader (copy): shows the offline copy date');
  check(await rc.until(async () => (await rc.js(`scrollY`)) > 100, 5000), 'reader (copy): resumes where reading stopped');
  rc.close();
  await theme('system');
  writeFileSync(stateFile, JSON.stringify({ en: en.id, ar: arItem.id }));
} else {
  // --- offline: a new browser run, every request goes to a dead proxy, the fixture server is gone ---
  const state = JSON.parse(readFileSync(stateFile, 'utf8'));
  const items = await list();
  const en = items.find((i) => i.id === state.en);
  const ar = items.find((i) => i.id === state.ar);
  check(items.length === 2 && !!en && !!ar, 'offline: the list survived the restart', JSON.stringify(items.map((i) => i.title)));
  check(en?.read === true && en?.offline === true, 'offline: en is read and has a copy', JSON.stringify(en).slice(0, 200));
  check(ar?.read === false && ar?.permille > 200 && ar?.permille < 400, 'offline: ar keeps its progress', JSON.stringify(ar?.permille));
  // The page itself cannot load.
  const t = await openTab(`${fixture}/en`);
  await sleep(2500);
  const title = await side.js(`document.querySelector('[data-key="t${t}"]')?.title ?? ''`);
  check(!title.includes('Morning Cup'), 'offline: the page itself does not load', title);
  const op = await side.call('readinglist.open', { id: state.en, reader: true, disposition: 'current' });
  check(op.ok === true, 'offline: open in reader', JSON.stringify(op));
  const r = await reader((u) => u.includes(`?id=${state.en}`));
  const text = await r.js(`document.querySelector('.article .body')?.innerText ?? ''`);
  check(text.includes('kettle ticks') && !text.includes('Subscribe now'), 'offline: the article opens from its copy');
  check(await r.js(`!!document.querySelector('.body pre code') && !!document.querySelector('.body table')`), 'offline: code and table kept');
  await r.js(`[...document.querySelectorAll('.body img')].find((i) => !i.src.startsWith('data:'))?.scrollIntoView()`);
  check(await r.until(async () => r.js(`[...document.querySelectorAll('.body img')].every((i) => i.src.startsWith('data:') || i.classList.contains('broken'))`), 8000), 'offline: images that cannot load are hidden');
  await r.js(`scrollTo(0, 0)`);
  await r.call('readinglist.setPrefs', { theme: 'dark' });
  await r.until(async () => (await r.js(`document.documentElement.dataset.rt`)) === 'dark', 3000);
  await r.js(`scrollTo(0, 0)`);
  await r.shot('reader-offline-dark.png');
  await r.js(`document.querySelector('.bar button[aria-label="Mark as unread"]')?.click()`);
  check(await side.until(async () => (await list()).find((i) => i.id === state.en)?.read === false, 5000), 'offline: mark as unread from the reader');
  await r.call('readinglist.setPrefs', { theme: 'system' });
  r.close();
}
side.close();
process.exit(failed ? 1 : 0);
