// Drives the tabs pack 2 of a Veyra test build over its test-only CDP port (TST-003), for tests/tabs/tabsplus2_e2e.ps1
// (Windows) and tests/tabs/tabsplus2_e2e_mac.sh:  node tabsplus2_cdp.mjs <port> <win|mac> <main|restart> <pagesPort>
// Pages come from a loopback server this script starts on <pagesPort> (no network); bridge commands and DevTools
// Input events go into the sidebar page (never OS input). Covers:
//  - TAB-016 undo: close (one tab, "close others"), move, group / ungroup / delete group, pin, move to a new window;
//    the one undo toast and its Undo button, Ctrl/Cmd+Z in the sidebar (DevTools key events: reported, not required),
//    "Undo …" first in the tab menu; undone closes leave recently closed.
//  - TAB-017 ghost tabs: new ghost tab, its mark and hover card line, no history, "send tab" refused, the tab menu's
//    entries, expiry with the test-only clock (tabs.ghostTest; VEYRA_TEST_HOOKS), not in recently closed, no undo
//    entry; across a restart (phase "restart", --veyra-ghost-test-minutes): a ghost past its time is dropped, one with
//    a long duration comes back as a ghost.
//  - TAB-018 shorter titles: the row's short title, the full one in the hover card, the setting off and on.
//  - TAB-008 on macOS too: the active tab's hover card picture is the page (its color), its size and cost.
//  - Settings > Tabs: the section and its rows.
//  - UI-052 submenus in the tab menu: resting the pointer on "Close after…" opens its list as a flyout without a
//    click (after the open delay), inside the sidebar, a duration from it applies; another item closes it; Right opens
//    it with the focus inside, Esc closes only the flyout, a click still opens it. -ShotsDir / VEYRA_SHOTS_DIR saves a
//    picture of it.
// Prints "PASS|FAIL <what>" and "INFO <what>" lines; exits 1 on any failure.
import { createServer } from 'node:http';

const [port, platform, phase = 'main', pagesPort = '0'] = process.argv.slice(2);
const mac = platform === 'mac';
const screenLocked = mac && process.env.VEYRA_SCREEN_LOCKED === '1';
const MOD = mac ? 4 : 2; // CDP modifiers: Meta on macOS, Ctrl elsewhere.
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
let failed = 0;
const check = (ok, what, detail = '') => {
  console.log(`${ok ? 'PASS' : 'FAIL'}  ${what}${detail ? ` (${detail})` : ''}`);
  if (!ok) failed++;
  return ok;
};
const info = (what) => console.log(`INFO  ${what}`);

// ---------------------------------------------------------------- pages
const COLORS = { a: '#c0392b', b: '#2471a3', c: '#1e8449', d: '#b9770e', e: '#7d3c98', f: '#117a65', g: '#566573' };
const LONG = 'Why We Moved to Rust | by Sam Lee | Better Programming';
const server = createServer((req, res) => {
  const path = (req.url ?? '/').slice(1);
  const name = path.slice(0, 1);
  const title = path === 'long' ? LONG : `TP2 ${path.toUpperCase()}`;
  res.writeHead(200, { 'content-type': 'text/html; charset=utf-8', 'cache-control': 'no-store' });
  res.end(`<!doctype html><title>${title}</title><body style="margin:0;background:${COLORS[name] ?? '#555'};color:#fff;
    font:bold 90px system-ui;display:grid;place-items:center;height:100vh">${path}</body>`);
});
await new Promise((r) => server.listen(Number(pagesPort), '127.0.0.1', r));
const origin = `http://127.0.0.1:${server.address().port}`;
const url = (n) => `${origin}/${n}`;

// ---------------------------------------------------------------- CDP
async function targets() {
  try {
    return await (await fetch(`http://127.0.0.1:${port}/json/list`)).json();
  } catch {
    return [];
  }
}
async function connect(target) {
  const ws = new WebSocket(target.webSocketDebuggerUrl);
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
    if (r.exceptionDetails) throw new Error(JSON.stringify(r.exceptionDetails).slice(0, 300));
    return r.result.value;
  };
  return { ws, send, js };
}
const sidebars = async () => (await targets()).filter((x) => x.type === 'page' && x.url.startsWith('veyra://ui/'));

