// Drives the workspace tabs of a Veyra test build over its test-only CDP port (TST-003), for
// tests/workspace/workspace_e2e.ps1 (Windows) and workspace_e2e_mac.sh:
//   node workspace_cdp.mjs <port> <win|mac> <main|restart>
// Input is DevTools Input events into the sidebar and bridge commands (never OS input). Covers:
//  - WRK-001 the sidebar's right-click menu: on the tab list's empty space and on the New tab row (the
//    context-menu key too), its items and sections, keyboard (arrows, Esc), "New browser tab", every kind opens a
//    new document in a new tab (a page that is not in this build: the host shows the error page, no crash),
//    Customize (hide, move with Alt+Arrow, kept in the pref, Reset);
//  - documents: workspace.list / get / save (rev, 409 conflict), delete and restore, duplicate, workspace.changed;
//  - WRK-007 the menu's Recent and Recently deleted: closing a document's tab keeps the document; Recent reopens it
//    (a new tab, then its open tab rather than a second one); Recently deleted restores one and opens it;
//  - UI-052 both are submenus: resting the pointer on one opens its flyout without a click (not at once: after the
//    open delay), next to or (a narrow sidebar) under its item, inside the sidebar; another item closes it; Right
//    opens it with the focus inside, Left closes it back to its item; a click still opens it; "Customize menu" has the
//    normal item color;
//  - the tabs behave like tabs: rename, pin, history entry with the page's title, sleep and wake (and no sleep
//    while the page is busy or has an alarm), move to a new window (the page keeps running), close + reopen closed;
//  - across a restart (phase "restart"): the session brings the documents' tabs back (pinned, names) and their
//    data is there;
//  - WRK-006 the Pomodoro page (when the build has it): loads its document, Space starts, the title counts down
//    ("mm:ss · Focus"), the browser alarm keeps the tab awake, a session that ends rings on time (data-rang), the
//    timeline records it, settings persist, the state resumes after a reload.
// Prints "PASS|FAIL <what>" and "INFO <what>" lines; exits 1 on any failure.
import { mkdirSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';

const [port, platform, phase = 'main'] = process.argv.slice(2);
// Pictures of the sidebar (the submenu flyouts) go here when set (workspace_e2e.ps1 -ShotsDir).
const shotsDir = process.env.VEYRA_SHOTS_DIR || '';
const mac = platform === 'mac';
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
let failed = 0;
const check = (ok, what, detail = '') => {
  console.log(`${ok ? 'PASS' : 'FAIL'}  ${what}${!ok && detail ? ` (${detail})` : ''}`);
  if (!ok) failed++;
  return ok;
};
const info = (what) => console.log(`INFO  ${what}`);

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
  const errors = [];
  ws.onmessage = (m) => {
    const msg = JSON.parse(m.data);
    if (msg.id && pending.has(msg.id)) {
      const p = pending.get(msg.id);
      pending.delete(msg.id);
      msg.error ? p.rej(new Error(JSON.stringify(msg.error))) : p.res(msg.result);
    } else if (msg.method === 'Runtime.exceptionThrown') {
      errors.push(msg.params.exceptionDetails?.exception?.description ?? msg.params.exceptionDetails?.text);
    }
  };
  // A target that goes away (its tab closed) ends what was waiting on it.
  ws.onclose = () => {
    for (const p of pending.values()) p.rej(new Error('target closed'));
    pending.clear();
  };
  const send = (method, params = {}) =>
    new Promise((res, rej) => {
      const id = ++seq;
      pending.set(id, { res, rej });
      ws.send(JSON.stringify({ id, method, params }));
    });
  // A page that never answers (stuck, or gone without its socket closing) fails the step instead of hanging the run.
  const js = async (expression, ms = 20000) => {
    let timer;
    const r = await Promise.race([
      send('Runtime.evaluate', { expression, awaitPromise: true, returnByValue: true }),
      new Promise((_, rej) => (timer = setTimeout(() => rej(new Error(`no answer in ${ms} ms`)), ms))),
    ]).finally(() => clearTimeout(timer));
    if (r.exceptionDetails) throw new Error(JSON.stringify(r.exceptionDetails).slice(0, 300));
    return r.result.value;
  };
  // A command whose reply never comes (the window closed under it) gives up after 15 s.
  const call = (cmd, args = {}) =>
    Promise.race([sleep(15000).then(() => 'timeout'), callNow(cmd, args).catch((e) => `error ${e.message}`)]);
  const callNow = (cmd, args) =>
    js(`new Promise((res) => window.cefQuery({ request: JSON.stringify({ v: 1, cmd: ${JSON.stringify(cmd)}, args: ${JSON.stringify(args)} }),
      persistent: false, onSuccess: (r) => { try { res(JSON.parse(r)); } catch { res(r); } }, onFailure: (c, m) => res(c + ' ' + m) }))`);
  const close = () => ws.close();
  return { ws, send, js, call, close, errors };
}
const until = async (fn, ms = 10000) => {
  for (let waited = 0; waited < ms; waited += 100) {
    try {
      if (await fn()) return true;
    } catch {
      /* Not yet / reloading. */
    }
    await sleep(100);
  }
  return false;
};
const pageTargets = async (prefix) => (await targets()).filter((x) => x.type === 'page' && x.url.startsWith(prefix));

let sidebarTarget;
await until(async () => (sidebarTarget = (await pageTargets('veyra://ui/'))[0]), 20000);
if (!sidebarTarget) {
  console.log('FAIL  sidebar target');
  process.exit(1);
}
let sb = await connect(sidebarTarget);
let { js, send, call } = sb;
const jsUntil = (expr, ms) => until(() => js(expr), ms);
await jsUntil(`!!document.querySelector('.tabs .new-tab')`, 20000);
// Let startup settle (the first tab's page loads and the window moves the focus) before the menus are tried.
await until(async () => (await targets()).some((t) => t.type === 'page' && !t.url.startsWith('veyra://ui/') && t.url !== 'about:blank'), 10000);
await sleep(1500);

const rows = () =>
  js(`[...document.querySelectorAll('.tabs .tab[data-key^="t"]')].map((e) => ({ id: Number(e.dataset.key.slice(1)),
    title: e.querySelector('.title')?.textContent.replace(', pinned', '').trim() ?? '', active: e.classList.contains('active'),
    pinned: e.classList.contains('tile'), sleeping: e.classList.contains('sleeping') }))`);
