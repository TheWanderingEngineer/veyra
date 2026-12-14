// Drives the tabs pack of a Veyra test build over its test-only CDP port (TST-003), for tests/tabs/tabsplus_e2e.ps1
// (Windows) and tests/tabs/tabsplus_e2e_mac.sh:  node tabsplus_cdp.mjs <port> <win|mac> <browserPid> [shotsDir]
// Pages come from a loopback server this script starts (no network). Mouse and keys are DevTools Input events into
// the sidebar page (never OS input). Covers:
//  - TAB-008 hover cards: the first card after the delay, the next one at once, never over the hovered row, the
//    active / a background / a sleeping tab's picture (Windows; macOS 14.4+ too: KNOWN_GAPS #18), a keyboard-focused row's card, the
//    capture cost (ms, bytes, memory held) from tabs.preview's test-only stats.
//  - TAB-012 "Already open": the sidebar notice, "Switch to it" (closes the fresh duplicate), "Keep both", "Close
//    duplicate tabs".
//  - WIN-007 focus mode: on (thin edge, wider page), hover peek, off by the shortcut/Esc/command.
//  - TAB-011 several tabs: Ctrl/Cmd-click, Shift-click, Esc, the adapted menu ("Close 3 tabs"), new group, move to a
//    new window, close; a drag of two selected tabs.
// Prints "PASS|FAIL <what>" and "INFO <what>" lines; exits 1 on any failure.
import { execFileSync } from 'node:child_process';
import { mkdirSync, writeFileSync } from 'node:fs';
import { createServer } from 'node:http';
import { dirname, join } from 'node:path';
import { fileURLToPath } from 'node:url';

const [port, platform, browserPid, shotsDir] = process.argv.slice(2);
const mac = platform === 'mac';
const MOD = mac ? 4 : 2; // CDP modifiers: Meta on macOS, Ctrl elsewhere.
const SHIFT = 8;
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
let failed = 0;
const check = (ok, what, detail = '') => {
  console.log(`${ok ? 'PASS' : 'FAIL'}  ${what}${detail ? ` (${detail})` : ''}`);
  if (!ok) failed++;
  return ok;
};
const info = (what) => console.log(`INFO  ${what}`);
if (shotsDir) mkdirSync(shotsDir, { recursive: true });

// ---------------------------------------------------------------- pages
const COLORS = { a: '#c0392b', b: '#2471a3', c: '#1e8449', d: '#b9770e', e: '#7d3c98', f: '#117a65' };
const server = createServer((req, res) => {
  const name = (req.url ?? '/').slice(1, 2);
  const color = COLORS[name] ?? '#555';
  res.writeHead(200, { 'content-type': 'text/html; charset=utf-8', 'cache-control': 'no-store' });
  res.end(`<!doctype html><title>TP ${name.toUpperCase()}</title><body style="margin:0;background:${color};color:#fff;
    font:bold 120px system-ui;display:grid;place-items:center;height:100vh">Page ${name.toUpperCase()}</body>`);
});
await new Promise((r) => server.listen(0, '127.0.0.1', r));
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
const until = async (expr, ms = 10000) => {
  for (let waited = 0; waited < ms; waited += 100) {
    try {
      if (await js(expr)) return true;
    } catch {
      /* Reloading. */
    }
    await sleep(100);
  }
  return false;
};
/** A bridge command; resolves to its parsed reply, or "<code> <message>" on failure. */
const call = (cmd, args = {}) =>
  js(`new Promise((res) => window.cefQuery({ request: JSON.stringify({ v: 1, cmd: ${JSON.stringify(cmd)}, args: ${JSON.stringify(args)} }),
    persistent: false, onSuccess: (r) => { try { res(JSON.parse(r)); } catch { res(r); } }, onFailure: (c, m) => res(c + ' ' + m) }))`);

/** The tab rows in list order: id, title, flags. */
const rows = () =>
  js(`[...document.querySelectorAll('.tabs [data-key^="t"]')].map((e) => ({ id: Number(e.dataset.key.slice(1)),
    title: e.querySelector('.title')?.textContent.trim() ?? '', active: e.classList.contains('active'),
    sleeping: e.classList.contains('sleeping'), selected: e.classList.contains('selected'),
    group: e.closest('.row')?.dataset.g ?? null }))`);