let sidebarTarget;
for (let i = 0; i < 150 && !sidebarTarget; i++) {
  sidebarTarget = (await sidebars())[0];
  if (!sidebarTarget) await sleep(300);
}
if (!sidebarTarget) {
  console.log('FAIL  sidebar target');
  process.exit(1);
}
const sb = await connect(sidebarTarget);
const { js, send } = sb;
const until = async (expr, ms = 10000, on = js) => {
  for (let waited = 0; waited < ms; waited += 100) {
    try {
      if (await on(expr)) return true;
    } catch {
      /* Reloading. */
    }
    await sleep(100);
  }
  return false;
};
const untilFn = async (fn, ms = 10000) => {
  for (let waited = 0; waited < ms; waited += 100) {
    try {
      if (await fn()) return true;
    } catch {
      /* Not yet. */
    }
    await sleep(100);
  }
  return false;
};
/** A bridge command; resolves to its parsed reply, or "<code> <message>" on failure. */
const call = (cmd, args = {}) =>
  js(`new Promise((res) => window.cefQuery({ request: JSON.stringify({ v: 1, cmd: ${JSON.stringify(cmd)}, args: ${JSON.stringify(args)} }),
    persistent: false, onSuccess: (r) => { try { res(JSON.parse(r)); } catch { res(r); } }, onFailure: (c, m) => res(c + ' ' + m) }))`);

/** Tiles and rows in list order: id, title, flags. */
const rows = () =>
  js(`[...document.querySelectorAll('.tabs .tab[data-key^="t"]')].map((e) => ({ id: Number(e.dataset.key.slice(1)),
    title: e.querySelector('.title')?.textContent.replace(', pinned', '').trim() ?? '', active: e.classList.contains('active'),
    pinned: e.classList.contains('tile'), ghost: e.hasAttribute('data-ghost'), tip: e.getAttribute('title') ?? '',
    group: e.closest('.row')?.dataset.g ?? null }))`);
const titles = async () => (await rows()).map((r) => r.title);
const layout = async () => (await rows()).map((r) => `${r.pinned ? 'p:' : ''}${r.title}${r.group ? '@' + r.group : ''}`).join(' | ');
const byTitle = async (t) => (await rows()).find((r) => r.title === t);
const idOf = async (t) => (await byTitle(t))?.id;
const rectOf = (sel) =>
  js(`(() => { const e = document.querySelector(${JSON.stringify(sel)}); if (!e) return null; e.scrollIntoView({ block: 'nearest' });
    const r = e.getBoundingClientRect(); return { x: r.left + r.width * 0.4, y: r.top + r.height / 2 }; })()`);
const mouse = (type, x, y, extra = {}) => send('Input.dispatchMouseEvent', { type, x, y, ...extra });
async function clickAt(x, y, button = 'left') {
  await mouse('mouseMoved', x, y);
  await mouse('mousePressed', x, y, { button, clickCount: 1, buttons: button === 'left' ? 1 : 2 });
  await mouse('mouseReleased', x, y, { button, clickCount: 1 });
}
async function key(k, code, keyCode, modifiers = 0) {
  await send('Input.dispatchKeyEvent', { type: 'rawKeyDown', key: k, code, windowsVirtualKeyCode: keyCode, modifiers });
  await send('Input.dispatchKeyEvent', { type: 'keyUp', key: k, code, windowsVirtualKeyCode: keyCode, modifiers });
}
const card = () =>
  js(`(() => { const c = document.getElementById('tab-hover-card'); if (!c) return null;
    return { title: c.querySelector('.title')?.textContent ?? '', chips: [...c.querySelectorAll('.chip')].map((x) => x.textContent) }; })()`);
async function hover(id) {
  await mouse('mouseMoved', 5, 5);
  await until(`!document.getElementById('tab-hover-card')`, 2000);
  const r = await rectOf(`[data-key="t${id}"]`);
  await mouse('mouseMoved', r.x, r.y);
  await mouse('mouseMoved', r.x + 1, r.y);
  await until(`!!document.getElementById('tab-hover-card')`, 4000);
  return card();
}
const toast = () =>
  js(`(() => { const t = [...document.querySelectorAll('.toast')].filter((x) => x.querySelector('.act')?.textContent === 'Undo');
    return { count: t.length, text: t[0]?.querySelector('.text')?.textContent ?? '' }; })()`);
