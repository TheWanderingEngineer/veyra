// Drives split view and the link preview (WS-001) of a Veyra test build over its test-only CDP port (TST-003), for
// tests/splitview/splitview_e2e.ps1 (Windows) and tests/splitview/splitview_e2e_mac.sh:
//   node splitview_cdp.mjs <port> <win|mac> <main|restart> <pagesPort> [browserPid]
// Pages come from a loopback server this script starts on <pagesPort> (no network); bridge commands go into the
// sidebar page, DevTools Input events into the tabs' pages (never OS input); the panes' own windows get input from
// the split.clickTest hook (VEYRA_TEST_HOOKS: messages posted to Veyra's own windows). Covers:
//  - split view: open (two tabs, "Open in split view", a tab dragged onto the page area), both panes on screen side
//    by side with the divider between them, the tab list's joined rows, focus (a click into a pane, a click on its
//    ring, the address follows), the divider (drag, the minimum width, a double-click back to halves), swap, top and
//    bottom, separate, closing one tab, a page's full screen (Windows), restore after a restart (phase "restart").
//  - link preview: Shift+click on a link (DevTools mouse event into the page), the card and its page on screen, Esc,
//    "Open as tab", "Open in split view", the setting off (Shift+click opens a new window again), Alt+click with the
//    setting "alt", pop-ups from the preview become tabs, and the leak loop: 50 previews opened and closed, the
//    preview browsers all gone, the process count, memory, handles and threads about flat.
// Prints "PASS|FAIL <what>", "INFO <what>" and "MEASURE <what>" lines; exits 1 on any failure.
import { execFileSync } from 'node:child_process';
import { createServer } from 'node:http';

const [port, platform, phase = 'main', pagesPort = '0', browserPid = '0'] = process.argv.slice(2);
const mac = platform === 'mac';
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
let failed = 0;
const check = (ok, what, detail = '') => {
  console.log(`${ok ? 'PASS' : 'FAIL'}  ${what}${detail ? ` (${detail})` : ''}`);
  if (!ok) failed++;
  return ok;
};
const info = (what) => console.log(`INFO  ${what}`);
const measure = (what) => console.log(`MEASURE  ${what}`);