const byTitle = async (t) => (await rows()).find((r) => r.title.startsWith(t));
const rectOf = (key) =>
  js(`(() => { const e = document.querySelector('[data-key="${key}"]'); if (!e) return null; e.scrollIntoView({ block: 'nearest' });
    const r = e.getBoundingClientRect(); return { x: r.left + r.width * 0.4, y: r.top + r.height / 2, top: r.top, bottom: r.bottom }; })()`);
const mouse = (type, x, y, extra = {}) => send('Input.dispatchMouseEvent', { type, x, y, ...extra });
const moveTo = (x, y) => mouse('mouseMoved', x, y);
async function clickAt(x, y, modifiers = 0, button = 'left') {
  await moveTo(x, y);
  await mouse('mousePressed', x, y, { button, clickCount: 1, modifiers, buttons: button === 'left' ? 1 : 2 });
  await mouse('mouseReleased', x, y, { button, clickCount: 1, modifiers });
}
async function clickTab(id, modifiers = 0, button = 'left') {
  const r = await rectOf(`t${id}`);
  await clickAt(r.x, r.y, modifiers, button);
  // A plain click activates the tab through the browser (tabs.activate, then a new snapshot). Wait for it: a
  // Ctrl/Cmd-click sent before that snapshot arrives would pair the clicked tab with the previously active one.
  if (!modifiers && button === 'left') await until(`document.querySelector('[data-key="t${id}"]')?.classList.contains('active')`, 3000);
  return r;
}
async function key(k, code, keyCode, modifiers = 0, on = send) {
  await on('Input.dispatchKeyEvent', { type: 'rawKeyDown', key: k, code, windowsVirtualKeyCode: keyCode, modifiers });
  await on('Input.dispatchKeyEvent', { type: 'keyUp', key: k, code, windowsVirtualKeyCode: keyCode, modifiers });
}
const preview = (id) => call('tabs.preview', { id });
async function shot(name, conn = sb) {
  if (!shotsDir) return;
  const r = await conn.send('Page.captureScreenshot', { format: 'png' });
  writeFileSync(join(shotsDir, `${name}.png`), Buffer.from(r.data, 'base64'));
}
/** The whole window (Windows: PrintWindow of the browser's window, tests/tabs/tabsplus_shot.ps1). */
function windowShot(name) {
  if (!shotsDir || mac) return;
  try {
    execFileSync('powershell', ['-NoProfile', '-ExecutionPolicy', 'Bypass', '-File',
      join(dirname(fileURLToPath(import.meta.url)), 'tabsplus_shot.ps1'), browserPid, join(shotsDir, `${name}.png`)], { stdio: 'ignore' });
  } catch {
    info(`window shot ${name} failed`);
  }
}
const card = () =>
  js(`(() => { const c = document.getElementById('tab-hover-card'); if (!c) return null; const r = c.getBoundingClientRect();
    const img = c.querySelector('.shot img');
    return { top: r.top, bottom: r.bottom, thumb: c.dataset.thumb, title: c.querySelector('.title')?.textContent ?? '',
      chips: [...c.querySelectorAll('.chip')].map((x) => x.textContent), img: img ? img.naturalWidth + 'x' + img.naturalHeight : '',
      textOnly: c.classList.contains('text-only') }; })()`);

// ---------------------------------------------------------------- setup: five pages, each shown long enough for its picture
check(await until(`document.querySelectorAll('.tabs [data-key^="t"]').length >= 1`), 'sidebar shows the first tab');
const first = (await rows())[0];
let reply = await preview(first.id);
// A locked Mac screen (tabsplus_e2e_mac.sh sets VEYRA_SCREEN_LOCKED): ScreenCaptureKit takes no pictures then.
const screenLocked = mac && process.env.VEYRA_SCREEN_LOCKED === '1';
const thumbs = reply?.thumbnails === true && !screenLocked;
check(typeof reply === 'object' && reply.cards === true, 'tabs.preview answers (cards on by default)', JSON.stringify(reply).slice(0, 120));
check(reply?.thumbnails === true, `pictures on (${mac ? 'macOS: ScreenCaptureKit, own window' : 'Windows'})`, `thumbnails ${reply?.thumbnails}`);
if (screenLocked) info('the screen is locked: the pictures themselves are not checked');
const opened = {};
for (const n of ['a', 'b', 'c', 'd', 'e']) {
  const before = (await preview((await rows())[0].id))?.stats?.captures ?? 0;
  await call('tabs.new', { url: url(n) });
  check(await until(`[...document.querySelectorAll('.tabs [data-key^="t"].active .title')].some((e) => e.textContent.startsWith('TP ${n.toUpperCase()}'))`),
    `page ${n.toUpperCase()} open and active`);
  opened[n] = (await byTitle(`TP ${n.toUpperCase()}`)).id;
  if (thumbs) {
    let n2 = before;
    for (let i = 0; i < 50 && n2 <= before; i++) {
      await sleep(100);
      n2 = (await preview(opened[n]))?.stats?.captures ?? 0;
    }
    check(n2 > before, `page ${n.toUpperCase()}: a picture after it loaded`);
  }
}
await call('tabs.close', { id: first.id }); // The first new tab page: only the five pages stay.
await until(`document.querySelectorAll('.tabs [data-key^="t"]').length === 5`);