const undoState = () => call('tabs.undoState');
async function openTab(n) {
  const before = (await rows()).length;
  await call('tabs.new', { url: url(n) });
  await untilFn(async () => (await rows()).some((r) => r.title === `TP2 ${n.toUpperCase()}`), 10000);
  return (await rows()).length > before;
}
const closed = async () => {
  const r = await call('session.recentlyClosed', { limit: 25 });
  return JSON.stringify(r?.items ?? []);
};

if (phase === 'restart') {
  // ---------------------------------------------------------------- restored ghosts
  check(await untilFn(async () => (await titles()).includes('TP2 A'), 15000), 'restart: the normal tabs came back', (await titles()).join(', '));
  const t = await titles();
  check(!t.includes('TP2 R1'), 'restart: a ghost tab past its time was dropped before it loaded', t.join(', '));
  const r2 = await byTitle('TP2 R2');
  check(!!r2, 'restart: a ghost tab with a long duration came back');
  check(await untilFn(async () => (await byTitle('TP2 R2'))?.ghost === true, 5000), 'restart: …still a ghost (marked)');
  check(!(await closed()).includes('/r1'), 'restart: the dropped ghost is not in recently closed');
  server.close();
  sb.ws.close();
  process.exit(failed ? 1 : 0);
}

// ---------------------------------------------------------------- setup
check(await until(`document.querySelectorAll('.tabs [data-key^="t"]').length >= 1`), 'sidebar shows the first tab');
for (const n of ['a', 'b', 'c', 'd', 'e']) await openTab(n);
const start = await titles();
check(['A', 'B', 'C', 'D', 'E'].every((n) => start.includes(`TP2 ${n}`)), 'five pages open', start.join(', '));
check((await undoState())?.canUndo === false, 'nothing to undo after opening tabs (opening is not undoable)');

// ---------------------------------------------------------------- TAB-016: close + toast + its Undo button
let before = await titles();
await call('tabs.close', { id: await idOf('TP2 C') });
check(await untilFn(async () => !(await titles()).includes('TP2 C')), 'close: the tab goes');
check(await untilFn(async () => (await toast()).text === 'Tab closed'), 'close: the undo toast says "Tab closed"', JSON.stringify(await toast()));
await call('tabs.close', { id: await idOf('TP2 D') });
await untilFn(async () => !(await titles()).includes('TP2 D'));
await sleep(300);
const t2 = await toast();
check(t2.count === 1, 'a second close updates the one toast (never two)', JSON.stringify(t2));
check((await undoState())?.label === 'Undo close tab', 'undo state: "Undo close tab"', JSON.stringify(await undoState()));
const act = await rectOf('.toast .act');
if (act) await clickAt(act.x, act.y);
check(await untilFn(async () => (await titles()).includes('TP2 D')), 'the toast\'s Undo brings back the last closed tab');
check(await until(`![...document.querySelectorAll('.toast .act')].some((b) => b.textContent === 'Undo')`, 3000), 'the toast goes after Undo');
await call('tabs.undo');
check(await untilFn(async () => JSON.stringify(await titles()) === JSON.stringify(before)), 'undo again: both back where they were',
  (await titles()).join(', '));
await sleep(1500);
const cl = await closed();
check(!cl.includes('/c') && !cl.includes('/d'), 'undone closes are not left in recently closed', cl.slice(0, 160));

// macOS: a real Cmd+Z (NSEvent posted to Veyra's own window queue by the test hook) while the toast shows.
if (mac) {
  before = await titles();
  await call('tabs.close', { id: await idOf('TP2 E') });
  await untilFn(async () => !(await titles()).includes('TP2 E'));
  const k = await call('tabs.ghostTest', { undoKey: true });
  const back = await untilFn(async () => JSON.stringify(await titles()) === JSON.stringify(before), 4000);
  const why = `${k?.keyWindow} ${String(k?.keyFocus).slice(0, 120)}`;
  // A locked screen (tabsplus2_e2e_mac.sh sets VEYRA_SCREEN_LOCKED) lets no window become the key window: no keys.
  if (!back && k?.keyWindow === false && screenLocked) info(`Cmd+Z (posted key event): not checked, the screen is locked (${why})`);
  else check(back, 'Cmd+Z (posted key event) undoes the close while the toast shows', why);
  if (!back) await call('tabs.undo');
  await untilFn(async () => JSON.stringify(await titles()) === JSON.stringify(before));
}