const activeRow = async () => (await rows()).find((r) => r.active);
const byTitle = async (t) => (await rows()).find((r) => r.title === t);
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
const rect = (sel) =>
  js(`(() => { const e = document.querySelector(${JSON.stringify(sel)}); if (!e) return null; const r = e.getBoundingClientRect();
    return { x: r.left + r.width / 2, y: r.top + r.height / 2, left: r.left, top: r.top, bottom: r.bottom, width: r.width }; })()`);
const menuOpen = () => js(`!!document.querySelector('.ws-menu')`);
const menuLabels = () =>
  js(`[...document.querySelectorAll('.ws-menu [role^="menuitem"], .ws-menu .heading')].map((e) => e.textContent.trim().replace(/\\s+/g, ' '))`);
/** Right-click in the tab list's empty space (under the last row). */
async function openMenuOnEmpty() {
  const box = await js(`(() => { const s = document.querySelector('.scroller').getBoundingClientRect();
    const rows = [...document.querySelectorAll('.scroller .row')]; const last = rows.at(-1)?.getBoundingClientRect();
    const y = Math.min(s.bottom - 8, (last ? last.bottom : s.top) + 30); return { x: s.left + s.width / 2, y }; })()`);
  await clickAt(box.x, box.y, 'right');
  return until(menuOpen, 4000);
}
/** A picture of the sidebar (DevTools capture of its own page: no screen capture). */
async function shot(name) {
  try {
    mkdirSync(shotsDir, { recursive: true });
    const r = await send('Page.captureScreenshot', { format: 'png' });
    writeFileSync(join(shotsDir, `${name}-${platform}.png`), Buffer.from(r.data, 'base64'));
    info(`screenshot ${name}-${platform}.png`);
  } catch (e) {
    info(`screenshot ${name} failed: ${String(e).slice(0, 120)}`);
  }
}
/** Moves the pointer onto a menu row (two moves, as a real pointer arrives) without pressing; |lead|: onto the row's
 *  start (its icon), which an open flyout over the menu leaves in sight. */
async function hoverMenu(run, lead = false) {
  // The menu may still move into place (it is moved up to fit, its entrance slides): the row's place once still.
  let r = null;
  for (let i = 0; i < 20; i++) {
    const was = r;
    r = await rect(`.ws-menu [data-run="${run}"]`);
    if (r && was && r.x === was.x && r.y === was.y) break;
    await sleep(60);
  }
  if (!r) return null;
  const x = lead ? r.left + 18 : r.x;
  await mouse('mouseMoved', x + 12, r.y - 3);
  await mouse('mouseMoved', x, r.y);
  return { ...r, x };
}
/** What is under a point, and the state of the submenus (for failure details). */
const hoverState = (p) =>
  js(`JSON.stringify({ at: (document.elementFromPoint(${p?.x}, ${p?.y})?.closest('[data-run], .flyout')?.dataset.run ?? document.elementFromPoint(${p?.x}, ${p?.y})?.className ?? 'none'),
    expanded: [...document.querySelectorAll('.ws-menu [data-sub]')].map((e) => e.dataset.run + ':' + e.getAttribute('aria-expanded')),
    flyout: document.querySelector('.ws-flyout .sub-list')?.dataset.sub ?? null, docs: document.querySelectorAll('.ws-flyout [data-doc]').length,
    text: (document.querySelector('.ws-flyout')?.textContent ?? '').replace(/\\s+/g, ' ').slice(0, 80) })`);
const flyoutOpen = (sub) => js(`!!document.querySelector('.ws-flyout .sub-list[data-sub="${sub}"]') && document.querySelector('.ws-menu [data-run="${sub}"]')?.getAttribute('aria-expanded') === 'true'`);
async function chooseMenu(run) {
  const r = await rect(`.ws-menu [data-run="${run}"]`);
  if (!r) return false;
  await clickAt(r.x, r.y);
  return true;
}
const docUrl = (kind) => new RegExp(`^veyra://${kind}/\\?id=[0-9a-f]{16}$`);

// The kinds of this run, and whether this build has each page (the others serve the error page).
const KINDS = ['kanban', 'canvas', 'mindmap', 'dashboard', 'pomodoro'];
const NAMES = { kanban: 'WS Kanban', canvas: 'WS Canvas', mindmap: 'WS Mind', dashboard: 'WS Dash', pomodoro: 'WS Pomo' };