// ---------------------------------------------------------------- TAB-008 hover cards
const rowE = await rectOf(`t${opened.e}`);
let t0 = Date.now();
await moveTo(rowE.x, rowE.y);
const firstShown = await until(`!!document.getElementById('tab-hover-card')`, 4000);
const firstMs = Date.now() - t0;
check(firstShown && firstMs >= 350, 'the first card waits (~450 ms)', `${firstMs} ms`);
await sleep(400); // Its intro.
let c = await card();
check(c?.title.startsWith('TP E') && c.chips.includes('Current tab'), 'active tab: title and "Current tab"', JSON.stringify(c));
check(c && (c.bottom <= rowE.top + 0.5 || c.top >= rowE.bottom - 0.5), 'the card never covers the hovered row', c && `card ${Math.round(c.top)}-${Math.round(c.bottom)}, row ${Math.round(rowE.top)}-${Math.round(rowE.bottom)}`);
if (thumbs) check(c?.thumb === 'yes' && /^\d+x\d+$/.test(c.img) && !c.img.startsWith('0'), 'active tab: picture shown', c?.img);
else if (!screenLocked) check(c?.textOnly === true, 'active tab: text-only card (no pictures here)');
await shot('hover-active');

const rowB = await rectOf(`t${opened.b}`);
t0 = Date.now();
await moveTo(rowB.x, rowB.y);
await until(`document.getElementById('tab-hover-card')?.querySelector('.title')?.textContent.startsWith('TP B')`, 3000);
const switchMs = Date.now() - t0;
check(switchMs < 300, 'the next tab\'s card follows at once', `${switchMs} ms`);
await sleep(350);
c = await card();
check(c && !c.chips.includes('Current tab'), 'background tab: no "Current tab"', c?.chips.join(','));
if (thumbs) check(c?.thumb === 'yes', 'background tab: its last picture', c?.img);
await shot('hover-background');

// A sleeping tab keeps its picture.
reply = await call('tabs.sleep', { id: opened.c });
check(await until(`document.querySelector('[data-key="t${opened.c}"]')?.classList.contains('sleeping')`), 'tab C asleep');
const rowC = await rectOf(`t${opened.c}`);
await moveTo(rowC.x, rowC.y);
await until(`document.getElementById('tab-hover-card')?.querySelector('.title')?.textContent.startsWith('TP C')`, 3000);
await sleep(350);
c = await card();
check(c?.chips.includes('Asleep'), 'sleeping tab: "Asleep"', c?.chips.join(','));
if (thumbs) check(c?.thumb === 'yes', 'sleeping tab: keeps its picture', c?.img);
await shot('hover-sleeping');
windowShot('window-hover-sleeping');

// Leaving the rows hides it.
const empty = await js(`(() => { const r = document.querySelector('.tabs').getBoundingClientRect(); return { x: r.left + 40, y: Math.min(innerHeight - 90, r.bottom + 40) }; })()`);
await moveTo(empty.x, empty.y);
check(await until(`!document.getElementById('tab-hover-card')`, 2000), 'leaving the rows hides the card');
// Keyboard: the focused row's card.
await js(`document.querySelector('[data-key="t${opened.a}"]').focus()`);
await key('ArrowDown', 'ArrowDown', 40);
check(await until(`document.getElementById('tab-hover-card')?.querySelector('.title')?.textContent.startsWith('TP B')`, 3000),
  'keyboard focus shows the focused tab\'s card');