// ---------------------------------------------------------------- close others
before = await titles();
await call('tabs.closeOthers', { id: await idOf('TP2 B') });
check(await untilFn(async () => (await titles()).length === 1), 'close others: one tab left', (await titles()).join(', '));
check(await untilFn(async () => /^Closed \d+ tabs$/.test((await toast()).text)), 'toast: "Closed N tabs"', (await toast()).text);
await call('tabs.undo');
check(await untilFn(async () => JSON.stringify(await titles()) === JSON.stringify(before), 8000), 'undo: every tab back in its place',
  (await titles()).join(', '));

// ---------------------------------------------------------------- move (Ctrl/Cmd+Z in the sidebar)
before = await titles();
await call('tabs.move', { id: await idOf('TP2 A'), index: before.length - 1 });
check(await untilFn(async () => (await titles()).at(-1) === 'TP2 A'), 'move: A goes to the end');
await js(`document.querySelector('.tabs [data-key^="t"]')?.focus()`);
await key('z', 'KeyZ', 90, MOD);
const keyed = await untilFn(async () => JSON.stringify(await titles()) === JSON.stringify(before), 2000);
info(`${mac ? 'Cmd' : 'Ctrl'}+Z as a DevTools key event in the sidebar: ${keyed ? 'undid the move' : 'not seen (DevTools key events may skip the browser shortcut handler; undone by command instead)'}`);
if (!keyed) await call('tabs.undo');
check(await untilFn(async () => JSON.stringify(await titles()) === JSON.stringify(before)), 'undo move: the old order', (await titles()).join(', '));

// ---------------------------------------------------------------- groups
before = await layout();
const g = await call('groups.create', { ids: [await idOf('TP2 B'), await idOf('TP2 C')], title: 'Undo group', color: 'green' });
check(typeof g?.id === 'number', 'group created', JSON.stringify(g));
await untilFn(async () => (await byTitle('TP2 B'))?.group !== null);
await call('tabs.undo');
check(await untilFn(async () => (await layout()) === before), 'undo group: no group again', await layout());
await call('groups.create', { ids: [await idOf('TP2 B'), await idOf('TP2 C')], title: 'Undo group', color: 'green' });
await untilFn(async () => (await byTitle('TP2 C'))?.group !== null);
const grouped = await layout();
const gname = () => js(`[...document.querySelectorAll('.tabs .gh')].map((e) => e.textContent.trim()).join('|')`);
const gn = await gname();
await call('groups.ungroup', { id: Number((await byTitle('TP2 B')).group) });
await untilFn(async () => (await byTitle('TP2 B'))?.group === null);
await call('tabs.undo');
check(await untilFn(async () => (await byTitle('TP2 B'))?.group !== null && (await byTitle('TP2 C'))?.group !== null), 'undo ungroup: both tabs in a group again');
check(await untilFn(async () => (await gname()).includes('Undo group')), 'undo ungroup: the group keeps its name', `${await gname()} (was ${gn})`);
await call('groups.close', { id: Number((await byTitle('TP2 B')).group) });
check(await untilFn(async () => !(await titles()).includes('TP2 B')), 'delete group: its tabs close');
check(await untilFn(async () => (await toast()).text === 'Group deleted'), 'toast: "Group deleted"', (await toast()).text);
await call('tabs.undo');
check(await untilFn(async () => (await titles()).includes('TP2 B') && (await titles()).includes('TP2 C') && (await byTitle('TP2 B'))?.group !== null, 8000),
  'undo delete group: the tabs come back in the group', await layout());
check(await untilFn(async () => (await gname()).includes('Undo group')), 'undo delete group: with its name', await gname());
check(await untilFn(async () => (await layout()).replace(/@\d+/g, '@g') === grouped.replace(/@\d+/g, '@g')), 'undo delete group: in their places',
  `${await layout()} vs ${grouped}`);