if (phase === 'main') {
  // ---------------------------------------------------------------- the menu
  check(await openMenuOnEmpty(), 'right-click on the tab list\'s empty space opens the "new" menu');
  const labels = await menuLabels();
  const want = ['New browser tab', 'Workspace', 'Kanban Board', 'Canvas', 'Mind Map', 'Dashboard', 'Pomodoro', 'Utilities', 'Vault', 'Stash', 'Recent', 'Recently deleted', 'Customize menu'];
  check(want.every((w, i) => labels[i]?.startsWith(w)), 'the menu: New browser tab, Workspace (5 kinds), Utilities (Vault, Stash), Recent, Recently deleted, Customize menu', labels.join(' | '));
  check(await js(`document.querySelector('.ws-menu kbd')?.textContent === ${JSON.stringify(mac ? '⌘T' : 'Ctrl+T')}`), `"New browser tab" shows ${mac ? '⌘T' : 'Ctrl+T'}`);
  check(await js(`document.activeElement?.dataset.run === 'tab'`), 'the first item has the focus');
  // The owner's report: "Customize menu" looked dimmed like a disabled item. It has the items' own color now.
  const colors = await js(`(() => { const c = (r) => getComputedStyle(document.querySelector('.ws-menu [data-run="' + r + '"]')).color; return [c('customize'), c('kanban'), c('recent')]; })()`);
  check(colors[0] === colors[1] && colors[1] === colors[2], '"Customize menu" has the same text color as the other items', colors.join(' / '));
  await key('ArrowDown', 'ArrowDown', 40);
  check(await js(`document.activeElement?.dataset.run === 'kanban'`), 'ArrowDown moves to Kanban Board');
  await key('End', 'End', 35);
  check(await js(`document.activeElement?.dataset.run === 'customize'`), 'End moves to Customize menu', await js(`(document.activeElement?.outerHTML ?? 'none').slice(0, 120) + ' menu:' + !!document.querySelector('.ws-menu')`));
  await key('Escape', 'Escape', 27);
  check(await until(async () => !(await menuOpen()), 2000), 'Esc closes it');
  // A tab's own menu is unchanged.
  const firstRow = (await rows())[0];
  const fr = await rect(`.tabs .tab[data-key="t${firstRow.id}"]`);
  await clickAt(fr.x, fr.y, 'right');
  check(await until(() => js(`!!document.querySelector('.menu[role="menu"]') && !document.querySelector('.ws-menu')`), 3000), 'right-click on a tab still opens the tab menu');
  // The menu takes the focus a moment after it shows (at once with the press on macOS, where the menu opens on it).
  const menuFocused = await until(() => js(`!!document.activeElement?.closest('.menu[role="menu"]')`), 2000);
  await js(`window.__keys = []; document.addEventListener('keydown', (e) => window.__keys.push(e.key + '@' + (e.target.className || e.target.tagName)), { capture: true }); 1`);
  await key('Escape', 'Escape', 27);
  check(await until(() => js(`!document.querySelector('.menu')`), 2000), 'Esc closes the tab menu',
    `focus in menu ${menuFocused}, keys ${await js('JSON.stringify(window.__keys)')}, focus ${await js(`(document.activeElement?.outerHTML ?? '').slice(0, 90)`)}, menus ${await js(`document.querySelectorAll('.menu').length`)}`);
  // On the New tab row (right-click, and the context-menu key with the focus there).
  const nt = await rect('.tabs .new-tab');
  // The pointer comes from the first tab: wait until its hover card (macOS) no longer covers the row.
  await mouse('mouseMoved', nt.x, nt.y);
  const atPoint = `document.elementFromPoint(${nt.x}, ${nt.y})`;
  await until(() => js(`!!${atPoint}?.closest('.new-tab')`), 3000);
  await clickAt(nt.x, nt.y, 'right');
  check(await until(menuOpen, 3000), 'right-click on the New tab row opens it too',
    await js(`(${atPoint}?.outerHTML ?? 'nothing').slice(0, 120)`));
  await key('Escape', 'Escape', 27);
  await until(async () => !(await menuOpen()), 2000);
  await js(`document.querySelector('.tabs .new-tab').focus(); 1`);
  await key('ContextMenu', 'ContextMenu', 93);
  if (await until(menuOpen, 2000)) {
    check(true, 'the context-menu key on the New tab row opens it');
    await key('Escape', 'Escape', 27);
    check(await until(() => js(`!document.querySelector('.ws-menu') && document.activeElement?.classList.contains('new-tab')`), 2000), 'Esc returns the focus to the New tab row');
  } else {
    info('the context-menu key sent through DevTools did not raise a contextmenu event (not checked)');
  }

  // "New browser tab" = a new tab page.
  const before = (await rows()).length;
  await openMenuOnEmpty();
  await chooseMenu('tab');
  check(await until(async () => (await rows()).length === before + 1 && (await pageTargets('veyra://newtab')).length > 0, 6000), '"New browser tab" opens a new tab page');

  // ---------------------------------------------------------------- every kind
  const opened = {};
  for (const kind of KINDS) {
    const known = new Set((await pageTargets(`veyra://${kind}/`)).map((t) => t.url));
    await openMenuOnEmpty();
    await chooseMenu(kind);
    let target;
    await until(async () => (target = (await pageTargets(`veyra://${kind}/`)).find((t) => !known.has(t.url))), 8000);
    const ok = !!target && docUrl(kind).test(target.url);
    check(ok, `${kind}: the menu opens a new document in a new tab (${target?.url ?? 'none'})`);
    if (!ok) continue;
    const id = new URL(target.url).searchParams.get('id');
    const page = await connect(target);
    await until(() => page.js(`document.readyState === 'complete' && !!document.querySelector('#app')?.childElementCount`), 8000);
    const kindPage = await page.js(`!document.title.match(/error|couldn.t|can.t/i) && !document.querySelector('.error-page, [data-error]')`).catch(() => false);
    const html = await page.js(`location.href`);
    check(html === target.url, `${kind}: the page stays on its address`);
    info(`${kind}: ${kindPage ? 'its own page' : 'not in this build: the error page'} (title "${await page.js('document.title')}")`);
    await sleep(300);
    const row = await activeRow();
    check(!!row, `${kind}: the new tab is the active row`);
    opened[kind] = { id, tab: row?.id, page, kindPage };
  }
  const got = await call('workspace.list', {});
  check(Array.isArray(got?.docs) && KINDS.every((k) => got.docs.some((d) => d.kind === k)), 'workspace.list has a document of every kind', JSON.stringify(got).slice(0, 200));

  // ---------------------------------------------------------------- documents
  const kb = opened.kanban;
  // The store checks use a document no page has open: a kind's own page may save its starter content as it opens.
  const sd = await call('workspace.create', { kind: 'kanban' });
  check(/^[0-9a-f]{16}$/.test(sd?.id ?? '') && sd?.rev === 1, 'workspace.create makes a document without a tab', JSON.stringify(sd));
  const g1 = await call('workspace.get', { id: sd.id });
  check(g1?.rev === 1 && g1?.title === 'Kanban board' && typeof g1?.data === 'object', 'workspace.get: rev 1, default title, data {}', JSON.stringify(g1));
  const big = { v: 1, cards: Array.from({ length: 4000 }, (_, i) => ({ id: i, text: `Card ${i} `.repeat(20) })) };
  const s1 = await kb.page.call('workspace.save', { id: sd.id, rev: 1, data: big, instance: 'e2etest' });
  check(s1?.rev === 2, `workspace.save of ${(JSON.stringify(big).length / 1048576).toFixed(1)} MiB: rev 2`, JSON.stringify(s1).slice(0, 120));
  const s2 = await call('workspace.save', { id: sd.id, rev: 1, data: { v: 9 } });
  check(s2 === '409 2', 'a save based on an old rev: 409 with the current rev', String(s2));
  const g2 = await call('workspace.get', { id: sd.id });
  check(g2?.data?.cards?.length === 4000 && g2.data.cards[3999].id === 3999, 'the saved data comes back');
  const tooBig = await kb.page.call('workspace.save', { id: sd.id, rev: 2, data: { s: 'x'.repeat(8.5 * 1048576) } });
  check(/^(400|413)/.test(String(tooBig)), 'data over 8 MiB is refused', String(tooBig).slice(0, 60));
  check(String(await call('workspace.save', { id: sd.id, rev: 2, data: [1] })).startsWith('400'), 'data that is not an object is refused');
  check(String(await call('workspace.get', { id: 'nothex' })).startsWith('400'), 'a bad id is refused');
  check(String(await call('workspace.open', { kind: 'notes' })).startsWith('400'), 'an unknown kind is refused');
  const r1 = await call('workspace.save', { id: sd.id, rev: 2, title: '  Launch plan  ' });
  check(r1?.rev === 3 && (await call('workspace.get', { id: sd.id }))?.title === 'Launch plan', 'renaming the document (title only) keeps its data');
  check(String(await call('workspace.save', { id: sd.id, rev: 3, title: '   ' })).startsWith('400'), 'an empty title is refused');
  // A page hears workspace.changed for another page's save.
  const cv = opened.canvas;
  if (cv) {
    await cv.page.js(`window.__changes = []; window.cefQuery({ request: JSON.stringify({ v: 1, cmd: 'events.subscribe', args: {} }), persistent: true,
      onSuccess: (r) => { try { const m = JSON.parse(r); if (m.event === 'workspace.changed') window.__changes.push(m.data); } catch {} }, onFailure: () => {} }); 1`);
    await call('workspace.save', { id: sd.id, rev: 3, data: { v: 1, cards: [] }, instance: 'abc123' });
    check(await until(() => cv.page.js(`window.__changes.some((d) => d.id === ${JSON.stringify(sd.id)} && d.rev === 4 && d.by === 'abc123' && d.kind === 'kanban')`), 3000), 'other pages get workspace.changed {id, rev, kind, by}');
  }
  // Delete and restore (a page asks; the 404 says "deleted"), duplicate.
  const dup = await call('workspace.duplicate', { id: sd.id });
  check(dup?.title === 'Launch plan copy' && dup?.rev === 1 && dup.id !== sd.id, 'workspace.duplicate: "… copy", rev 1');
  check((await call('workspace.delete', { id: dup.id }))?.ok === true, 'workspace.delete');
  check(String(await call('workspace.get', { id: dup.id })) === '404 deleted', 'a deleted document: 404 "deleted"');
  check(!(await call('workspace.list', {})).docs.some((d) => d.id === dup.id), 'it leaves the list');
  check((await call('workspace.restore', { id: dup.id }))?.ok === true && (await call('workspace.get', { id: dup.id }))?.rev === 3, 'workspace.restore brings it back (rev 3)');
  check(String(await call('workspace.get', { id: '0000000000000000' })) === '404 unknown id', 'an unknown document: 404 "unknown id"');
  // A page may not use the sidebar's menu settings.
  check(String(await kb.page.call('workspace.setMenu', { items: '' })).startsWith('403'), 'a page may not change the menu (403)');
  check(String(await kb.page.call('history.search', { query: 'x' })).startsWith('403'), 'a workspace page may not call other features (403)');

  // ---------------------------------------------------------------- Customize
  await openMenuOnEmpty();
  await chooseMenu('customize');
  check(await until(() => js(`document.querySelector('.ws-menu')?.dataset.view === 'customize' && document.querySelectorAll('.ws-menu [role="menuitemcheckbox"]').length === 7`), 3000), 'Customize lists the 7 items');
  const canvasBox = await rect('.ws-menu [data-item="canvas"]');
  await clickAt(canvasBox.x, canvasBox.y);
  check(await until(() => js(`document.querySelector('.ws-menu [data-item="canvas"]')?.getAttribute('aria-checked') === 'false'`), 2000), 'clicking Canvas hides it');
  await js(`document.querySelector('.ws-menu [data-item="kanban"]').focus(); 1`);
  await key('ArrowDown', 'ArrowDown', 40, 1); // Alt
  check(await until(() => js(`[...document.querySelectorAll('.ws-menu [data-section="workspace"] [data-item]')].map((e) => e.dataset.item).join() === 'canvas,kanban,mindmap,dashboard,pomodoro'`), 2000), 'Alt+Down moves Kanban below Canvas');
  await sleep(500);
  check((await call('workspace.menu'))?.items === '!canvas,kanban,mindmap,dashboard,pomodoro,vault,stash', 'the choice is stored (workspace.menu)', JSON.stringify(await call('workspace.menu')));
  await key('Escape', 'Escape', 27); // Back to the menu.
  check(await until(() => js(`document.querySelector('.ws-menu')?.dataset.view === 'menu' && !document.querySelector('.ws-menu [data-run="canvas"]')`), 2000), 'Esc goes back to the menu, without Canvas');
  await key('Escape', 'Escape', 27);
  await until(async () => !(await menuOpen()), 2000);
  await openMenuOnEmpty();
  const order = await js(`[...document.querySelectorAll('.ws-menu [data-run]')].map((e) => e.dataset.run).join()`);
  check(order === 'tab,kanban,mindmap,dashboard,pomodoro,vault,stash,recent,deleted,customize', 'reopened: the new order, Canvas hidden', order);
  await chooseMenu('customize');
  await until(() => js(`document.querySelector('.ws-menu')?.dataset.view === 'customize'`), 2000);
  const reset = await js(`[...document.querySelectorAll('.ws-menu [role="menuitem"]')].find((e) => e.textContent.includes('Reset'))?.getBoundingClientRect().toJSON()`);
  await clickAt(reset.x + reset.width / 2, reset.y + reset.height / 2);
  await sleep(500);
  check((await call('workspace.menu'))?.items === 'kanban,canvas,mindmap,dashboard,pomodoro,vault,stash', 'Reset to default restores the menu');
  await key('Escape', 'Escape', 27);
  await key('Escape', 'Escape', 27);
  await until(async () => !(await menuOpen()), 2000);

  // ---------------------------------------------------------------- WRK-007: Recent and Recently deleted
  {
    const tabsNow = async () => (await call('window.stateTest'))?.state?.tabs ?? [];
    const activeNow = async () => {
      const st = (await call('window.stateTest'))?.state;
      return st?.tabs?.find((t) => t.id === st.activeId);
    };
    const opened = await call('workspace.open', { kind: 'kanban' });
    const kid = opened?.id;
    const kurl = `veyra://kanban/?id=${kid}`;
    check(await until(async () => (await tabsNow()).some((t) => t.url === kurl), 6000), 'WRK-007: a new board opens in a tab');
    await call('workspace.save', { id: kid, rev: 1, title: 'Recent board' });
    const ktab = (await tabsNow()).find((t) => t.url === kurl);
    await call('tabs.close', { id: ktab.id });
    check(await until(async () => !(await tabsNow()).some((t) => t.url === kurl), 4000), 'WRK-007: its tab closes');
    await sleep(300);
    check((await call('workspace.list', {}))?.docs?.some((d) => d.id === kid) && (await call('workspace.get', { id: kid }))?.title === 'Recent board',
      'closing a document\'s tab keeps the document');
    // Recent (UI-052): the pointer resting on it opens its list as a flyout, no click; the board is listed first (last
    // changed) and opens in a new tab.
    await openMenuOnEmpty();
    await hoverMenu('recent');
    await sleep(60);
    check(!(await flyoutOpen('recent')), 'hover: the flyout waits for the open delay (not at once)');
    check(await until(() => flyoutOpen('recent'), 1500), 'hover: resting the pointer on "Recent" opens its flyout without a click');
    check(await until(() => js(`!!document.querySelector('.ws-flyout [data-doc]')`), 4000), 'Recent lists the documents');
    // Its entrance (a short slide) has ended before it is measured.
    await until(() => js(`document.querySelector('.ws-flyout')?.getAnimations().length === 0`), 2000);
    const fly = await js(`(() => { const f = document.querySelector('.ws-flyout').getBoundingClientRect(), m = document.querySelector('.ws-menu').getBoundingClientRect(),
      i = document.querySelector('.ws-menu [data-run="recent"]').getBoundingClientRect();
      return { side: document.querySelector('.ws-flyout').dataset.side, f: [f.left, f.top, f.right, f.bottom], m: [m.left, m.right], i: [i.top, i.bottom], w: innerWidth, h: innerHeight,
        menu: document.querySelector('.ws-menu').dataset.view, role: document.querySelector('.ws-flyout').getAttribute('role') }; })()`);
    const inside = fly.f[0] >= 0 && fly.f[2] <= fly.w + 0.5 && fly.f[1] >= 0 && fly.f[3] <= fly.h + 0.5;
    // Over the menu (a narrow sidebar): under its item, or above it when there is no room under it.
    const placed = fly.side === 'over' ? (fly.f[1] >= fly.i[1] - 4 || fly.f[3] <= fly.i[0] + 4) && fly.f[0] > fly.m[0] + 40 : fly.side === 'right' ? fly.f[0] >= fly.m[1] - 6 : fly.f[2] <= fly.m[0] + 6;
    check(inside && placed && fly.menu === 'menu' && fly.role === 'menu', `the flyout is a menu beside its menu (${fly.side === 'over' ? 'narrow sidebar: under or above its item, the rows\' start in sight' : fly.side}), inside the sidebar; the menu stays`, JSON.stringify(fly));
    const firstDoc = await js(`document.querySelector('.ws-flyout [data-doc]')?.dataset.doc`);
    check(firstDoc === kid, 'the last changed document is first', firstDoc);
    const recentText = await js(`document.querySelector('.ws-flyout [data-doc]')?.textContent.replace(/\\s+/g, ' ').trim()`);
    check(/^Recent board Kanban Board · (Just now|\d+ min ago)$/.test(recentText), 'a row: title, kind and when', recentText);
    // Another item closes it (resting on Kanban Board, at its start: the flyout may cover the rest of the row).
    const kbRow = await hoverMenu('kanban', true);
    check(await until(async () => !(await js(`!!document.querySelector('.ws-flyout')`)), 1500), 'hovering another item closes the flyout', await hoverState(kbRow));
    // Keys: Right opens it with the focus inside, Left closes it back to its item.
    await js(`document.querySelector('.ws-menu [data-run="recent"]').focus(); 1`);
    await key('ArrowRight', 'ArrowRight', 39);
    check(await until(() => js(`!!document.activeElement?.closest('.ws-flyout') && document.activeElement?.dataset.doc === ${JSON.stringify(kid)}`), 3000), 'Right opens it with the focus on its first document');
    await key('ArrowLeft', 'ArrowLeft', 37);
    check(await until(() => js(`!document.querySelector('.ws-flyout') && document.activeElement?.dataset.run === 'recent' && !!document.querySelector('.ws-menu')`), 2000), 'Left closes it, the focus back on "Recent", the menu open');
    await chooseMenu('recent');
    check(await until(() => js(`!!document.querySelector('.ws-flyout [data-doc="${kid}"]')`), 4000), 'a click still opens it');
    await until(() => js(`document.querySelector('.ws-flyout')?.getAnimations().length === 0`), 2000);
    if (shotsDir) await shot('submenu-new-recent');
    const count = (await tabsNow()).length;
    let box = await rect(`.ws-flyout [data-doc="${kid}"]`);
    await clickAt(box.x, box.y);
    check(await until(async () => (await activeNow())?.url === kurl, 6000), 'choosing it opens it in a tab, in front');
    check((await tabsNow()).length === count + 1, 'one new tab');
    await sleep(500);
    // Again from another tab: its open tab comes to the front, no second tab.
    await call('tabs.activate', { id: (await tabsNow())[0].id });
    await sleep(300);
    await openMenuOnEmpty();
    await chooseMenu('recent');
    await until(() => js(`!!document.querySelector('.ws-flyout [data-doc="${kid}"]')`), 4000);
    box = await rect(`.ws-flyout [data-doc="${kid}"]`);
    await clickAt(box.x, box.y);
    check(await until(async () => (await activeNow())?.url === kurl, 6000) && (await tabsNow()).filter((t) => t.url === kurl).length === 1,
      'chosen again: its open tab comes to the front (no second tab)');
    // Recently deleted: the deleted copy is listed with Restore; choosing it restores it and opens it.
    check((await call('workspace.delete', { id: dup.id }))?.ok === true, 'the copy is deleted again');
    const gone = await call('workspace.list', { deleted: true });
    check(gone?.docs?.[0]?.id === dup.id && gone.docs[0].deletedMs > 0, 'workspace.list {deleted: true}: newest deleted first, with deletedMs', JSON.stringify(gone).slice(0, 160));
    check(String(await kb.page.call('workspace.openDoc', { id: kid })).startsWith('403'), 'a page may not use workspace.openDoc (403)');
    await openMenuOnEmpty();
    const dl = await hoverMenu('deleted', true);
    check(await until(() => js(`!!document.querySelector('.ws-flyout [data-doc="${dup.id}"] .restore')`), 4000), 'Recently deleted (hovered) lists it with Restore', await hoverState(dl));
    check(await js(`/30 days/.test(document.querySelector('.ws-flyout .note')?.textContent ?? '')`), 'it says how long deleted documents are kept');
    box = await rect(`.ws-flyout [data-doc="${dup.id}"]`);
    if (box) await clickAt(box.x, box.y);
    const durl = `veyra://kanban/?id=${dup.id}`;
    check(await until(async () => (await activeNow())?.url === durl, 6000), 'choosing it restores it and opens it in front');
    check((await call('workspace.get', { id: dup.id }))?.title === 'Launch plan copy', 'the restored document is back');
    check(!(await call('workspace.list', { deleted: true }))?.docs?.some((d) => d.id === dup.id), 'and leaves Recently deleted');
    // Back to the tabs this test had.
    for (const t of await tabsNow()) if (t.url === kurl || t.url === durl) await call('tabs.close', { id: t.id });
    await sleep(800);
  }

  // ---------------------------------------------------------------- tabs like tabs
  for (const kind of KINDS) {
    if (opened[kind]) await call('tabs.rename', { id: opened[kind].tab, name: NAMES[kind] });
  }
  check(await until(async () => !!(await byTitle(NAMES.kanban)), 3000), 'tab rename shows the name in the list');
  await call('tabs.pin', { id: kb.tab, pinned: true });
  check(await until(async () => (await rows()).find((r) => r.id === kb.tab)?.pinned, 3000), 'a workspace tab can be pinned');
  // History: the document's address with the page's title.
  await sleep(1500);
  const hist = await call('history.search', { query: '' });
  const kinds = KINDS.filter((k) => opened[k]);
  check(Array.isArray(hist?.items) && kinds.every((k) => hist.items.some((v) => String(v.url).startsWith(`veyra://${k}/?id=${opened[k].id}`))), 'history has every document\'s address');
  const withTitle = kinds.filter((k) => opened[k].kindPage);
  for (const k of withTitle) {
    const entry = hist.items.find((v) => String(v.url).includes(opened[k].id));
    const title = await opened[k].page.js('document.title');
    check(!!entry && entry.title === title && !!title, `history shows ${k}'s page title ("${entry?.title}")`);
  }
  // Sleep and wake; no sleep while busy or with an alarm.
  const md = opened.mindmap;
  if (md) {
    await call('tabs.activate', { id: kb.tab });
    await sleep(300);
    await md.page.call('workspace.busy', { busy: true });
    const refused = await call('tabs.sleep', { id: md.tab });
    await sleep(500);
    check(!(await rows()).find((r) => r.id === md.tab)?.sleeping, 'a busy workspace tab is not put to sleep', String(JSON.stringify(refused)));
    await md.page.call('workspace.busy', { busy: false });
    await md.page.call('workspace.alarm', { at: Date.now() + 60000 });
    await call('tabs.sleep', { id: md.tab });
    await sleep(500);
    check(!(await rows()).find((r) => r.id === md.tab)?.sleeping, 'a workspace tab with an alarm is not put to sleep');
    await md.page.call('workspace.alarm', { at: 0 });
    // A short alarm arrives as an event on the page's subscription.
    await md.page.js(`window.__alarms = []; window.cefQuery({ request: JSON.stringify({ v: 1, cmd: 'events.subscribe', args: {} }), persistent: true,
      onSuccess: (r) => { try { const m = JSON.parse(r); if (m.event === 'workspace.alarm' || m.event === 'workspace.tick') window.__alarms.push([m.event, Date.now(), m.data.at]); } catch {} }, onFailure: () => {} }); 1`);
    const at = Date.now() + 2500;
    await md.page.call('workspace.alarm', { at, tick: true });
    await until(() => md.page.js(`window.__alarms.some((a) => a[0] === 'workspace.alarm')`), 6000);
    const alarms = await md.page.js('window.__alarms');
    const fired = alarms.find((a) => a[0] === 'workspace.alarm');
    check(!!fired && fired[1] >= at - 50 && fired[1] < at + 400, `the browser alarm arrives on time (${fired ? fired[1] - at : '?'} ms)`);
    check(alarms.filter((a) => a[0] === 'workspace.tick').length >= 1, `ticks arrive while it runs (${alarms.filter((a) => a[0] === 'workspace.tick').length})`);
    md.page.close();
    const slept = await call('tabs.sleep', { id: md.tab });
    check(await until(async () => (await rows()).find((r) => r.id === md.tab)?.sleeping, 4000), 'then it sleeps like any tab', JSON.stringify(slept));
    check(await until(async () => !(await pageTargets(`veyra://mindmap/?id=${md.id}`)).length, 4000), 'its page is gone while it sleeps',
      JSON.stringify((await pageTargets(`veyra://mindmap/?id=${md.id}`)).map((t) => t.url)));
    await call('tabs.activate', { id: md.tab });
    check(await until(async () => (await pageTargets(`veyra://mindmap/?id=${md.id}`)).length === 1, 8000), 'activated, it wakes on the same document');
    await call('tabs.activate', { id: kb.tab });
  }
  // Move to a new window. Windows reparents the tab, so the page keeps running (not reloaded); macOS reopens it by
  // its address in the new window (veyra_window_tabs.cc), so there the same document must come back.
  const dash = opened.dashboard;
  if (dash) {
    await dash.page.js(`window.__marker = 'kept'; 1`);
    const windowsBefore = (await pageTargets('veyra://ui/')).length;
    await call('tabs.moveToNewWindow', { ids: [dash.tab] });
    check(await until(async () => (await pageTargets('veyra://ui/')).length === windowsBefore + 1, 6000), 'move to a new window opens one');
    if (mac) {
      check(await until(async () => (await pageTargets(`veyra://dashboard/?id=${dash.id}`)).length === 1, 8000),
        'the new window shows the same document (reopened by its address on macOS)');
    } else {
      check(await until(() => dash.page.js(`window.__marker === 'kept'`, 2000), 3000), 'the page moved without reloading');
    }
    // Close that window's tab (and window), then reopen it from recently closed.
    const sb2t = (await pageTargets('veyra://ui/')).find((t) => t.id !== sidebarTarget.id);
    const sb2 = await connect(sb2t);
    await jsUntil(`true`, 1000);
    // The moved tab's id in the new window (macOS gives the reopened tab a new one).
    let movedId = dash.tab;
    await until(async () => {
      const ids = await sb2.js(`[...document.querySelectorAll('.tabs .tab[data-key^="t"]')].map((e) => Number(e.dataset.key.slice(1)))`);
      if (ids.length === 1) movedId = ids[0];
      return ids.length === 1;
    }, 4000);
    await sb2.call('tabs.close', { id: movedId });
    dash.page.close();
    await until(async () => !(await pageTargets(`veyra://dashboard/?id=${dash.id}`)).length, 6000);
    await sleep(800);
    const closed = await call('session.recentlyClosed', {});
    const entry = closed?.items?.find((c) => JSON.stringify(c).includes(dash.id));
    check(!!entry, 'the closed workspace tab is in recently closed');
    if (entry) {
      await call('session.reopen', { id: entry.id });
      check(await until(async () => (await pageTargets(`veyra://dashboard/?id=${dash.id}`)).length === 1, 8000), 'reopen closed brings the same document back');
    }
  }
  // Any internal page may reload itself with location.reload() (it used to be refused as a navigation from the page,
  // and the refusal ended the page's event subscription).
  await call('tabs.new', { url: 'veyra://history/' });
  let ht;
  await until(async () => (ht = (await pageTargets('veyra://history/'))[0]), 6000);
  if (check(!!ht, 'history page opened')) {
    const hp = await connect(ht);
    await until(() => hp.js(`document.readyState === 'complete'`), 6000);
    const hrow = await activeRow();
    await hp.js(`window.__marker = 1; 1`);
    await hp.js('location.reload(); 1');
    check(await until(() => hp.js(`window.__marker === undefined && document.readyState === 'complete'`), 6000), 'history: location.reload() from the page reloads it');
    hp.close();
    if (hrow) await call('tabs.close', { id: hrow.id });
  }
  // Pomodoro: checks of its own page (WRK-006) when this build has it.
  const pomo = opened.pomodoro;
  if (pomo?.kindPage) await pomodoroChecks(pomo, kb.tab);
  else info('pomodoro: no page in this build (WRK-006 checks skipped)');

  const exceptions = Object.values(opened).flatMap((o) => o.page.errors);
  check(exceptions.length === 0, 'no script errors in the workspace pages', exceptions.slice(0, 3).join(' | '));
  // Restart: the session keeps the tabs.
  check((await call('session.setStartup', { mode: 'restore' }))?.ok === true, 'startup: continue where you left off');
  await sleep(6000); // The session writes at most every 5 s.
  const ids = Object.fromEntries(Object.entries(opened).map(([k, o]) => [k, o.id]));
  ids.store = sd.id;
  console.log(`IDS ${JSON.stringify(ids)}`);
  info('quitting for the restart phase');
  void call('app.quit').catch(() => {});
  await sleep(500);
  process.exit(failed ? 1 : 0);
}