await key('Escape', 'Escape', 27);
check(await until(`!document.getElementById('tab-hover-card')`, 2000), 'Esc hides it');

if (thumbs) {
  const s = (await preview(opened.e))?.stats;
  if (s?.captures) {
    info(`thumbnail captures ${s.captures}, avg ${(s.totalMs / s.captures).toFixed(1)} ms (capture + encode), last ${s.lastMs.toFixed(1)} ms, last ${s.lastBytes} bytes, held ${s.heldBytes} bytes for ${Object.keys(opened).length} tabs`);
  }
  check(s && s.heldBytes > 0 && s.heldBytes < 5 * 60 * 1024, 'pictures held in memory stay small', s && `${s.heldBytes} bytes`);
}

// ---------------------------------------------------------------- TAB-012 "Already open"
const count = async () => (await rows()).length;
let n0 = await count();
await call('tabs.new', { url: url('a') });
check(await until(`!!document.querySelector('.dup')`, 5000), 'opening page A again: the "Already open" notice');
await sleep(400);
await shot('duplicate-notice');
const sw = await js(`(() => { const b = [...document.querySelectorAll('.dup button')].find((x) => x.textContent.includes('Switch')); const r = b.getBoundingClientRect(); return { x: r.left + r.width / 2, y: r.top + r.height / 2 }; })()`);
await clickAt(sw.x, sw.y);
check(await until(`document.querySelectorAll('.tabs [data-key^="t"]').length === ${n0}`, 5000), 'Switch to it: the new duplicate closes');
check((await rows()).find((r) => r.active)?.id === opened.a, 'Switch to it: the first tab A is shown');
await call('tabs.new', { url: url('a') + '#again' }); // Same page (fragment ignored).
check(await until(`!!document.querySelector('.dup')`, 5000), 'page A with a #fragment: notice again');
const kb = await js(`(() => { const b = [...document.querySelectorAll('.dup button')].find((x) => x.textContent.includes('Keep')); const r = b.getBoundingClientRect(); return { x: r.left + r.width / 2, y: r.top + r.height / 2 }; })()`);
await clickAt(kb.x, kb.y);
check(await until(`!document.querySelector('.dup')`, 3000) && (await count()) === n0 + 1, 'Keep both: both tabs stay');
await call('tabs.closeDuplicates', { id: opened.a });
check(await until(`document.querySelectorAll('.tabs [data-key^="t"]').length === ${n0}`, 5000), '"Close duplicate tabs" closes the copy');

// ---------------------------------------------------------------- WIN-007 focus mode
const pageTarget = async (n) => (await targets()).find((x) => x.type === 'page' && x.url.startsWith(url(n)));
await call('tabs.activate', { id: opened.d });
await until(`document.querySelector('[data-key="t${opened.d}"]')?.classList.contains('active')`);
const pt = await pageTarget('d');
const page = pt && (await connect(pt));
const pageWidth = async () => (page ? await page.js('innerWidth') : 0);
const w0 = await pageWidth();
const sideW0 = await js('innerWidth');
windowShot('window-zen-off');
reply = await call('commands.run', { id: 'window.focusMode' }); // As the palette and the menu run it.
check(await until(`document.documentElement.hasAttribute('data-zen')`, 4000), 'focus mode on (command)');
await sleep(600);
const w1 = await pageWidth();
const sideW1 = await js('innerWidth');
check(sideW1 <= 12 && w1 > w0, 'focus mode: the panel is a thin edge, the page wider', `sidebar ${sideW0} -> ${sideW1} px, page ${w0} -> ${w1} px`);
windowShot('window-zen-on');
if (page) await shot('zen-on-page', page);
// Hover on the edge: the panel opens over the page.
await moveTo(3, 200);
check(await until(`!document.documentElement.hasAttribute('data-zen') && innerWidth > 150`, 4000), 'focus mode: hovering the edge opens the panel over the page');
windowShot('window-zen-peek');
await moveTo(3, 5); // Back on the edge, then the page takes the pointer (the browser closes the peek on leave).
await call('sidebar.peek', { open: false });
check(await until(`document.documentElement.hasAttribute('data-zen')`, 4000), 'focus mode: closed again to the edge');
// Esc on the page leaves (the page does not use it).
if (page) {
  await page.send('Page.bringToFront').catch(() => {});
  await key('Escape', 'Escape', 27, 0, page.send);
  const left = await until(`!document.documentElement.hasAttribute('data-zen')`, 3000);
  info(`Esc from DevTools key input on the page: ${left ? 'left focus mode' : 'not seen (DevTools key events skip the browser shortcut handler; not verified here)'}`);
}
await call('tabs.focusMode', { on: false });
check(await until(`!document.documentElement.hasAttribute('data-zen')`, 3000) && (await js('innerWidth')) > 150, 'focus mode off: the panel is back');
await sleep(500);
check(Math.abs((await pageWidth()) - w0) <= 2, 'focus mode off: the page width as before', `${await pageWidth()} px`);
// The shortcut, Ctrl/Cmd+Shift+F, from the page.
if (page) {
  await key('F', 'KeyF', 70, MOD | SHIFT, page.send);
  const on = await until(`document.documentElement.hasAttribute('data-zen')`, 3000);
  info(`Ctrl/Cmd+Shift+F from DevTools key input: ${on ? 'focus mode on' : 'not seen (DevTools key events may skip the shortcut handler)'}`);
  if (on) {
    await key('F', 'KeyF', 70, MOD | SHIFT, page.send);
    check(await until(`!document.documentElement.hasAttribute('data-zen')`, 3000), 'the shortcut again leaves focus mode');
  }
  page.ws.close();
}
await call('tabs.focusMode', { on: false });