// ---------------------------------------------------------------- pages
const COLORS = { a: '#c0392b', b: '#2471a3', c: '#1e8449', d: '#b9770e', e: '#7d3c98', f: '#117a65', p: '#566573' };
const server = createServer((req, res) => {
  const path = (req.url ?? '/').slice(1).split('?')[0];
  const name = path.slice(0, 1);
  res.writeHead(200, { 'content-type': 'text/html; charset=utf-8', 'cache-control': 'no-store' });
  if (path === 'links') {
    // A page with links: Shift / Alt+click, a pop-up.
    res.end(`<!doctype html><title>SV LINKS</title><body style="margin:0;font:20px system-ui">
      <a id="l1" href="/d" style="position:absolute;left:40px;top:40px;width:200px;height:60px;display:block;background:#ddd">D link</a>
      <a id="l2" href="/e" style="position:absolute;left:40px;top:140px;width:200px;height:60px;display:block;background:#ddd">E link</a>
      <a id="l3" href="/f" target="_blank" style="position:absolute;left:40px;top:240px;width:200px;height:60px;display:block;background:#ddd">F blank</a>
      <script>window.clicks = 0; document.addEventListener('click', () => window.clicks++);</script></body>`);
    return;
  }
  if (path === 'popup') {
    res.end(`<!doctype html><title>SV POPUP</title><body><a id="pop" href="/c" target="_blank" style="display:block;width:300px;height:100px">pop</a></body>`);
    return;
  }
  res.end(`<!doctype html><title>SV ${path.toUpperCase()}</title><body style="margin:0;background:${COLORS[name] ?? '#555'};color:#fff;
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
  // A target that goes away (a preview closed) answers nothing more.
  ws.onclose = () => {
    for (const p of pending.values()) p.rej(new Error('target closed'));
    pending.clear();
  };
  const send = (method, params = {}) =>
    new Promise((res, rej) => {
      if (ws.readyState !== 1) return rej(new Error('target closed'));
      const id = ++seq;
      pending.set(id, { res, rej });
      ws.send(JSON.stringify({ id, method, params }));
      // Never wait forever (a target busy closing).
      setTimeout(() => pending.has(id) && (pending.delete(id), rej(new Error(`${method} timed out`))), 15000);
    });
  const js = async (expression, userGesture = false) => {
    const r = await send('Runtime.evaluate', { expression, awaitPromise: true, returnByValue: true, userGesture });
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
const { js } = sb;
const until = async (fn, ms = 10000) => {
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
const rows = () =>
  js(`[...document.querySelectorAll('.tabs .tab[data-key^="t"]')].map((e) => ({ id: Number(e.dataset.key.slice(1)),
    title: e.querySelector('.title')?.textContent.replace(', pinned', '').trim() ?? '', active: e.classList.contains('active'),
    split: e.getAttribute('data-split'), say: e.getAttribute('aria-roledescription') }))`);
const idOf = async (t) => (await rows()).find((r) => r.title === t)?.id;
const st = () => call('split.stateTest');
const pv = () => call('linkPreview.stateTest');
const winOf = (s, id) => s.tabs.find((t) => t.id === id);
const brief = (s) =>
  `active=${s.active} partner=${s.partner} pairs=${JSON.stringify(s.pairs)} ` +
  s.tabs.filter((t) => t.visible).map((t) => `${t.id}:${t.rect.join(',')}`).join(' ');
async function openTab(n) {
  await call('tabs.new', { url: url(n) });
  return until(async () => !!(await idOf(`SV ${n.toUpperCase()}`)), 10000);
}
const pageTarget = async (u) => (await targets()).find((x) => x.type === 'page' && x.url === u);

// ---------------------------------------------------------------- restart: the pair comes back
if (phase === 'restart') {
  check(await until(async () => !!(await idOf('SV B')) && !!(await idOf('SV A')), 15000), 'restart: the tabs came back');
  const a = await idOf('SV A');
  const b = await idOf('SV B');
  let s = await st();
  const pair = s.pairs.find((p) => (p.first === a && p.second === b) || (p.first === b && p.second === a));
  check(!!pair, 'restart: the split view pair came back', JSON.stringify(s.pairs));
  check(pair?.first === a && pair?.second === b, 'restart: …with A on the left');
  check(pair?.ratio === 400, 'restart: …and its divider where it was (40 %)', String(pair?.ratio));
  check(pair?.vertical === false, 'restart: …side by side');
  await call('tabs.activate', { id: b });
  check(await until(async () => (s = await st()).shown && winOf(s, a)?.visible && winOf(s, b)?.visible, 10000), 'restart: both panes show', brief(s));
  check(await until(async () => (await rows()).filter((r) => r.split).length === 2, 5000), 'restart: the tab list joins the two rows');
  server.close();
  sb.ws.close();
  process.exit(failed ? 1 : 0);
}

// ---------------------------------------------------------------- setup
check(await until(async () => (await rows()).length >= 1), 'sidebar shows the first tab');
for (const n of ['a', 'b', 'c']) check(await openTab(n), `page ${n.toUpperCase()} open`);
const A = await idOf('SV A');
const B = await idOf('SV B');
const C = await idOf('SV C');

// ---------------------------------------------------------------- open: two tabs side by side
check((await call('split.open', { id: A, with: B }))?.ok === true, 'split.open: A with B');
let s;
check(await until(async () => (s = await st()).shown === true, 5000), 'the split view shows', brief(s ?? (await st())));
s = await st();
const scale = s.scale;
const W = s.areaWidth;
const H = s.areaHeight;
const gap = Math.round(8 * scale);
const wa = winOf(s, A);
const wb = winOf(s, B);
check(s.active === A && s.partner === B, 'A is the focused pane (active), B next to it', brief(s));
check(s.pairs.length === 1 && s.pairs[0].first === A && s.pairs[0].second === B && s.pairs[0].ratio === 500, 'one pair, A left, halves', JSON.stringify(s.pairs));
check(wa?.visible && wb?.visible, 'both pages are on screen', brief(s));
check(!s.tabs.some((t) => t.visible && t.id !== A && t.id !== B), 'no other tab is on screen', brief(s));
check(wa && wb && wa.rect[0] < wb.rect[0] && wa.rect[1] === wb.rect[1], 'A on the left of B, same top', brief(s));
const ring = Math.round(2 * scale);
const half = (W - gap) / 2;
check(wa && Math.abs(wa.rect[2] - (half - 2 * ring)) <= 2 && Math.abs(wb.rect[2] - (half - 2 * ring)) <= 2, 'two panes of half the width each (minus the divider and rings)', `W=${W} gap=${gap} ${wa?.rect} ${wb?.rect}`);
check(wb && wa && Math.abs(wb.rect[0] - (wa.rect[0] + wa.rect[2]) - (gap + 2 * ring)) <= 2, 'the divider between them', `${wa?.rect} ${wb?.rect}`);
check(s.backdrop === true, 'the backdrop (rings, divider) is on screen');
const sstate = await call('split.state');
check(Array.isArray(sstate?.pairs) && sstate.pairs[0]?.first === A, 'split.state gives the pairs', JSON.stringify(sstate));
check(await until(async () => {
  const r = await rows();
  return r.find((x) => x.id === A)?.split === 'first' && r.find((x) => x.id === B)?.split === 'second';
}, 5000), 'the tab list joins the two rows (data-split first / second)');
check((await rows()).find((x) => x.id === A)?.say === 'Split view, left pane', 'the rows say which pane they are', (await rows()).find((x) => x.id === A)?.say);
const ringColor = await js(`getComputedStyle(document.querySelector('[data-key="t${A}"]'), '::after').borderTopStyle`);
check(ringColor === 'solid', 'styles/split.css loaded (the joined frame)', ringColor);

// ---------------------------------------------------------------- focus
await call('split.clickTest', { pane: 1 });
check(await until(async () => (await st()).active === B, 5000), 'a click into the right pane makes B the focused pane', brief(await st()));
s = await st();
check(winOf(s, A)?.visible && winOf(s, B)?.visible && s.shown, 'both panes still show after the focus moved', brief(s));
const addr = await js(`document.querySelector('.address input, input.address, [role="combobox"]')?.value ?? ''`);
check(addr.includes('/b'), 'the address field shows the focused pane (B)', addr);
await call('split.clickTest', { pane: 0, backdrop: true });
check(await until(async () => (await st()).active === A, 5000), 'a click on the left pane\'s ring focuses A again', brief(await st()));
await call('commands.run', { id: 'split.focusOther' });
check(await until(async () => (await st()).active === B, 5000), 'the command "Focus other pane" moves to B');
await call('commands.run', { id: 'split.focusOther' });
check(await until(async () => (await st()).active === A, 5000), '…and back to A');

// ---------------------------------------------------------------- divider
const areaX0 = wa.rect[0] - ring;
await call('split.dividerTest', { pos: Math.round(areaX0 + W * 0.4) });
check(await until(async () => Math.abs((await st()).pairs[0].ratio - 400) <= 3, 3000), 'dragging the divider to 40 % (ratio 400)', JSON.stringify((await st()).pairs));
s = await st();
check(winOf(s, A).rect[2] < winOf(s, B).rect[2], 'the left pane is narrower now', brief(s));
await call('split.dividerTest', { pos: areaX0 + 5 });
s = await st();
const minPx = Math.round(320 * scale);
check(winOf(s, A).rect[2] + 2 * ring >= minPx - 2, 'the divider stops at the minimum pane width (320 DIP)', `${winOf(s, A).rect[2]} vs ${minPx}`);
await call('split.dividerTest', { reset: true });
check(await until(async () => (await st()).pairs[0].ratio === 500, 3000), 'a double-click on the divider: halves again');

// ---------------------------------------------------------------- swap, orientation
await call('split.swap', { id: A });
check(await until(async () => (await st()).pairs[0]?.first === B, 3000), 'swap: B is on the left now', JSON.stringify((await st()).pairs));
check(await until(async () => {
  const r = await rows();
  return r.findIndex((x) => x.id === B) < r.findIndex((x) => x.id === A);
}, 3000), 'swap: the tab list shows B above A');
s = await st();
check(winOf(s, B).rect[0] < winOf(s, A).rect[0], 'swap: B\'s page is on the left', brief(s));
await call('split.swap', { id: A });
await until(async () => (await st()).pairs[0]?.first === A, 3000);
await call('split.orientation', { id: A, vertical: true });
check(await until(async () => (await st()).pairs[0]?.vertical === true, 3000), 'top and bottom');
s = await st();
check(winOf(s, A).rect[1] < winOf(s, B).rect[1] && Math.abs(winOf(s, A).rect[0] - winOf(s, B).rect[0]) <= 1, 'top and bottom: A above B', brief(s));
await call('split.orientation', { id: A, vertical: false });
await until(async () => (await st()).pairs[0]?.vertical === false, 3000);

// ---------------------------------------------------------------- another tab: the pair hides, comes back
await call('tabs.activate', { id: C });
check(await until(async () => {
  const x = await st();
  return x.active === C && !x.shown && winOf(x, C)?.visible && !winOf(x, A)?.visible && !winOf(x, B)?.visible;
}, 5000), 'another tab on screen: the pair steps aside', brief(await st()));
await call('tabs.activate', { id: B });
check(await until(async () => {
  const x = await st();
  return x.shown && winOf(x, A)?.visible && winOf(x, B)?.visible;
}, 5000), 'back to B: both panes show again', brief(await st()));

// ---------------------------------------------------------------- drag a tab onto the page area
const sidebarW = await js('innerWidth');
await call('tabs.activate', { id: C });
await until(async () => (await st()).active === C, 3000);
const z = await call('split.dragOver', { id: A, x: sidebarW + Math.round((W / scale) * 0.9), y: 300 });
check(z?.zone === 'right', 'dragging A over the right part of the page area: the right drop zone', JSON.stringify(z));
check((await st()).dropZone === 1, 'the drop zone shows');
const z2 = await call('split.dragOver', { id: A, x: sidebarW + Math.round((W / scale) * 0.5), y: 300 });
check(z2?.zone === 'none', 'in the middle: no drop zone', JSON.stringify(z2));
await call('split.dragOver', { id: A, x: sidebarW + 20, y: 300 });
await call('split.dragEnd', { id: A, drop: true });
check(await until(async () => {
  const x = await st();
  return x.pairs.some((p) => p.first === A && p.second === C);
}, 3000), 'dropped on the left: A left of C (A\'s old pair ended)', JSON.stringify((await st()).pairs));
check((await st()).pairs.length === 1, 'one pair (a tab is in one pair at most)', JSON.stringify((await st()).pairs));

// ---------------------------------------------------------------- separate, close one tab
await call('split.separate', { id: A });
check(await until(async () => (await st()).pairs.length === 0, 3000), 'separate: no pair left');
s = await st();
check(!s.shown && s.tabs.filter((t) => t.visible).length === 1, 'separate: the focused page alone fills the page area', brief(s));
await call('split.open', { id: C, with: B });
await until(async () => (await st()).shown, 3000);
await call('tabs.close', { id: B });
check(await until(async () => {
  const x = await st();
  return x.pairs.length === 0 && x.active === C && winOf(x, C)?.visible && winOf(x, C).rect[2] >= W - 1;
}, 5000), 'closing one tab of a pair: the other fills the page area', brief(await st()));
check(await until(async () => (await rows()).every((r) => !r.split), 3000), 'the tab list drops the joined look');

// ---------------------------------------------------------------- the page's full screen (Windows; macOS refuses DevTools-made requests)
// (The closed B may still be listed for a moment: wait for the new one.)
await until(async () => !(await rows()).some((r) => r.id === B), 5000);
await openTab('b');
const B2 = await idOf('SV B');
check(B2 && B2 !== B, 'a new tab B for the full screen check');
await call('split.open', { id: A, with: B2 });
await until(async () => (await st()).shown, 3000);
await call('tabs.activate', { id: A });
if (!mac) {
  const tA = await pageTarget(url('a'));
  if (tA) {
    const pa = await connect(tA);
    const hadKeys = await pa.js('document.hasFocus()');
    const r = await pa.js(`document.body.requestFullscreen().then(() => 'ok', (e) => String(e))`, true);
    check(r === 'ok', 'a pane\'s page asks for full screen');
    check(await until(async () => {
      const x = await st();
      return !x.shown && winOf(x, A)?.visible && !winOf(x, B2)?.visible;
    }, 5000), 'page full screen: that pane alone fills the window', brief(await st()));
    // The pane's page keeps the keys in full screen (a video's Space / K / arrows), as in a window without a split.
    // Only when it had them: a test window behind the owner's apps has no focus to give.
    if (hadKeys) check(await until(() => pa.js('document.hasFocus()'), 3000), 'page full screen: the pane\'s page keeps the keys');
    else info('page full screen: the page had no focus before (window not in front); focus not checked');
    await pa.js(`document.exitFullscreen().then(() => 'ok', (e) => String(e))`, true);
    check(await until(async () => {
      const x = await st();
      return x.shown && winOf(x, A)?.visible && winOf(x, B2)?.visible;
    }, 8000), 'leaving full screen (Esc): the split view comes back', brief(await st()));
    pa.ws.close();
  } else check(false, 'the page target of A');
} else info('page full screen from a pane: not driven on macOS (DevTools requests are refused there, KNOWN_GAPS "Split view and link preview")');

// ---------------------------------------------------------------- link preview: Shift+click
await call('split.separate', { id: A });
await openTab('links');
const L = await idOf('SV LINKS');
const tl = await pageTarget(url('links'));
const pl = await connect(tl);
await until(() => pl.js(`document.readyState === 'complete'`), 5000);
async function clickLink(sel, modifiers) {
  const r = await pl.js(`(() => { const b = document.querySelector(${JSON.stringify(sel)}).getBoundingClientRect(); return [b.left + 20, b.top + 20]; })()`);
  const [x, y] = r;
  await pl.send('Input.dispatchMouseEvent', { type: 'mouseMoved', x, y, modifiers });
  await pl.send('Input.dispatchMouseEvent', { type: 'mousePressed', x, y, button: 'left', buttons: 1, clickCount: 1, modifiers });
  await pl.send('Input.dispatchMouseEvent', { type: 'mouseReleased', x, y, button: 'left', buttons: 0, clickCount: 1, modifiers });
}
let p = await pv();
check(p.mode === 'shift' && p.open === false && p.liveBrowsers === 0, 'link preview: off screen at first, setting "shift"', JSON.stringify(p));
const opened0 = p.opened;
const tabsBefore = (await rows()).length;
await clickLink('#l1', 8);
check(await until(async () => (p = await pv()).open === true, 5000), 'Shift+click on a link opens the preview', JSON.stringify(p));
check(p.url === url('d') && p.opener === L, '…of that link, over its tab', JSON.stringify(p));
check(await until(async () => (p = await pv()).phase === 'open', 5000), 'the card arrives and the page shows (phase open)', JSON.stringify(p));
check(p.liveBrowsers === 2, 'two preview browsers (card and page)', String(p.liveBrowsers));
const card = p.card;
const pg = p.page;
check(card[4] === true && card[2] === p.areaWidth && card[3] === p.areaHeight, 'the card\'s page covers the page area', JSON.stringify(card));
check(pg[4] === true, 'the previewed page is on screen', JSON.stringify(pg));
const cw = Math.round(p.areaWidth * 0.75);
check(Math.abs(pg[2] - (cw - 2 * scale)) <= 3 && pg[0] > 0 && pg[1] > 0, 'the page is about 75 % of the page area wide, inside the card', `${pg} area ${p.areaWidth}x${p.areaHeight}`);
check((await rows()).length === tabsBefore, 'no tab was opened');
const pvPage = await pageTarget(url('d'));
check(!!pvPage, 'the previewed page is a real page (its own target)');
const card0 = (await targets()).find((x) => x.url.startsWith('veyra://preview/'));
check(!!card0, 'the card is veyra://preview/');
if (card0) {
  const cc = await connect(card0);
  const head = await cc.js(`[document.querySelector('.title')?.textContent ?? '', [...document.querySelectorAll('header button')].map((b) => b.textContent.trim() || b.getAttribute('aria-label'))]`);
  check(head[0] === 'SV D', 'the card\'s header shows the page title', head[0]);
  check(JSON.stringify(head[1]) === JSON.stringify(['Open as tab', 'Open in split view', 'Close preview']), 'the header has Open as tab, Open in split view, Close', JSON.stringify(head[1]));
  // Esc in the card.
  await cc.send('Input.dispatchKeyEvent', { type: 'rawKeyDown', key: 'Escape', code: 'Escape', windowsVirtualKeyCode: 27 });
  await cc.send('Input.dispatchKeyEvent', { type: 'keyUp', key: 'Escape', code: 'Escape', windowsVirtualKeyCode: 27 });
  check(await until(async () => (await pv()).open === false, 3000), 'Esc closes the preview', JSON.stringify(await pv()));
  cc.ws.close();
}
check(await until(async () => (await pv()).liveBrowsers === 0, 5000), 'both preview browsers are gone', String((await pv()).liveBrowsers));
check((await pv()).opened === opened0 + 1, 'one preview was opened');

// Open as tab.
await clickLink('#l2', 8);
await until(async () => (await pv()).phase === 'open', 5000);
await call('linkPreview.actionTest', { action: 'tab' });
check(await until(async () => !!(await idOf('SV E')), 5000), '"Open as tab": the page is a tab now');
check(await until(async () => (await st()).active === (await idOf('SV E')), 3000), '…the active one');
check(await until(async () => (await pv()).liveBrowsers === 0, 5000), '…and the preview is gone');
await call('tabs.activate', { id: L });
await until(async () => (await st()).active === L, 3000);
// Open in split view.
await clickLink('#l1', 8);
await until(async () => (await pv()).phase === 'open', 5000);
await call('linkPreview.actionTest', { action: 'split' });
check(await until(async () => {
  const x = await st();
  const d = await idOf('SV D');
  return !!d && x.pairs.some((pp) => pp.first === L && pp.second === d) && x.active === d;
}, 5000), '"Open in split view": the page next to its opener, focused', JSON.stringify((await st()).pairs));
await call('split.separate', { id: L });
await call('tabs.activate', { id: L });
await until(async () => (await st()).active === L, 3000);
// A pop-up from the previewed page becomes a normal tab.
await call('linkPreview.openTest', { url: url('popup') });
await until(async () => (await pv()).phase === 'open', 5000);
const tp = await pageTarget(url('popup'));
if (tp) {
  const pp = await connect(tp);
  await until(() => pp.js(`document.readyState === 'complete'`), 5000);
  const r = await pp.js(`(() => { const b = document.getElementById('pop').getBoundingClientRect(); return [b.left + 10, b.top + 10]; })()`);
  await pp.send('Input.dispatchMouseEvent', { type: 'mousePressed', x: r[0], y: r[1], button: 'left', buttons: 1, clickCount: 1 });
  // The click closes the preview (and this page): its answer may never come.
  void pp.send('Input.dispatchMouseEvent', { type: 'mouseReleased', x: r[0], y: r[1], button: 'left', buttons: 0, clickCount: 1 }).catch(() => {});
  check(await until(async () => !!(await idOf('SV C')), 5000), 'a target=_blank link in the preview opens a normal tab');
  check(await until(async () => (await pv()).open === false, 3000), '…and the preview closes (the user goes there)');
  pp.ws.close();
} else check(false, 'the preview\'s page target');
await call('tabs.activate', { id: L });
await until(async () => (await st()).active === L, 3000);
// Another tab on screen closes the preview.
await call('linkPreview.openTest', { url: url('d') });
await until(async () => (await pv()).open === true, 5000);
await call('tabs.activate', { id: A });
check(await until(async () => (await pv()).open === false, 3000), 'another tab on screen closes the preview');
await call('tabs.activate', { id: L });
await until(async () => (await st()).active === L, 3000);

// The setting: off -> Shift+click opens a new window again; alt -> Alt+click previews.
await call('settings.set', { key: 'tabs.linkPreview', value: 'off' });
await until(async () => (await pv()).mode === 'off', 3000);
const before = (await pv()).opened;
const windowsBefore = (await targets()).filter((x) => x.url.startsWith('veyra://ui/')).length;
await clickLink('#l2', 8);
check(await until(async () => (await targets()).filter((x) => x.url.startsWith('veyra://ui/')).length > windowsBefore, 8000), 'setting off: Shift+click opens a new window');
check((await pv()).opened === before, 'setting off: no preview');
// Close the new window (its sidebar target): window.close from its own bridge.
const extra = (await targets()).filter((x) => x.url.startsWith('veyra://ui/') && x.id !== sidebarTarget.id);
for (const t of extra) {
  const w = await connect(t);
  await w.js(`new Promise((res) => window.cefQuery({ request: JSON.stringify({ v: 1, cmd: 'commands.run', args: { id: 'window.close' } }), persistent: false, onSuccess: res, onFailure: res }))`).catch(() => {});
  w.ws.close();
}
await sleep(1000);
await call('settings.set', { key: 'tabs.linkPreview', value: 'alt' });
await until(async () => (await pv()).mode === 'alt', 3000);
await sleep(300); // The mode reaches the page's renderer.
const clicks0 = await pl.js('window.clicks');
await clickLink('#l1', 1);
check(await until(async () => (await pv()).open === true, 5000), 'setting "alt": Alt+click on a link opens the preview', JSON.stringify(await pv()));
check((await pl.js('window.clicks')) === clicks0, 'the page never saw the Alt+click (no download, no page handler)');
await call('linkPreview.closeTest', { animate: true });
check(await until(async () => (await pv()).liveBrowsers === 0, 5000), 'closed (animated): both browsers gone');
await clickLink('#l1', 8);
await sleep(800);
check((await pv()).open === false, 'setting "alt": Shift+click does not preview');
for (const t of (await targets()).filter((x) => x.url.startsWith('veyra://ui/') && x.id !== sidebarTarget.id)) {
  const w = await connect(t);
  await w.js(`new Promise((res) => window.cefQuery({ request: JSON.stringify({ v: 1, cmd: 'commands.run', args: { id: 'window.close' } }), persistent: false, onSuccess: res, onFailure: res }))`).catch(() => {});
  w.ws.close();
}
await call('settings.set', { key: 'tabs.linkPreview', value: 'shift' });
await until(async () => (await pv()).mode === 'shift', 3000);
await call('tabs.activate', { id: L });
await until(async () => (await st()).active === L, 3000);
pl.ws.close();

// ---------------------------------------------------------------- leak loop: 50 previews
function processStats() {
  try {
    if (mac) {
      const out = execFileSync('ps', ['-axo', 'pid=,rss=,command='], { encoding: 'utf8' });
      const dir = process.env.VEYRA_PROFILE_DIR ?? '';
      const lines = out.split('\n').filter((l) => dir && l.includes(dir));
      const rss = lines.reduce((n, l) => n + Number(l.trim().split(/\s+/)[1] ?? 0), 0);
      return { procs: lines.length, mb: Math.round(rss / 1024), handles: -1, threads: -1 };
    }
    const dir = (process.env.VEYRA_PROFILE_DIR ?? '').replace(/'/g, "''");
    const ps = `$p = Get-CimInstance Win32_Process | Where-Object { $_.CommandLine -like '*${dir}*' -and $_.Name -eq 'veyra.exe' };` +
      `$ids = $p.ProcessId; $g = Get-Process -Id $ids -ErrorAction SilentlyContinue;` +
      `'{0} {1} {2} {3}' -f $g.Count, [math]::Round((($g | Measure-Object WorkingSet64 -Sum).Sum) / 1MB), ($g | Measure-Object HandleCount -Sum).Sum, (($g | ForEach-Object { $_.Threads.Count }) | Measure-Object -Sum).Sum`;
    const out = execFileSync('powershell', ['-NoProfile', '-Command', ps], { encoding: 'utf8' }).trim().split(/\s+/).map(Number);
    return { procs: out[0], mb: out[1], handles: out[2], threads: out[3] };
  } catch (e) {
    return { procs: -1, mb: -1, handles: -1, threads: -1, error: String(e).slice(0, 120) };
  }
}
await sleep(1500);
const s0 = processStats();
measure(`before the loop: ${JSON.stringify(s0)}`);
const t0 = Date.now();
let loopOk = true;
let slowest = 0;
for (let i = 0; i < 50; i++) {
  const ts = Date.now();
  await call('linkPreview.openTest', { url: url(i % 2 ? 'd' : 'e') });
  if (!(await until(async () => (await pv()).phase === 'open', 15000))) {
    loopOk = false;
    info(`loop ${i}: the preview did not open ${JSON.stringify(await pv())}`);
    await call('linkPreview.closeTest', { animate: false });  // (So the checks below still see a leak.)
    await until(async () => (await pv()).liveBrowsers === 0, 8000);
    break;
  }
  slowest = Math.max(slowest, Date.now() - ts);
  await call('linkPreview.closeTest', { animate: i % 2 === 0 });
  if (!(await until(async () => (await pv()).liveBrowsers === 0 && !(await pv()).open, 8000))) {
    loopOk = false;
    info(`loop ${i}: the preview browsers did not go ${JSON.stringify(await pv())}`);
    break;
  }
}
check(loopOk, 'leak loop: 50 previews opened (card on screen, page showing) and closed');
measure(`leak loop: ${((Date.now() - t0) / 1000).toFixed(1)} s for 50, slowest open ${slowest} ms`);
await sleep(4000); // Renderer processes of closed pages leave.
const s1 = processStats();
measure(`after the loop: ${JSON.stringify(s1)}`);
check((await pv()).liveBrowsers === 0, 'leak loop: no preview browser left', String((await pv()).liveBrowsers));
const leftover = (await targets()).filter((x) => x.url.startsWith('veyra://preview/') || x.url === url('d') || x.url === url('e'));
check(leftover.length <= 2, 'leak loop: no preview page left among the targets (the D / E tabs stay)', leftover.map((x) => x.url).join(', '));
if (s0.procs > 0 && s1.procs > 0) {
  check(s1.procs <= s0.procs + 1, 'leak loop: the process count stays flat', `${s0.procs} -> ${s1.procs}`);
  check(s1.mb <= s0.mb + 120, 'leak loop: memory stays about flat (< 120 MB more)', `${s0.mb} -> ${s1.mb} MB`);
  if (s0.handles > 0) check(s1.handles <= s0.handles * 1.15 + 300, 'leak loop: handles stay about flat', `${s0.handles} -> ${s1.handles}`);
  if (s0.threads > 0) check(s1.threads <= s0.threads * 1.15 + 30, 'leak loop: threads stay about flat', `${s0.threads} -> ${s1.threads}`);
} else info(`process numbers not available: ${JSON.stringify(s1)}`);

// ---------------------------------------------------------------- for the restart: A | B at 40 %
const Bn = (await idOf('SV B')) ?? B2;
await call('split.open', { id: A, with: Bn });
await until(async () => (await st()).shown, 3000);
await call('split.setRatio', { id: A, ratio: 400 });
check(await until(async () => (await st()).pairs.find((x) => x.first === A)?.ratio === 400, 3000), 'the divider at 40 % before the restart');
check((await call('session.setStartup', { mode: 'restore' }))?.ok === true, 'startup: continue where you left off');
await sleep(1500); // The session saves.
server.close();
void call('app.quit').catch(() => {});
await sleep(500);
sb.ws.close();
process.exit(failed ? 1 : 0);
