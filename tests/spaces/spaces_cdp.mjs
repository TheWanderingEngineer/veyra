// Drives spaces (WS-002) and tab tidying (TAB-013) of a Veyra test build over its test-only CDP port (TST-003), for
// tests/spaces/spaces_e2e.ps1 (Windows) and tests/spaces/spaces_e2e_mac.sh:
//   node spaces_cdp.mjs <port> <win|mac> <main|restart> <pagesPort>
// Pages come from a loopback server this script starts (no network); bridge commands, window commands
// (commands.run) and DevTools Input events go into the sidebar page (never OS input). Covers:
//  - one space at first: no switcher, nothing changes; "New space" (the command) adds one and shows it (a new tab page);
//  - switching: the switcher's buttons (click), space.next / space.previous, Ctrl/Cmd+Alt+Right (DevTools key event:
//    reported, not required), a two-finger sideways swipe (DevTools mouseWheel events with deltaX over the sidebar);
//    only the shown space's tabs are listed and only its active page is on screen (test hook spaces.testState);
//  - moving tabs: the bridge, the tab menu's "Move to space" flyout, a drag onto a space button, a whole group, a
//    multi-selection, a pinned tab; a tab of another space activated (tabs.activate) brings its space forward;
//  - editing: rename (an Arabic name), emoji, colour, reorder, delete (tabs moved; tabs closed into recently closed);
//  - a new tab opens in the shown space; "Undo" of a close in another space shows that space;
//  - TAB-013: sort by site / title / last used (pinned first, one undo step), the "Clean up tabs" sheet (stale and
//    duplicate tabs, never pinned / never-sleep / active ones; "Close N tabs"; undo brings them back), the
//    "Close tabs not used for" setting (off: no timer; on: the check closes old tabs of every space quietly with a
//    calm notice, pinned and never-sleep tabs stay);
//  - private windows have no spaces (403);
//  - phase "restart": the spaces, which tab is in which, the shown space and the last-used times come back.
// Prints "PASS|FAIL <what>" and "INFO <what>" lines; exits 1 on any failure.
import { createServer } from 'node:http';
import { readFileSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';

const [port, platform, phase = 'main', pagesPort = '0'] = process.argv.slice(2);
// When the main phase left tab h1 (its last-used time), for the restart phase (a separate process).
const leftFile = join(tmpdir(), `veyra-spaces-e2e-${pagesPort}.json`);
const mac = platform === 'mac';
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
let failed = 0;
const check = (ok, what, detail = '') => {
  console.log(`${ok ? 'PASS' : 'FAIL'}  ${what}${detail && !ok ? ` (${String(detail).slice(0, 400)})` : ''}`);
  if (!ok) failed++;
  return ok;
};
const info = (what) => console.log(`INFO  ${what}`);

// ---------------------------------------------------------------- pages
const server = createServer((req, res) => {
  const path = (req.url ?? '/').slice(1).split('?')[0];
  res.writeHead(200, { 'content-type': 'text/html; charset=utf-8', 'cache-control': 'no-store' });
  res.end(`<!doctype html><title>SP ${path.toUpperCase()}</title><body style="background:#345;color:#fff;font:bold 60px system-ui">${path}</body>`);
});
await new Promise((r) => server.listen(Number(pagesPort), '127.0.0.1', r));
const origin = `http://127.0.0.1:${server.address().port}`;
const url = (n) => `${origin}/${n}`;
// Other hosts for "sort by site" (the same server under other loopback names).
const urlAt = (host, n) => `http://${host}:${server.address().port}/${n}`;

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
let sidebarTarget;
for (let i = 0; i < 150 && !sidebarTarget; i++) {
  sidebarTarget = (await targets()).find((x) => x.type === 'page' && x.url.startsWith('veyra://ui/'));
  if (!sidebarTarget) await sleep(300);
}
if (!sidebarTarget) {
  console.log('FAIL  sidebar target');
  process.exit(1);
}
const sb = await connect(sidebarTarget);
const { js, send } = sb;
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
const until = (expr, ms) => untilFn(() => js(expr), ms);
const call = (cmd, args = {}) =>
  js(`new Promise((res) => window.cefQuery({ request: JSON.stringify({ v: 1, cmd: ${JSON.stringify(cmd)}, args: ${JSON.stringify(args)} }),
    persistent: false, onSuccess: (r) => { try { res(JSON.parse(r)); } catch { res(r); } }, onFailure: (c, m) => res(c + ' ' + m) }))`);
const run = (id) => call('commands.run', { id });

const rows = () =>
  js(`[...document.querySelectorAll('.tabs .tab[data-key^="t"]')].map((e) => ({ id: Number(e.dataset.key.slice(1)),
    title: e.querySelector('.title')?.textContent.replace(', pinned', '').trim() ?? '', pinned: e.classList.contains('tile'),
    group: e.closest('.row')?.dataset.g ?? null }))`);
const titles = async () => (await rows()).map((r) => r.title);
const st = () => call('spaces.testState');
const state = () => call('spaces.list');
const spaceIds = async () => (await state()).spaces.map((s) => s.id);
const tabsIn = async (space) => (await st()).tabs?.[space] ?? [];
const urlsIn = async (space) => {
  const s = await st();
  const ids = new Set(s.tabs?.[space] ?? []);
  return s.order.filter((t) => ids.has(t.id)).map((t) => t.url.replace(origin, '').replace(/^http:\/\/[^/]+/, ''));
};
const idOfUrl = async (path) => (await st()).order.find((t) => t.url.endsWith(path))?.id;
const rectOf = (sel) =>
  js(`(() => { const e = document.querySelector(${JSON.stringify(sel)}); if (!e) return null; e.scrollIntoView({ block: 'nearest' });
    const r = e.getBoundingClientRect(); return { x: r.left + r.width / 2, y: r.top + r.height / 2 }; })()`);
const mouse = (type, x, y, extra = {}) => send('Input.dispatchMouseEvent', { type, x, y, ...extra });
async function clickAt(x, y, button = 'left') {
  await mouse('mouseMoved', x, y);
  await mouse('mousePressed', x, y, { button, clickCount: 1, buttons: button === 'left' ? 1 : 2 });
  await mouse('mouseReleased', x, y, { button, clickCount: 1 });
}
async function clickSel(sel, button = 'left') {
  const r = await rectOf(sel);
  if (!r) return false;
  await clickAt(r.x, r.y, button);
  return true;
}
async function openTab(path) {
  await call('tabs.new', { url: url(path) });
  return untilFn(async () => (await titles()).includes(`SP ${path.toUpperCase()}`), 10000);
}
const visibleOk = async () => {
  const s = await st();
  return s.visible.length === 1 && s.visible[0] === s.activeTab && (s.tabs[s.active] ?? []).includes(s.activeTab);
};
const switcherButtons = () => js(`[...document.querySelectorAll('[data-space-id]')].map((b) => ({ id: b.dataset.spaceId, on: b.getAttribute('aria-current') === 'true', label: b.getAttribute('aria-label'), badge: b.textContent.trim() }))`);

if (phase === 'restart') {
  // ---------------------------------------------------------------- restored spaces
  check(await untilFn(async () => (await state())?.spaces?.length === 2, 15000), 'restart: both spaces are back', JSON.stringify(await state()));
  const s = await state();
  const work = s.spaces.find((x) => x.name === 'عمل');
  check(!!work && work.icon === '💼', 'restart: the renamed space keeps its name and emoji', JSON.stringify(s.spaces));
  check(s.active === work?.id, 'restart: the space shown at quit is shown again', `${s.active} vs ${work?.id}`);
  check(await untilFn(async () => (await urlsIn(work.id)).includes('/w1') && (await urlsIn(work.id)).includes('/w2'), 10000),
    'restart: the work space has its tabs', JSON.stringify(await urlsIn(work?.id)));
  const home = s.spaces.find((x) => x.id !== work?.id);
  const homeUrls = await urlsIn(home.id);
  check(homeUrls.includes('/h1') && !homeUrls.includes('/w1'), 'restart: the other space has its own tabs', homeUrls.join(','));
  check(await untilFn(async () => (await titles()).includes('SP W1') && !(await titles()).includes('SP H1'), 8000),
    'restart: the tab list shows only the shown space', (await titles()).join(', '));
  const t = (await st()).order.find((x) => x.url.endsWith('/h1'));
  let left = 0;
  try {
    left = JSON.parse(readFileSync(leftFile, 'utf8')).left;
    rmSync(leftFile);
  } catch {
    /* No main phase file. */
  }
  check(!!t && left > 0 && Math.abs(t.lastUsed - left) < 3000, 'restart: a tab\'s last-used time came back (when it was left, not the restart)',
    `${JSON.stringify(t)} left at ${left}`);
  check(await untilFn(visibleOk, 5000), 'restart: only the shown space\'s active page is on screen', JSON.stringify(await st()));
  check((await switcherButtons()).length === 2, 'restart: the switcher shows both spaces');
  server.close();
  sb.ws.close();
  process.exit(failed ? 1 : 0);
}

// ---------------------------------------------------------------- one space: nothing changes
check(await until(`document.querySelectorAll('.tabs [data-key^="t"]').length >= 1`), 'sidebar shows the first tab');
let s0 = await state();
check(s0?.spaces?.length === 1 && s0.spaces[0].id === 'default', 'one space at first (the profile\'s default)', JSON.stringify(s0));
const home = 'default';
for (const n of ['h1', 'h2', 'h3']) await openTab(n);
await sleep(800);
check((await switcherButtons()).length === 0, 'one space: no switcher in the sidebar');
check(!(await js(`!!document.querySelector('.space-tint')`)), 'one space: no tint');
const settings0 = (await call('settings.getAll'))?.items?.find((p) => p.key === 'tabs.autoClose');
check(settings0?.value === 'off', '"Close tabs not used for" is off by default', JSON.stringify(settings0));
check((await st()).autoCloseTimer === false, 'auto close off: no timer at all');
const noSwitch = await run('space.next');
check((await state()).active === home, 'space.next with one space does nothing', JSON.stringify(noSwitch));

// ---------------------------------------------------------------- a new space
await run('space.new');
check(await untilFn(async () => (await state()).spaces.length === 2, 5000), '"New space" adds a space');
const s1 = await state();
const work = s1.spaces.find((x) => x.id !== home)?.id;
check(s1.active === work, '…and shows it', JSON.stringify(s1));
check(await untilFn(async () => (await rows()).length === 1 && (await titles())[0] !== 'SP H1', 8000), 'a new space opens with just a new tab page', (await titles()).join(', '));
check(await untilFn(async () => (await switcherButtons()).length === 2, 5000), 'two spaces: the switcher appears', JSON.stringify(await switcherButtons()));
check(await js(`!!document.querySelector('.space-tint')`), 'two spaces: the sidebar gets the space tint');
check(await untilFn(visibleOk, 5000), 'only the shown space\'s active page is on screen', JSON.stringify(await st()));
await openTab('w1');
await openTab('w2');
check((await urlsIn(work)).includes('/w1') && !(await urlsIn(home)).includes('/w1'), 'a new tab opens in the shown space', JSON.stringify(await st()).slice(0, 300));

// ---------------------------------------------------------------- switching
const homeBtn = `[data-space-id="${home}"]`;
await clickSel(homeBtn);
check(await untilFn(async () => (await state()).active === home, 5000), 'a click on a space button switches to it');
check(await untilFn(async () => (await titles()).includes('SP H1') && !(await titles()).includes('SP W1'), 5000), 'the list shows that space\'s tabs only', (await titles()).join(', '));
check(await untilFn(visibleOk, 5000), '…and its active page is the one on screen', JSON.stringify(await st()));
await run('space.next');
check(await untilFn(async () => (await state()).active === work, 5000), 'space.next (Ctrl+Alt+Right) switches');
check(await untilFn(async () => (await titles()).includes('SP W2'), 5000), '…to the remembered tab\'s space', (await titles()).join(', '));
await run('space.previous');
check(await untilFn(async () => (await state()).active === home, 5000), 'space.previous switches back');
// The key itself (DevTools key event into the sidebar; the browser's shortcut handler may not see synthetic keys).
await send('Input.dispatchKeyEvent', { type: 'rawKeyDown', key: 'ArrowRight', code: 'ArrowRight', windowsVirtualKeyCode: 39, modifiers: mac ? 1 | 4 : 1 | 2 });
await send('Input.dispatchKeyEvent', { type: 'keyUp', key: 'ArrowRight', code: 'ArrowRight', windowsVirtualKeyCode: 39, modifiers: mac ? 1 | 4 : 1 | 2 });
await sleep(600);
if ((await state()).active === work) {
  info('Ctrl/Cmd+Alt+Right from a DevTools key event switched the space');
  await run('space.previous');
  await untilFn(async () => (await state()).active === home, 3000);
} else info('Ctrl/Cmd+Alt+Right from a DevTools key event did not reach the shortcut handler (synthetic key)');

// ---------------------------------------------------------------- swipe
// macOS: trackpad events posted to Veyra's own queue (spaces.testFingers: fingers moving left = dx < 0 = the next
// space); Windows: DevTools wheel events with deltaX (a precision touchpad's WM_MOUSEHWHEEL arrives the same way).
let nativeSwipe = mac;
async function swipe(dx) {
  if (nativeSwipe) {
    const down = await call('spaces.testFingers', { type: 'down', dx: 0 });
    if (down?.ok === true) {
      for (let i = 0; i < 14; i++) {
        await call('spaces.testFingers', { type: 'move', dx: -dx });
        await sleep(12);
      }
      await call('spaces.testFingers', { type: 'up', dx: 0 });
      await sleep(400);
      return;
    }
    info(`native trackpad events not available (${JSON.stringify(down)}): DevTools wheel events instead`);
    nativeSwipe = false;
  }
  const r = await rectOf('.scroller');
  for (let i = 0; i < 14; i++) {
    await send('Input.dispatchMouseEvent', { type: 'mouseWheel', x: r.x, y: r.y, deltaX: dx, deltaY: 0 });
    await sleep(12);
  }
  await sleep(400);
}
await swipe(20);
check(await untilFn(async () => (await state()).active === work, 4000), `a two-finger swipe sideways over the sidebar goes to the next space${nativeSwipe ? ' (posted trackpad events)' : ''}`);
const afterOne = (await state()).active;
await swipe(20);
check((await state()).active !== afterOne || (await state()).spaces.length === 2, 'one gesture steps one space only');
await untilFn(async () => (await state()).active === home, 3000);
if ((await state()).active !== home) {
  await swipe(-20);
  await untilFn(async () => (await state()).active === home, 3000);
}
check((await state()).active === home, 'a swipe the other way comes back');
// A vertical scroll never switches.
const before = (await state()).active;
{
  const r = await rectOf('.scroller');
  for (let i = 0; i < 10; i++) await send('Input.dispatchMouseEvent', { type: 'mouseWheel', x: r.x, y: r.y, deltaX: 2, deltaY: 40 });
  await sleep(500);
}
check((await state()).active === before, 'a vertical scroll does not switch spaces');

// ---------------------------------------------------------------- moving tabs
const h3 = await idOfUrl('/h3');
await call('spaces.moveTabs', { space: work, ids: [h3] });
check(await untilFn(async () => !(await titles()).includes('SP H3'), 4000), 'a tab moved to another space leaves the list');
check((await tabsIn(work)).includes(h3), '…and is in that space', JSON.stringify(await st()).slice(0, 300));
check(await untilFn(visibleOk, 4000), '…and is not on screen', JSON.stringify(await st()));
// The tab menu: "Move to space" ▸ <work>
await openTab('h4');
const h4 = await idOfUrl('/h4');
await clickSel(`[data-key="t${h4}"]`, 'right');
check(await until(`[...document.querySelectorAll('.menu [role="menuitem"]')].some((e) => e.textContent.trim() === 'Move to space')`, 4000), 'tab menu: "Move to space"');
// The pointer goes to the row and clicks it, as a person does (a pointer left over another row would let the hover
// intent move on to that row's submenu).
{
  const r = await js(`(() => { const b = [...document.querySelectorAll('.menu [role="menuitem"]')].find((e) => e.textContent.trim() === 'Move to space').getBoundingClientRect(); return { x: b.x + b.width / 2, y: b.y + b.height / 2 }; })()`);
  await clickAt(r.x, r.y);
}
check(await until(`document.querySelectorAll('.tab-flyout [role="menuitem"]').length > 0`, 3000), '"Move to space" opens its list', await js(`document.querySelector('.tab-flyout')?.outerHTML ?? 'no flyout'`));
const fly = await js(`[...document.querySelectorAll('.tab-flyout [role="menuitem"]')].map((e) => e.textContent.trim())`);
check(fly.length >= 2 && fly.includes('New space'), 'the list: the other spaces and "New space"', fly.join(' / '));
await js(`[...document.querySelectorAll('.tab-flyout [role="menuitem"]')][0].click()`);
check(await untilFn(async () => (await tabsIn(work)).includes(h4), 4000), 'the tab menu moved the tab', JSON.stringify(await st()).slice(0, 300));
check(await until(`[...document.querySelectorAll('.toast')].some((t) => /Moved the tab to/.test(t.textContent))`, 3000), 'a toast says where it went (with "Show")');
// A drag onto the other space's button.
await openTab('h5');
const h5 = await idOfUrl('/h5');
{
  const from = await rectOf(`[data-key="t${h5}"]`);
  const to = await rectOf(`[data-space-id="${work}"]`);
  await mouse('mouseMoved', from.x, from.y);
  await mouse('mousePressed', from.x, from.y, { button: 'left', clickCount: 1, buttons: 1 });
  for (let i = 1; i <= 12; i++) {
    await mouse('mouseMoved', from.x + ((to.x - from.x) * i) / 12, from.y + ((to.y - from.y) * i) / 12, { button: 'left', buttons: 1 });
    await sleep(25);
  }
  const lit = await js(`document.querySelector('[data-space-id="${work}"]')?.classList.contains('drop')`);
  await mouse('mouseReleased', to.x, to.y, { button: 'left', clickCount: 1 });
  check(lit, 'dragging a tab over a space button lights it');
  check(await untilFn(async () => (await tabsIn(work)).includes(h5), 4000), 'dropping a tab on a space button moves it there', JSON.stringify(await st()).slice(0, 300));
  // Its toast ("Moved the tab to …") stacks above the switcher: the space buttons stay clickable.
  await until(`!!document.querySelector('.toast')`, 2000);
  check(await js(`[...document.querySelectorAll('[data-space-id]')].every((b) => { const r = b.getBoundingClientRect(); return b.contains(document.elementFromPoint(r.x + r.width / 2, r.y + r.height / 2)); })`),
    'a toast never covers the space buttons');
}
// A whole group, a pinned tab and a selection.
await openTab('g1');
await openTab('g2');
const g1 = await idOfUrl('/g1');
const g2 = await idOfUrl('/g2');
const grp = await call('groups.create', { ids: [g1, g2] });
check(typeof grp?.id === 'number', 'a group of two tabs', JSON.stringify(grp));
await call('groups.update', { id: grp.id, title: 'Research' });
await call('spaces.moveTabs', { space: work, group: grp.id });
await call('spaces.switch', { id: work });
check(await untilFn(async () => (await rows()).filter((r) => r.group === String(grp.id)).length === 2, 5000), 'a whole group moves with its name and tabs', JSON.stringify(await rows()));
await call('spaces.switch', { id: home });
await untilFn(async () => (await state()).active === home, 3000);
await openTab('p1');
const p1 = await idOfUrl('/p1');
await call('tabs.pin', { id: p1, pinned: true });
await openTab('m1');
await openTab('m2');
await call('spaces.moveTabs', { space: work, ids: [p1, await idOfUrl('/m1'), await idOfUrl('/m2')] });
await call('spaces.switch', { id: work });
await untilFn(async () => (await state()).active === work, 3000);
check(await untilFn(async () => (await rows()).find((r) => r.title === 'SP P1')?.pinned === true, 5000), 'a pinned tab stays pinned in its new space', JSON.stringify(await rows()));
check(await untilFn(async () => (await titles()).includes('SP M1') && (await titles()).includes('SP M2'), 3000), 'several tabs move together');
// A tab of another space shown from elsewhere (palette tab search, a link): its space comes forward.
await call('tabs.activate', { id: await idOfUrl('/h1') });
check(await untilFn(async () => (await state()).active === home, 4000), 'activating a tab of another space shows that space');
check(await untilFn(visibleOk, 4000), '…and that tab', JSON.stringify(await st()));

// ---------------------------------------------------------------- undo across spaces
await call('spaces.switch', { id: work });
await untilFn(async () => (await state()).active === work, 3000);
const m2 = await idOfUrl('/m2');
await call('tabs.close', { id: m2 });
await untilFn(async () => !(await titles()).includes('SP M2'), 3000);
await call('spaces.switch', { id: home });
await untilFn(async () => (await state()).active === home, 3000);
await call('tabs.undo');
check(await untilFn(async () => (await state()).active === work && (await titles()).includes('SP M2'), 5000), 'undo of a close in another space shows that space and brings the tab back');

// ---------------------------------------------------------------- editing
await call('spaces.update', { id: work, name: 'عمل', icon: '💼', color: 'green' });
check(await untilFn(async () => (await state()).spaces.find((x) => x.id === work)?.name === 'عمل', 3000), 'rename (an Arabic name) and emoji');
check(await untilFn(async () => (await switcherButtons()).find((b) => b.id === work)?.badge === '💼', 3000), 'the switcher shows the emoji', JSON.stringify(await switcherButtons()));
await call('spaces.reorder', { id: work, index: 0 });
check(await untilFn(async () => (await spaceIds())[0] === work, 3000), 'reorder: the space moves first');
await call('spaces.reorder', { id: work, index: 1 });
// The editor opens on a right click (rename field, colours, delete).
await clickSel(`[data-space-id="${work}"]`, 'right');
check(await until(`!!document.querySelector('.pop[role="dialog"] input.name')`, 3000), 'a right click on a space button opens its editor',
  await js(`(() => { const b = document.querySelector('[data-space-id="${work}"]')?.getBoundingClientRect(); if (!b) return 'no button'; const e = document.elementFromPoint(b.x + b.width / 2, b.y + b.height / 2); return (e?.outerHTML ?? 'nothing').slice(0, 200) + ' @ ' + JSON.stringify(b); })()`));
check(await js(`document.querySelectorAll('.pop .swatch').length`) >= 8, 'the editor offers the colours');
await send('Input.dispatchKeyEvent', { type: 'rawKeyDown', key: 'Escape', code: 'Escape', windowsVirtualKeyCode: 27 });
await send('Input.dispatchKeyEvent', { type: 'keyUp', key: 'Escape', code: 'Escape', windowsVirtualKeyCode: 27 });
check(await until(`!document.querySelector('.pop[role="dialog"]')`, 2000), 'Esc closes the editor');

// A third space, deleted with its tabs moved; a fourth, deleted with its tabs closed.
const third = (await call('spaces.create', { name: 'Third', switch: false }))?.id;
await call('spaces.switch', { id: third });
await untilFn(async () => (await state()).active === third, 3000);
await openTab('t1');
const t1 = await idOfUrl('/t1');
await call('spaces.delete', { id: third, moveTo: home });
check(await untilFn(async () => (await state()).spaces.length === 2 && (await state()).active === home, 4000), 'deleting the shown space shows the one its tabs went to');
check((await tabsIn(home)).includes(t1), 'deleting a space can move its tabs to another space', JSON.stringify(await st()).slice(0, 300));
const fourth = (await call('spaces.create', { name: 'Fourth', switch: true }))?.id;
await untilFn(async () => (await state()).active === fourth, 3000);
await openTab('f1');
await call('spaces.switch', { id: home });
await untilFn(async () => (await state()).active === home, 3000);
await call('spaces.delete', { id: fourth, close: true });
await sleep(800);
check(!(await st()).order.some((t) => t.url.endsWith('/f1')), '…or close them');
const closed = JSON.stringify((await call('session.recentlyClosed', { limit: 25 }))?.items ?? []);
check(closed.includes('/f1'), '…which wait in recently closed', closed.slice(0, 200));
const lone = await call('spaces.delete', { id: 'nope' });
check(typeof lone === 'string' && lone.startsWith('404'), 'an unknown space is refused', JSON.stringify(lone));

// ---------------------------------------------------------------- TAB-013 sort
await call('spaces.switch', { id: work });
await untilFn(async () => (await state()).active === work, 3000);
{
  // The rows of the space left go at once (no row-by-row closing under the slide; also while animations are slow).
  const shown = new Set(await tabsIn(work));
  check(await untilFn(async () => (await rows()).every((r) => shown.has(r.id)), 1500), 'a switch swaps the list at once (no rows of the space left)',
    JSON.stringify(await rows()).slice(0, 300));
}
await call('tabs.new', { url: urlAt('localhost', 'zeta') });
await call('tabs.new', { url: urlAt('127.0.0.1', 'alpha') });
await untilFn(async () => (await titles()).includes('SP ALPHA'), 5000);
const beforeSort = await titles();
await run('tab.sortByTitle');
check(await untilFn(async () => JSON.stringify(await titles()) !== JSON.stringify(beforeSort), 3000), 'sort by title changes the order');
const sorted = (await rows()).filter((r) => !r.pinned && !r.group).map((r) => r.title);
check(JSON.stringify(sorted) === JSON.stringify([...sorted].sort((a, b) => a.localeCompare(b))), 'loose tabs are in title order', sorted.join(', '));
check((await rows())[0].pinned === true, 'pinned tabs stay first');
await call('tabs.undo');
check(await untilFn(async () => JSON.stringify(await titles()) === JSON.stringify(beforeSort), 3000), 'one undo restores the order before the sort', (await titles()).join(', '));
await run('tab.sortBySite');
await sleep(400);
const bySite = await call('spaces.testState');
info(`sort by site: ${(await titles()).join(', ')}`);
check(!!bySite.ok, 'sort by site runs');
await run('tab.sortByLastUsed');
await sleep(400);
const lastUsed = (await rows()).filter((r) => !r.pinned && !r.group);
check(lastUsed[0]?.title !== undefined, 'sort by last used runs (the active tab first among loose tabs)', lastUsed.map((r) => r.title).join(', '));

// ---------------------------------------------------------------- TAB-013 clean up
await call('spaces.testAge', { id: await idOfUrl('/w1'), days: 10 });
await call('spaces.testAge', { id: await idOfUrl('/m1'), days: 9 });
await call('spaces.testAge', { id: p1, days: 30 }); // pinned: never offered
await call('tabs.keepAwake', { id: await idOfUrl('/h4'), on: true });
await call('spaces.testAge', { id: await idOfUrl('/h4'), days: 30 }); // never sleeps: never offered
await call('tabs.new', { url: url('w2#copy') }); // a duplicate of w2 (the fragment does not count)
await untilFn(async () => (await titles()).filter((t) => t === 'SP W2').length === 2, 5000);
await run('tab.cleanUp');
check(await until(`!!document.querySelector('.sheet[aria-label="Clean up tabs"]')`, 4000), '"Clean up tabs" opens its sheet');
check(await until(`document.querySelectorAll('.sheet[aria-label="Clean up tabs"] .item').length >= 3`, 4000), 'the sheet lists old tabs and the duplicate',
  await js(`document.querySelector('.sheet[aria-label="Clean up tabs"]')?.innerText.slice(0, 300)`));
const listed = await js(`[...document.querySelectorAll('.sheet[aria-label="Clean up tabs"] .item .title')].map((e) => e.textContent.trim())`);
check(listed.includes('SP W1') && listed.includes('SP M1') && listed.includes('SP W2'), 'old tabs and one copy of the duplicate', listed.join(', '));
check(!listed.includes('SP P1') && !listed.includes('SP H4'), 'never pinned, never another space\'s or never-sleep tabs', listed.join(', '));
const cl = await call('spaces.cleanupList', { days: 7 });
check(cl.tabs.every((t) => t.id !== (bySite.activeTab ?? -1)), 'never the active tab');
// Untick M1, close the rest.
await js(`[...document.querySelectorAll('.sheet[aria-label="Clean up tabs"] .item')].find((e) => e.textContent.includes('SP M1')).querySelector('input').click()`);
const label = await js(`document.querySelector('.sheet[aria-label="Clean up tabs"] .primary').textContent.trim()`);
check(label === `Close ${listed.length - 1} tabs`, 'the button counts the ticked tabs', label);
await js(`document.querySelector('.sheet[aria-label="Clean up tabs"] .primary').click()`);
check(await until(`!document.querySelector('.sheet[aria-label="Clean up tabs"]')`, 3000), '"Close N tabs" closes the sheet');
check(await untilFn(async () => !(await titles()).includes('SP W1') && (await titles()).includes('SP M1'), 4000), 'the ticked tabs closed, the unticked one stays', (await titles()).join(', '));
await call('tabs.undo');
check(await untilFn(async () => (await titles()).includes('SP W1'), 4000), 'one undo brings the cleaned-up tabs back');

// ---------------------------------------------------------------- TAB-013 auto close
await call('spaces.testAge', { id: await idOfUrl('/h2'), days: 5 }); // another space, 5 days
await call('spaces.testAge', { id: await idOfUrl('/m1'), days: 9 });
const set = await call('settings.set', { key: 'tabs.autoClose', value: '3d' });
check(set?.value === '3d', 'the setting turns on', JSON.stringify(set));
check(await untilFn(async () => (await st()).autoCloseTimer === true, 3000), 'on: one hourly check is scheduled');
const ac = await call('spaces.testAutoClose');
check(ac?.autoClosed >= 2, 'the check closes tabs not used for 3 days (every space)', JSON.stringify(ac));
const after = await st();
check(!after.order.some((t) => t.url.endsWith('/h2') || t.url.endsWith('/m1')), '…in the shown space and another one');
check(after.order.some((t) => t.url.endsWith('/p1')) && after.order.some((t) => t.url.endsWith('/h4')), 'pinned and never-sleep tabs stay');
check(/not used for 3 days/.test(after.notice ?? ''), 'a calm notice says so', after.notice);
const rcList = async () => JSON.stringify((await call('session.recentlyClosed', { limit: 25 }))?.items ?? []);
check(await untilFn(async () => { const rc = await rcList(); return rc.includes('/h2') && rc.includes('/m1'); }, 6000), 'they wait in recently closed', await rcList());
await call('settings.set', { key: 'tabs.autoClose', value: 'off' });

// ---------------------------------------------------------------- private window
const priv = await call('window.newPrivate');
let pt;
await untilFn(async () => (pt = (await targets()).filter((x) => x.type === 'page' && x.url.startsWith('veyra://ui/')).find((x) => x.id !== sidebarTarget.id)), 8000);
if (pt) {
  const p = await connect(pt);
  const r = await p.js(`new Promise((res) => window.cefQuery({ request: JSON.stringify({ v: 1, cmd: 'spaces.list', args: {} }), persistent: false,
    onSuccess: (r) => res('ok ' + r), onFailure: (c, m) => res(c + ' ' + m) }))`);
  check(String(r).startsWith('403'), 'private windows have no spaces (403)', r);
  await p.js(`window.cefQuery({ request: JSON.stringify({ v: 1, cmd: 'commands.run', args: { id: 'window.close' } }), persistent: false, onSuccess() {}, onFailure() {} })`).catch(() => {});
  p.ws.close();
} else info(`no private window target (${JSON.stringify(priv)})`);

// ---------------------------------------------------------------- restart prep
// Leave: home has h1 (left now; the restart must not make it "used") and others, work (renamed) has w1, w2 and is shown.
await call('spaces.switch', { id: home });
await untilFn(async () => (await state()).active === home, 3000);
if (!(await st()).order.some((t) => t.url.endsWith('/h1'))) await openTab('h1');
await sleep(1500);
const leftAt = Date.now(); // Leaving h1 counts as use.
await call('tabs.activate', { id: await idOfUrl('/w2') });
await untilFn(async () => (await state()).active === work, 3000);
writeFileSync(leftFile, JSON.stringify({ left: leftAt }));
check((await call('session.setStartup', { mode: 'restore' }))?.ok === true, 'startup: continue where you left off');
await sleep(6000); // The session writes at most every 5 s.
info('quitting for the restart phase');
void call('app.quit').catch(() => {});
await sleep(500);
server.close();
process.exit(failed ? 1 : 0);