// ---------------------------------------------------------------- TAB-011 several tabs
await clickTab(opened.a);
check(await until(`document.querySelector('[data-key="t${opened.a}"]')?.classList.contains('active')`), 'plain click activates A');
await clickTab(opened.b, MOD);
let sel = (await rows()).filter((r) => r.selected).map((r) => r.id);
check(sel.length === 2 && sel.includes(opened.a) && sel.includes(opened.b), `${mac ? 'Cmd' : 'Ctrl'}-click: A (active) and B selected`, sel.join(','));
check((await rows()).find((r) => r.active)?.id === opened.a, 'the modifier click did not switch tabs');
await clickTab(opened.d, SHIFT);
sel = (await rows()).filter((r) => r.selected).map((r) => r.id);
check(sel.length === 3 && [opened.b, opened.c, opened.d].every((x) => sel.includes(x)), 'Shift-click: the range B..D', sel.join(','));
await shot('multiselect');
await key('Escape', 'Escape', 27);
check(await until(`!document.querySelector('.tabs .selected')`, 2000), 'Esc clears the selection');
// What the list saw (pointer events), in the log when the drag fails.
await js(`window.__pe = []; for (const t of ['pointerdown', 'pointermove', 'pointerup', 'pointercancel', 'lostpointercapture', 'blur'])
  (t === 'blur' ? window : document).addEventListener(t, (e) => window.__pe.length < 120 && window.__pe.push(t + (e.buttons !== undefined ? ':' + e.buttons : '')), true); 1`);