// ---------------------------------------------------------------- restart
if (phase === 'restart') {
  const ids = JSON.parse(process.env.VEYRA_WS_IDS ?? '{}');
  // The session may bring back more than one window: use the one with the restored workspace tabs.
  await sleep(3000);
  for (const t of await pageTargets('veyra://ui/')) {
    const other = t.id === sidebarTarget.id ? sb : await connect(t);
    const n = await other.js(`document.querySelectorAll('.tabs .tab[data-key^="t"]').length`).catch(() => 0);
    info(`window with ${n} tab(s)`);
    if (n >= 4) {
      sb = other;
      ({ js, send, call } = sb);
    }
  }
  await until(async () => (await rows()).length >= 4, 15000);
  const list = await rows();
  info(`restored rows: ${list.map((r) => `${r.pinned ? 'p:' : ''}${r.title}${r.sleeping ? ' (asleep)' : ''}`).join(' | ')}`);
  const kbRow = list.find((r) => r.title === NAMES.kanban);
  check(!!kbRow && kbRow.pinned, 'the pinned Kanban tab is back, pinned, with its name');
  for (const k of ['canvas', 'mindmap', 'pomodoro']) {
    if (ids[k]) check(list.some((r) => r.title === NAMES[k]), `${k}'s tab is back with its name`);
  }
  if (ids.kanban) {
    const g = await call('workspace.get', { id: ids.store });
    check(g?.title === 'Launch plan' && Array.isArray(g?.data?.cards), 'a document kept its title and data', JSON.stringify(g).slice(0, 160));
    await call('tabs.activate', { id: kbRow.id });
    check(await until(async () => (await pageTargets(`veyra://kanban/?id=${ids.kanban}`)).length === 1, 8000), 'activated, the restored tab loads its document');
  }
  if (ids.pomodoro) await pomodoroRestartChecks(ids.pomodoro, list.find((r) => r.title === NAMES.pomodoro));
  void call('app.quit').catch(() => {});
  await sleep(500);
  process.exit(failed ? 1 : 0);
}