// ---------------------------------------------------------------- pin
before = await layout();
await call('tabs.pin', { id: await idOf('TP2 D'), pinned: true });
await untilFn(async () => (await byTitle('TP2 D'))?.pinned === true);
check((await undoState())?.label === 'Undo pin', 'undo state: "Undo pin"', JSON.stringify(await undoState()));
await call('tabs.undo');
check(await untilFn(async () => (await layout()) === before), 'undo pin: unpinned, back in its place', await layout());

// ---------------------------------------------------------------- move to a new window
before = await titles();
await call('tabs.moveToNewWindow', { ids: [await idOf('TP2 E')] });
check(await untilFn(async () => (await sidebars()).length === 2, 10000), 'move to new window: a second window');
check(await untilFn(async () => !(await titles()).includes('TP2 E')), 'move to new window: E left this window');
await call('tabs.undo');
check(await untilFn(async () => JSON.stringify(await titles()) === JSON.stringify(before), 10000), 'undo: E back in its place', (await titles()).join(', '));
check(await untilFn(async () => (await sidebars()).length === 1, 10000), 'undo: the emptied window closed');

// ---------------------------------------------------------------- the tab menu's "Undo …"
before = await titles();
await call('tabs.move', { id: await idOf('TP2 B'), index: 0 });
await untilFn(async () => (await titles())[0] === 'TP2 B');
let r = await rectOf(`[data-key="t${await idOf('TP2 A')}"]`);
await clickAt(r.x, r.y, 'right');
check(await until(`document.querySelector('.menu [role="menuitem"]')?.textContent.trim() === 'Undo move'`, 4000), 'tab menu: "Undo move" first',
  await js(`document.querySelector('.menu [role="menuitem"]')?.textContent ?? 'no menu'`));
const item = await rectOf('.menu [role="menuitem"]');
if (item) await clickAt(item.x, item.y);
check(await untilFn(async () => JSON.stringify(await titles()) === JSON.stringify(before)), 'tab menu: Undo move undid it', (await titles()).join(', '));

// ---------------------------------------------------------------- TAB-018 shorter titles
await call('settings.set', { key: 'tabs.hoverThumbnails', value: true });
await call('tabs.new', { url: url('long') });
check(await untilFn(async () => (await titles()).includes('Why We Moved to Rust')), 'shorter title in the row', (await titles()).join(', '));
const longId = await idOf('Why We Moved to Rust');
let c = await hover(longId);
check(c?.title === LONG, 'hover card: the full title', c?.title);
await call('settings.set', { key: 'tabs.shortTitles', value: false });
check(await untilFn(async () => (await titles()).includes(LONG)), 'setting off: the full title in the row');
await call('settings.set', { key: 'tabs.shortTitles', value: true });
check(await untilFn(async () => (await titles()).includes('Why We Moved to Rust')), 'setting on again: short');
await call('tabs.rename', { id: longId, name: 'My name' });
check(await untilFn(async () => (await titles()).includes('My name')), 'a name the user gave wins over the short title');
await call('tabs.rename', { id: longId, name: '' });