// The menu of three tabs.
await clickTab(opened.b, MOD);
await clickTab(opened.d, SHIFT);
await clickTab(opened.d, 0, 'right');
check(await until(`[...document.querySelectorAll('[role="menuitem"]')].some((e) => e.textContent.includes('Close 3 tabs'))`, 3000), 'the menu says "Close 3 tabs"');
const labels = await js(`[...document.querySelectorAll('[role="menuitem"]')].map((e) => e.textContent.trim()).join(' | ')`);
info(`selection menu: ${labels}`);
await shot('multiselect-menu');
const clickItem = async (text) => {
  const p = await js(`(() => { const e = [...document.querySelectorAll('[role="menuitem"]')].find((x) => x.textContent.includes(${JSON.stringify(text)}));
    if (!e) return null; const r = e.getBoundingClientRect(); return { x: r.left + r.width / 2, y: r.top + r.height / 2 }; })()`);
  if (p) await clickAt(p.x, p.y);
  return !!p;
};
check(await clickItem('to new group'), 'menu: "Add 3 tabs to new group"');
check(await until(`[...document.querySelectorAll('.tabs .row.grp [data-key^="t"]')].length === 3`, 4000), 'bulk group: three tabs in the new group');
await key('Escape', 'Escape', 27); // A name field or menu left open.
await sleep(300);
await shot('bulk-group');
// Drag two selected tabs together: E and A to the top.
await clickTab(opened.e);
// The list shows E active before the modifier click (which takes the active tab into the selection).
await until(`!!document.querySelector('.tabs [data-key="t${opened.e}"].active')`, 3000);
await clickTab(opened.a, MOD);
const selBefore = (await rows()).filter((r) => r.selected || r.active).map((r) => `${r.id}${r.active ? '*' : ''}${r.selected ? 's' : ''}`);
const ra = await rectOf(`t${opened.a}`);
const order0 = (await rows()).map((r) => r.id);
info(`drag: selected ${(await rows()).filter((r) => r.selected).map((r) => r.id).join(',')}, A ${opened.a}, E ${opened.e}`);
const topRow = await rectOf(`t${order0[0]}`);
await mouse('mouseMoved', ra.x, ra.y);
await mouse('mousePressed', ra.x, ra.y, { button: 'left', clickCount: 1, buttons: 1 });
for (let i = 1; i <= 12; i++) {
  await mouse('mouseMoved', ra.x, ra.y + ((topRow.top - 4 - ra.y) * i) / 12, { button: 'left', buttons: 1 });
  await sleep(30);
}
await mouse('mouseReleased', ra.x, topRow.top - 4, { button: 'left', clickCount: 1 });
await sleep(800);
const order1 = (await rows()).map((r) => r.id);
info(`drag together: ${order0.join(',')} -> ${order1.join(',')}`);
if (order0.join() === order1.join()) {
  await sleep(2000);
  const model = ((await call('window.stateTest'))?.state?.tabs ?? []).map((t) => t.id);
  info(`drag: 2 s later the list ${(await rows()).map((r) => r.id).join(',')}, the window's tabs ${model.join(',')}`);
  info(`drag: the list saw ${await js("(window.__pe || []).join(' ')")}; selected before ${selBefore.join(',')}, A ${opened.a}, E ${opened.e}`);
}
check(order1.indexOf(opened.a) + 1 === order1.indexOf(opened.e) || order1.indexOf(opened.e) + 1 === order1.indexOf(opened.a), 'drag: the two selected tabs moved together (side by side)');
// Move two tabs to a new window.
await key('Escape', 'Escape', 27);
await clickTab(opened.a);
await clickTab(opened.e, MOD);
n0 = await count();
await clickTab(opened.e, 0, 'right');
await until(`[...document.querySelectorAll('[role="menuitem"]')].some((e) => e.textContent.includes('Move 2 tabs to new window'))`, 3000);
check(await clickItem('Move 2 tabs to new window'), 'menu: "Move 2 tabs to new window"');
let sidebars = 0;
for (let i = 0; i < 40 && sidebars < 2; i++) {
  await sleep(200);
  sidebars = (await targets()).filter((x) => x.type === 'page' && x.url.startsWith('veyra://ui/')).length;
}
check(sidebars === 2, 'bulk move: a second window', `${sidebars} sidebars`);
check(await until(`document.querySelectorAll('.tabs [data-key^="t"]').length === ${n0 - 2}`, 4000), 'bulk move: two tabs left this window');
// Close two tabs (the last action of the menu).
await until(`document.hasFocus() || true`);
const left = (await rows()).map((r) => r.id);
await clickTab(left[0]);
await clickTab(left[1], MOD);
n0 = await count();
await clickTab(left[1], 0, 'right');
await until(`[...document.querySelectorAll('[role="menuitem"]')].some((e) => e.textContent.includes('Close 2 tabs'))`, 3000);
check(await clickItem('Close 2 tabs'), 'menu: "Close 2 tabs"');
check(await until(`document.querySelectorAll('.tabs [data-key^="t"]').length === ${n0 - 2}`, 4000), 'bulk close: two tabs closed',
  JSON.stringify({ before: left, selected: (await rows()).filter((r) => r.selected).map((r) => r.id), now: (await rows()).map((r) => r.id) }));
await shot('after-bulk');

console.log(failed ? `FAIL  tabs pack (${failed} failed)` : 'PASS  tabs pack');
sb.ws.close();
server.close();
process.exit(failed ? 1 : 0);