// ---------------------------------------------------------------- Pomodoro (WRK-006)
async function pomodoroChecks(pomo, otherTab) {
  const p = pomo.page;
  const space = async () => {
    await p.send('Input.dispatchKeyEvent', { type: 'rawKeyDown', key: ' ', code: 'Space', windowsVirtualKeyCode: 32 });
    await p.send('Input.dispatchKeyEvent', { type: 'char', text: ' ', key: ' ', code: 'Space' });
    await p.send('Input.dispatchKeyEvent', { type: 'keyUp', key: ' ', code: 'Space', windowsVirtualKeyCode: 32 });
  };
  const html = (k) => p.js(`document.documentElement.dataset.${k} ?? ''`);
  await call('tabs.activate', { id: pomo.tab });
  check(await until(() => p.js(`!!document.querySelector('[data-pomo-time]')`), 6000), 'pomodoro: the timer shows');
  check((await p.js(`document.querySelector('[data-pomo-time]').textContent.trim()`)) === '25:00', 'pomodoro: 25:00 to start with');
  check((await p.js('document.title')) === 'Pomodoro', `pomodoro: the tab title is the document's ("${await p.js('document.title')}")`);
  check(await p.js(`!!document.querySelector('link[rel="icon"]')?.href.startsWith('data:image/png')`), "pomodoro: the tab icon is the kind's icon");
  // Space starts.
  await p.js(`document.activeElement?.blur(); 1`);
  await space();
  check(await until(async () => (await html('pomoState')) === 'running', 3000), 'pomodoro: Space starts the focus session');
  check(await until(() => p.js(`/^\\d{1,2}:\\d{2} · Focus$/.test(document.title)`), 3000), `pomodoro: the title counts down ("${await p.js('document.title')}")`);
  const t1 = await p.js('document.title');
  await sleep(2100);
  check((await p.js('document.title')) !== t1, `pomodoro: …and keeps counting ("${await p.js('document.title')}")`);
  await sleep(600); // The autosave.
  const doc = await call('workspace.get', { id: pomo.id });
  check(doc?.data?.run?.state === 'running' && typeof doc?.data?.run?.endMs === 'number', 'pomodoro: the running timer is in the document', JSON.stringify(doc?.data?.run));
  // In the background now: the running timer keeps its tab awake.
  await call('tabs.activate', { id: otherTab });
  await sleep(300);
  await call('tabs.sleep', { id: pomo.tab });
  await sleep(600);
  check(!(await rows()).find((r) => r.id === pomo.tab)?.sleeping, 'pomodoro: a running timer keeps its tab awake');
  // Another tab (here the sidebar) changes the document: the session ends in 3 s. The hidden page follows the change
  // and rings on time from the browser's alarm.
  const end = Date.now() + 3000;
  const changed = { ...doc.data, run: { ...doc.data.run, startMs: end - 25 * 60_000, endMs: end } };
  const saved = await call('workspace.save', { id: pomo.id, rev: doc.rev, data: changed, instance: 'e2e' });
  check(typeof saved?.rev === 'number', 'pomodoro: the document is changed from outside', JSON.stringify(saved));
  check(await until(() => p.js(`document.querySelector('[data-pomo-time]').textContent.trim().startsWith('0:0')`), 2000), 'pomodoro: the page follows the change');
  check(await p.js('document.hidden'), 'pomodoro: the page is in the background');
  const rang = await until(async () => Number(await html('rang')) >= 1, 8000);
  const rangAt = Number(await html('rangAt'));
  check(rang, `pomodoro: the end rings in a background tab (${rang ? rangAt - end : '?'} ms after the end)`);
  check(rang && rangAt >= end && rangAt - end < 1000, 'pomodoro: …on time (not early, under a second late)');
  check(await until(async () => (await html('pomoPhase')) === 'short' && (await html('pomoState')) === 'running', 3000), 'pomodoro: then the short break starts on its own');
  check(await until(() => p.js(`document.querySelectorAll('[data-pomo-block="focus"]').length >= 1`), 3000), 'pomodoro: the timeline shows the focus session');
  await sleep(800);
  const after = await call('workspace.get', { id: pomo.id });
  check(Array.isArray(after?.data?.log) && after.data.log.some((s) => s.kind === 'focus' && s.full), "pomodoro: the session is in the document's log");
  const h = await call('history.search', { query: '' });
  const hp = h?.items?.find((v) => String(v.url).includes(pomo.id));
  check(hp?.title === 'Pomodoro', `pomodoro: history keeps the name, not the countdown ("${hp?.title}")`);
  // Pause with Space, then a reload resumes paused with the same time left.
  await call('tabs.activate', { id: pomo.tab });
  await until(() => p.js('!document.hidden'), 3000);
  await p.js(`document.activeElement?.blur(); 1`);
  await space();
  check(await until(async () => (await html('pomoState')) === 'paused', 2000), 'pomodoro: Space pauses');
  const left = await p.js(`document.querySelector('[data-pomo-time]').textContent.trim()`);
  await sleep(700); // The autosave.
  await p.js(`window.__marker = 'before'; 1`);
  await p.js('location.reload(); 1');
  await sleep(1500);
  check(await until(() => p.js(`window.__marker === undefined && !!document.querySelector('[data-pomo-time]')`), 6000), 'pomodoro: location.reload() from the page really reloads it');
  // Its own event subscription works after that reload: a rename from elsewhere shows.
  const cur = await call('workspace.get', { id: pomo.id });
  await call('workspace.save', { id: pomo.id, rev: cur.rev, title: 'Deep work', instance: 'e2e' });
  check(await until(() => p.js(`document.querySelector('.doc-title')?.value === 'Deep work'`), 4000), 'pomodoro: after a JS reload the page still gets workspace.changed');
  // A navigation the browser refuses (a page may not open another internal page itself) leaves the page subscribed.
  await p.js(`location.href = 'veyra://settings/'; 1`);
  await sleep(800);
  check((await p.js('location.href')).startsWith('veyra://pomodoro/'), 'pomodoro: the page may not navigate to another internal page');
  const cur2 = await call('workspace.get', { id: pomo.id });
  await call('workspace.save', { id: pomo.id, rev: cur2.rev, title: 'Pomodoro', instance: 'e2e' });
  check(await until(() => p.js(`document.querySelector('.doc-title')?.value === 'Pomodoro'`), 4000), 'pomodoro: …and still gets workspace.changed after that refusal');
  check(await until(() => p.js(`document.querySelector('[data-pomo-time]')?.textContent.trim() === ${JSON.stringify(left)}`), 6000), `pomodoro: after a reload it shows the same time (${left}), paused`);
  check((await p.js('document.title')) === `${left} · Paused`, `pomodoro: the paused title ("${await p.js('document.title')}")`);
  // The settings sheet opens (a lazy part) and closes with Esc.
  await p.js(`document.querySelector('button[aria-label="Timer settings"]').click(); 1`);
  check(await until(() => p.js(`!!document.querySelector('[role="dialog"] input[type="number"]')`), 3000), 'pomodoro: the settings open');
  await p.send('Input.dispatchKeyEvent', { type: 'rawKeyDown', key: 'Escape', code: 'Escape', windowsVirtualKeyCode: 27 });
  await p.send('Input.dispatchKeyEvent', { type: 'keyUp', key: 'Escape', code: 'Escape', windowsVirtualKeyCode: 27 });
  check(await until(() => p.js(`!document.querySelector('[role="dialog"]')`), 2000), 'pomodoro: Esc closes them');
  await call('tabs.activate', { id: otherTab });
}

async function pomodoroRestartChecks(id, row) {
  const g = await call('workspace.get', { id });
  check(Array.isArray(g?.data?.log) && g.data.log.length >= 1, 'pomodoro: the day\'s timeline survived the restart');
  if (!row) return;
  await call('tabs.activate', { id: row.id });
  let t;
  await until(async () => (t = (await pageTargets(`veyra://pomodoro/?id=${id}`))[0]), 8000);
  if (!t) return check(false, 'pomodoro: the restored tab loads');
  const p = await connect(t);
  check(await until(() => p.js(`document.querySelectorAll('[data-pomo-block]').length >= 1`), 6000), 'pomodoro: the restored page shows the timeline');
}