// ---------------------------------------------------------------- TAB-008: the hover card picture (macOS too)
await call('tabs.activate', { id: await idOf('TP2 A') });
const aId = await idOf('TP2 A');
let pic = null;
await untilFn(async () => {
  pic = await call('tabs.preview', { id: aId });
  return typeof pic?.thumb === 'string';
}, 12000);
check(pic?.thumbnails === true, `pictures on (${mac ? 'macOS' : 'Windows'})`, `thumbnails ${pic?.thumbnails}`);
if (typeof pic?.thumb === 'string') {
  const px = await js(`new Promise((res) => { const i = new Image(); i.onload = () => { const c = document.createElement('canvas');
    c.width = i.naturalWidth; c.height = i.naturalHeight; const x = c.getContext('2d'); x.drawImage(i, 0, 0);
    const d = x.getImageData(c.width * 0.1, c.height * 0.6, c.width * 0.3, c.height * 0.3).data; let r = 0, g = 0, b = 0, n = 0;
    for (let k = 0; k < d.length; k += 4) { r += d[k]; g += d[k + 1]; b += d[k + 2]; n++; }
    res({ w: i.naturalWidth, h: i.naturalHeight, r: r / n, g: g / n, b: b / n }); }; i.onerror = () => res(null); i.src = ${JSON.stringify(pic.thumb)}; })`);
  check(!!px && px.w <= 400 && px.h <= 250 && px.w >= 100, 'picture at most 400 x 250', px && `${px.w}x${px.h}`);
  check(!!px && px.r > 140 && px.g < 100 && px.b < 100, 'the picture is the page (its red), not the sidebar or a blank', px && `rgb ${px.r.toFixed(0)},${px.g.toFixed(0)},${px.b.toFixed(0)}`);
  if (process.env.VEYRA_SHOTS_DIR) {  // The picture itself, to look at.
    const { mkdirSync, writeFileSync } = await import('node:fs');
    mkdirSync(process.env.VEYRA_SHOTS_DIR, { recursive: true });
    writeFileSync(`${process.env.VEYRA_SHOTS_DIR}/hovercard-picture-${mac ? 'mac' : 'win'}.jpg`, Buffer.from(pic.thumb.split(',')[1] ?? '', 'base64'));
  }
  const s = pic.stats;
  if (s?.captures) info(`picture: ${s.captures} captures, last ${s.lastMs.toFixed(1)} ms (capture + encode), ${s.lastBytes} bytes, held ${s.heldBytes} bytes`);
  c = await hover(aId);
  check(await until(`document.getElementById('tab-hover-card')?.dataset.thumb === 'yes'`, 3000), 'hover card shows the picture');
} else if (mac && screenLocked) {
  // ScreenCaptureKit takes no pictures while the screen is locked.
  info(`picture: not checked, the screen is locked (${JSON.stringify(pic?.stats ?? null).slice(0, 120)})`);
} else {
  check(false, 'the active tab has a picture', JSON.stringify(pic).slice(0, 160));
}

// ---------------------------------------------------------------- TAB-017 ghost tabs
const ng = await call('tabs.newGhost');
check(typeof ng?.id === 'number', 'new ghost tab', JSON.stringify(ng));
await call('nav.go', { text: url('g') });
check(await untilFn(async () => (await byTitle('TP2 G'))?.ghost === true, 10000), 'the ghost tab is marked in the list');
const gId = await idOf('TP2 G');
check(!(await byTitle('TP2 A'))?.ghost, 'other tabs are not marked');
c = await hover(gId);
check(!!c?.chips.some((x) => /^Ghost tab · closes in about 2[34] hours unless used$/.test(x)), 'hover card: when it closes', c?.chips.join(' / '));
await mouse('mouseMoved', 5, 5);
const sendReply = await call('synctabs.send', { deviceId: 'device-x', tabId: gId });
check(String(sendReply).startsWith('403'), '"send tab" refuses a ghost tab', String(sendReply));
r = await rectOf(`[data-key="t${gId}"]`);
await clickAt(r.x, r.y, 'right');
await until(`!!document.querySelector('.menu')`, 3000);
const gm = await js(`[...document.querySelectorAll('.menu [role="menuitem"]')].map((e) => e.textContent.trim())`);
check(gm.includes('Keep this tab') && gm.includes('Close after…'), 'ghost tab menu: "Keep this tab", "Close after…"', gm.join(' / '));
// UI-052: "Close after…" is a submenu. The pointer resting on it opens its list (no click), after the open delay.
{
  const row = (label) => `[...document.querySelectorAll('.menu [role="menuitem"]')].find((e) => e.textContent.trim() === ${JSON.stringify(label)})`;
  const at = async (label) => js(`(() => { const r = ${row(label)}?.getBoundingClientRect(); return r ? { x: r.left + r.width / 2, y: r.top + r.height / 2 } : null; })()`);
  const flyout = () => js(`(() => { const f = document.querySelector('.tab-flyout'); if (!f) return null; const r = f.getBoundingClientRect();
    return { items: [...f.querySelectorAll('[role="menuitem"]')].map((e) => e.textContent.trim()), side: f.dataset.side, r: [r.left, r.top, r.right, r.bottom],
      w: innerWidth, h: innerHeight, expanded: ${row('Close after…')}?.getAttribute('aria-expanded'), focusIn: !!document.activeElement?.closest('.tab-flyout') }; })()`);
  const ca = await at('Close after…');
  await mouse('mouseMoved', ca.x - 30, ca.y - 4);
  await mouse('mouseMoved', ca.x, ca.y);
  await sleep(60);
  check(!(await flyout()), 'submenu: not open at once on hover (open delay)');
  const f = (await untilFn(flyout, 1500)) ? await flyout() : null;
  check(!!f && f.items.includes('As set in Settings') && f.items.length >= 4 && f.expanded === 'true', 'submenu: resting on "Close after…" opens its list without a click', JSON.stringify(f));
  check(!!f && f.r[0] >= 0 && f.r[2] <= f.w + 0.5 && f.r[1] >= 0 && f.r[3] <= f.h + 0.5, `submenu: the flyout fits inside the sidebar (${f?.side})`, JSON.stringify(f?.r));
  if (process.env.VEYRA_SHOTS_DIR) {
    await until(`document.querySelector('.tab-flyout')?.getAnimations().length === 0`, 2000);
    const { mkdirSync, writeFileSync } = await import('node:fs');
    mkdirSync(process.env.VEYRA_SHOTS_DIR, { recursive: true });
    const pic = await send('Page.captureScreenshot', { format: 'png' });
    writeFileSync(`${process.env.VEYRA_SHOTS_DIR}/submenu-tab-closeafter-${platform}.png`, Buffer.from(pic.data, 'base64'));
    info(`screenshot submenu-tab-closeafter-${platform}.png`);
  }
  // Another item takes over (straight up, away from the flyout): the nearest one above that the flyout does not
  // cover (in a narrow sidebar it opens over the menu, moved up to fit).
  const keep = await js(`(() => {
    const f = document.querySelector('.tab-flyout')?.getBoundingClientRect();
    const items = [...document.querySelectorAll('.menu [role="menuitem"]')].filter((e) => !e.closest('.tab-flyout'));
    for (let k = items.findIndex((e) => e.textContent.trim() === 'Close after…') - 1; k >= 0; k--) {
      const r = items[k].getBoundingClientRect();
      const x = r.left + r.width / 2, y = r.top + r.height / 2;
      if (!f || x < f.left || x > f.right || y < f.top || y > f.bottom) return { x, y };
    }
    return null;
  })()`);
  await mouse('mouseMoved', keep.x, keep.y);
  check(await untilFn(async () => !(await flyout()), 1500), 'submenu: hovering another item closes it');
  // Keys: Right opens it with the focus inside; Esc closes only the flyout (the menu stays, the focus on its item).
  await js(`${row('Close after…')}.focus(); 1`);
  await key('ArrowRight', 'ArrowRight', 39);
  check(!!(await untilFn(async () => (await flyout())?.focusIn, 2000)), 'submenu: Right opens it with the focus inside');
  await key('Escape', 'Escape', 27);
  check(await untilFn(async () => !(await flyout()) && (await js(`!!document.querySelector('.menu') && document.activeElement === ${row('Close after…')}`)), 2000),
    'submenu: Esc closes the flyout only, the focus back on its item');
  // A click still opens it, and a duration from it applies.
  await clickAt(ca.x, ca.y);
  check(!!(await untilFn(flyout, 1500)), 'submenu: a click opens it too');
  const two = await js(`(() => { const e = [...document.querySelectorAll('.tab-flyout [role="menuitem"]')].find((x) => x.textContent.trim() !== 'As set in Settings'); const r = e.getBoundingClientRect(); return { x: r.left + r.width / 2, y: r.top + r.height / 2, label: e.textContent.trim() }; })()`);
  await mouse('mouseMoved', two.x, two.y);
  await clickAt(two.x, two.y);
  check(await until(`!document.querySelector('.menu') && !document.querySelector('.tab-flyout')`, 2000), `submenu: choosing "${two.label}" closes the menu`);
}
r = await rectOf(`[data-key="t${gId}"]`);
await clickAt(r.x, r.y, 'right');
await until(`!!document.querySelector('.menu')`, 3000);
await key('Escape', 'Escape', 27);
await until(`!document.querySelector('.menu')`, 2000);
r = await rectOf(`[data-key="t${aId}"]`);
await clickAt(r.x, r.y, 'right');
await until(`!!document.querySelector('.menu')`, 3000);
const am = await js(`[...document.querySelectorAll('.menu [role="menuitem"]')].map((e) => e.textContent.trim())`);
check(am.includes('Make ghost tab'), 'normal tab menu: "Make ghost tab"', am.join(' / '));
await key('Escape', 'Escape', 27);
await until(`!document.querySelector('.menu')`, 2000);
// History: the ghost's page is not recorded (a normal page is).
await sleep(1500);
const hg = await call('history.search', { query: 'TP2 G' });
const ha = await call('history.search', { query: 'TP2 A' });
check(Array.isArray(ha?.items) && ha.items.some((v) => String(v.url).startsWith(url('a'))), 'history has the normal page (control)');
check(Array.isArray(hg?.items) && !hg.items.some((v) => String(v.url).startsWith(url('g'))), 'history does not have the ghost tab\'s page');
// Expiry (test clock): 30 minutes for G; a default ghost (1 day) survives 31 minutes.
await openTab('f');
const fId = await idOf('TP2 F');
check((await call('tabs.setGhost', { id: fId, ghost: true }))?.ok === true, 'make ghost tab (default duration)');
check((await call('tabs.setGhost', { id: gId, ghost: true, minutes: 30 }))?.ok === true, 'ghost tab: close after 30 minutes');
check(String(await call('tabs.setGhost', { id: gId, ghost: true, minutes: 7 })).startsWith('400'), 'an odd duration is refused');
await call('tabs.activate', { id: aId });
await untilFn(async () => (await byTitle('TP2 A'))?.active);
const depth = (await undoState())?.depth;
let gt = await call('tabs.ghostTest', { advanceMinutes: 31 });
check(await untilFn(async () => !(await titles()).includes('TP2 G'), 5000), 'after 31 idle minutes the 30-minute ghost closed', JSON.stringify(gt));
check((await titles()).includes('TP2 F'), 'the 1-day ghost is still open');
check((await titles()).includes('TP2 B'), 'normal tabs stay');
check((await undoState())?.depth === depth, 'an expired ghost leaves no undo entry');
await sleep(800);
check(!(await closed()).includes('/g'), 'the expired ghost is not in recently closed');
gt = await call('tabs.ghostTest', { advanceMinutes: 24 * 60 });
check(await untilFn(async () => !(await titles()).includes('TP2 F'), 5000), 'a day later the default ghost closed too', JSON.stringify(gt));
check(gt?.expired >= 2, 'two ghosts expired', JSON.stringify(gt));

// ---------------------------------------------------------------- Settings > Tabs
await call('tabs.new', { url: 'veyra://settings/#tabs' });
let st;
await untilFn(async () => (st = (await targets()).find((x) => x.type === 'page' && x.url.startsWith('veyra://settings'))), 10000);
if (st) {
  const sp = await connect(st);
  check(await until(`!!document.getElementById('short-titles') && !!document.getElementById('ghost-duration') && !!document.getElementById('hover-cards')`, 10000, sp.js),
    'Settings > Tabs: shorter titles, ghost duration, hover cards');
  check(await until(`!!document.getElementById('link-click') && !!document.getElementById('sticky-new-tab') && !!document.getElementById('duplicate-notice')`, 3000, sp.js),
    'Settings > Tabs: the rows moved from Appearance');
  sp.ws.close();
} else {
  check(false, 'settings page target');
}

// ---------------------------------------------------------------- restart prep (phase "restart" checks)
// The clocks moved 1471 minutes above: back to the real time, so the session saves real "last used" times and
// the restart's --veyra-ghost-test-minutes=1500 is 25 hours after them.
await call('tabs.ghostTest', { resetClock: true });
await openTab('r1');
await openTab('r2');
await call('tabs.setGhost', { id: await idOf('TP2 R1'), ghost: true });
await call('tabs.setGhost', { id: await idOf('TP2 R2'), ghost: true, minutes: 43200 });
check((await call('session.setStartup', { mode: 'restore' }))?.ok === true, 'startup: continue where you left off');
await sleep(6000); // The session writes at most every 5 s.
info('quitting for the restart phase');
void call('app.quit').catch(() => {});
await sleep(500);
server.close();
process.exit(failed ? 1 : 0);
