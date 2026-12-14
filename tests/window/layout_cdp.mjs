// Page bounds next to the tab panel (VT-002 / WIN-007, owner report 0.2.9 "YouTube looked cut under the expanded
// panel"), for tests/window/layout_e2e.ps1 (Windows) and layout_e2e_mac.sh:
//   node layout_cdp.mjs <port> <win|mac> <browserPid> [shotsDir]
// Drives a Veyra test build over its test-only CDP port: bridge commands from the sidebar page and DevTools mouse
// events into the sidebar (never OS input). A loopback server serves a YouTube-like single-page app (fixed top bar,
// responsive grid, history.pushState navigation). After every transition the test-only `sidebar.layoutTest` says
// where the panel, the title strip, the tab area and the active page's own window are (client pixels), and the page
// says its innerWidth. Checks: the page fills exactly the area next to the panel (same left edge as the title strip,
// nothing under the panel) and its renderer got that size, after: expanded -> rail, a peek (Ctrl+L / sidebar.peek),
// hover peek (expand on hover) and leaving it, expanding while peeking, a tab switch and a new tab while peeking, a
// window resize while peeking, page full screen and back, the page's own SPA navigation, focus mode and its hover peek.
// A menu opened from the rail is the one peek that covers the page: the page keeps its rail place and size, and the
// rail comes back with the page exactly as before. Prints "PASS|FAIL <what>" / "INFO" lines; exits 1 on any failure.
import { mkdirSync, writeFileSync } from 'node:fs';
import { createServer } from 'node:http';
import { join } from 'node:path';
import { execFileSync } from 'node:child_process';
import { dirname } from 'node:path';
import { fileURLToPath } from 'node:url';

const [port, platform, browserPid, shotsDir] = process.argv.slice(2);
const mac = platform === 'mac';
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
let failed = 0;
const check = (ok, what, detail = '') => {
  console.log(`${ok ? 'PASS' : 'FAIL'}  ${what}${detail ? ` (${detail})` : ''}`);
  if (!ok) failed++;
  return ok;
};
const info = (what) => console.log(`INFO  ${what}`);
if (shotsDir) mkdirSync(shotsDir, { recursive: true });

// ---------------------------------------------------------------- the page: a small YouTube-like SPA
const server = createServer((req, res) => {
  res.writeHead(200, { 'content-type': 'text/html; charset=utf-8', 'cache-control': 'no-store' });
  res.end(`<!doctype html><title>Tube</title><style>
    body{margin:0;font:14px system-ui;background:#0f0f0f;color:#fff}
    header{position:fixed;top:0;left:0;right:0;height:56px;background:#212121;display:flex;align-items:center;gap:16px;padding:0 16px}
    .logo{background:#e00;padding:4px 10px;border-radius:6px}.search{flex:1;max-width:560px;margin:auto;height:34px;border:1px solid #555;border-radius:17px}
    main{padding:72px 24px 24px;display:grid;grid-template-columns:repeat(auto-fill,minmax(280px,1fr));gap:16px}
    main div{height:150px;background:#333;border-left:6px solid #2e2}
    #edge{position:fixed;left:0;top:0;bottom:0;width:4px;background:#ff0}</style>
    <header><span class="logo">Tube</span><span class="search"></span><span>AV</span></header><main id=m></main><div id=edge></div>
    <script>
      const fill = (n) => { m.innerHTML = '<div></div>'.repeat(n); };
      fill(12);
      window.nav = (n) => { history.pushState({ n }, '', '/watch?v=' + n); document.title = 'Tube ' + n; fill(6 + (n % 5)); };
      addEventListener('popstate', () => fill(12));
    </script>`);
});
await new Promise((r) => server.listen(0, '127.0.0.1', r));
const origin = `http://127.0.0.1:${server.address().port}`;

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
const call = (cmd, args = {}) =>
  sb.js(`new Promise((res) => window.cefQuery({ request: JSON.stringify({ v: 1, cmd: ${JSON.stringify(cmd)}, args: ${JSON.stringify(args)} }),
    persistent: false, onSuccess: (r) => { try { res(JSON.parse(r)); } catch { res(r); } }, onFailure: (c, m) => res(c + ' ' + m) }))`);
const until = async (fn, ms = 6000) => {
  for (let waited = 0; waited < ms; waited += 100) {
    try {
      if (await fn()) return true;
    } catch {
      /* Navigating. */
    }
    await sleep(100);
  }
  return false;
};
await until(async () => typeof (await call('sidebar.layoutTest')) === 'object', 15000);

/** The active page's CDP connection (reconnected when the active tab changes). */
let page = null;
let pageId = '';
async function attachActive(urlPrefix) {
  let t;
  await until(async () => {
    t = (await targets()).find((x) => x.type === 'page' && x.url.startsWith(urlPrefix));
    return !!t;
  }, 10000);
  if (!t) return false;
  if (t.id !== pageId) {
    page?.ws.close();
    page = await connect(t);
    pageId = t.id;
  }
  return true;
}

const shot = (name) => {
  if (!shotsDir || mac) return;
  try {
    execFileSync('powershell', ['-NoProfile', '-ExecutionPolicy', 'Bypass', '-File',
      join(dirname(fileURLToPath(import.meta.url)), '..', 'tabs', 'tabsplus_shot.ps1'), browserPid, join(shotsDir, `${name}.png`)], { stdio: 'ignore' });
  } catch {
    info(`window shot ${name} failed`);
  }
};

const right = (r) => r[0] + r[2];
/**
 * Waits until the layout settles, then checks: the page fills the tab area exactly (unless |overPage|), the title
 * strip starts where the page does, nothing of the page lies under the panel, and the renderer has that width.
 */
async function expectLayout(what, { overPage = false, peek, collapsed } = {}) {
  let L;
  let inner = -1;
  const ok = (l, iw) => {
    if (typeof l !== 'object' || !l.page) return false;
    if (peek !== undefined && l.peek !== peek) return false;
    if (collapsed !== undefined && l.collapsed !== collapsed) return false;
    if (l.overPage !== overPage) return false;
    const widthOk = Math.abs(iw * l.scale - l.page[2]) <= Math.ceil(l.scale);
    if (overPage) return l.page[0] < l.area[0] && right(l.page) === right(l.area) && widthOk;
    return l.page[0] === l.area[0] && l.page[2] === l.area[2] && l.page[3] === l.area[3] && l.area[0] >= right(l.sidebar) &&
      l.strip[0] === l.area[0] && widthOk;
  };
  const settled = await until(async () => {
    L = await call('sidebar.layoutTest');
    inner = page ? await page.js('innerWidth') : -1;
    return ok(L, inner);
  }, 5000);
  check(settled, what, `panel ${L?.sidebar?.[2]} px, strip x ${L?.strip?.[0]}, area x ${L?.area?.[0]} w ${L?.area?.[2]}, page x ${L?.page?.[0]} w ${L?.page?.[2]}, innerWidth ${inner}, peek ${L?.peek}, over ${L?.overPage}`);
  return L;
}

// ---------------------------------------------------------------- setup
await call('nav.go', { text: `${origin}/` });
let navigated = await attachActive(origin);
if (!navigated) {
  // Older builds: navigate the first page target directly.
  const t = (await targets()).find((x) => x.type === 'page' && !x.url.startsWith('veyra://ui/'));
  if (t) {
    page = await connect(t);
    pageId = t.id;
    await page.send('Page.navigate', { url: `${origin}/` });
    navigated = await attachActive(origin);
  }
}
check(navigated, 'the test page is open');
await until(async () => (await page.js('document.readyState')) === 'complete');
await call('sidebar.setCollapsed', { collapsed: false });
const L0 = await expectLayout('expanded: the page fills the area next to the panel', { collapsed: false, peek: false });
shot('layout-01-expanded');

// ---------------------------------------------------------------- rail
await call('sidebar.setCollapsed', { collapsed: true });
const rail = await expectLayout('rail: the page moves to the rail and gets wider', { collapsed: true, peek: false });
check(rail.area[2] > L0.area[2], 'rail: the page is wider than next to the panel');
shot('layout-02-rail');

// ---------------------------------------------------------------- peek (Ctrl+L / sidebar.peek)
await call('sidebar.peek', { open: true });
await expectLayout('peek: the page moves next to the open panel, nothing under it', { peek: true });
shot('layout-03-peek');
await call('sidebar.peek', { open: false });
await expectLayout('peek closed: the page is back at the rail, rail width', { peek: false, collapsed: true });

// ---------------------------------------------------------------- hover peek (expand on hover)
const layoutEvt = async () => sb.js(`document.documentElement.hasAttribute('data-rail')`);
await call('commands.run', { id: 'tabPanel.toggleExpandOnHover' });
// The sidebar learns the new setting through an event: move out and in again until the hover opens the panel.
await sleep(400);
let hovered = false;
for (let i = 0; i < 3 && !hovered; i++) {
  await sb.send('Input.dispatchMouseEvent', { type: 'mouseMoved', x: 2000, y: 320 });
  await sb.send('Input.dispatchMouseEvent', { type: 'mouseMoved', x: 20, y: 320 });
  hovered = await until(async () => (await call('sidebar.layoutTest')).peek === true, 2000);
}
check(hovered && !(await layoutEvt()), 'hover: the rail opens');
await expectLayout('hover peek: the page sits next to the panel, the title strip with it', { peek: true });
shot('layout-04-hover-peek');
// Leave the panel: the pointer goes to the page (a DevTools move outside the sidebar's view).
await sb.send('Input.dispatchMouseEvent', { type: 'mouseMoved', x: 2000, y: 320 });
await sb.send('Input.dispatchMouseEvent', { type: 'mouseMoved', x: -50, y: -50 });
check(await until(async () => (await call('sidebar.layoutTest')).peek === false && (await layoutEvt()), 3000), 'leaving the panel brings the rail back');
await expectLayout('hover left: the page is back at the rail', { peek: false });
shot('layout-05-hover-left');

// ---------------------------------------------------------------- expand while peeking
await call('sidebar.peek', { open: true });
await expectLayout('peek again', { peek: true });
await call('sidebar.setCollapsed', { collapsed: false });
await expectLayout('expanded from a peek: the page keeps exactly the area next to the panel', { collapsed: false, peek: false });
await call('sidebar.setCollapsed', { collapsed: true });
await expectLayout('rail again', { collapsed: true, peek: false });

// ---------------------------------------------------------------- tabs while peeking
await call('sidebar.peek', { open: true });
await call('tabs.new', { url: `${origin}/?b` });
const second = await attachActive(`${origin}/?b`);
if (!check(second, 'a new tab opens while peeking')) info('new tab step skipped');
else await expectLayout('a new tab while peeking: its page fills the area next to the panel', { peek: true });
const ids = await sb.js(`[...document.querySelectorAll('.tabs [data-key^="t"]')].map((e) => Number(e.dataset.key.slice(1)))`);
if (ids.length >= 2) {
  await call('tabs.activate', { id: ids[0] });
  await attachActive(`${origin}/`);
  await expectLayout('switching tabs while peeking: the other page fills the same area', { peek: true });
  await call('sidebar.peek', { open: false });
  await expectLayout('peek closed after a tab switch', { peek: false });
  await call('tabs.activate', { id: ids[1] });
  await attachActive(`${origin}/?b`);
  await expectLayout('the background tab is laid out for the rail when shown', { peek: false });
  await call('tabs.activate', { id: ids[0] });
  await attachActive(`${origin}/`);
} else {
  info(`tab rows: ${JSON.stringify(ids)}`);
  await call('sidebar.peek', { open: false });
}

// ---------------------------------------------------------------- window resize while peeking
// The test hook resizes the (normal, not maximized) window: CEF's Views window has no CDP window id.
{
  const start = await call('sidebar.layoutTest');
  const w0 = start.clientDip[0];
  const outer = start.windowDip?.[0] ?? w0;
  await call('sidebar.peek', { open: true });
  await call('sidebar.layoutTest', { width: outer - 160 });
  check(await until(async () => (await call('sidebar.layoutTest')).clientDip[0] < w0 - 100, 5000), 'the window got narrower while peeking');
  await expectLayout('a narrower window while peeking: the page follows', { peek: true });
  await call('sidebar.peek', { open: false });
  await expectLayout('the narrower window at the rail', { peek: false });
  await call('sidebar.layoutTest', { width: outer });
  check(await until(async () => (await call('sidebar.layoutTest')).clientDip[0] >= w0 - 2, 5000), 'the window is back to its width');
  await expectLayout('the window back to its width at the rail', { peek: false });
}

// ---------------------------------------------------------------- page full screen and back
const railBefore = await call('sidebar.layoutTest');
const fsRequest = await page.js(`document.documentElement.requestFullscreen().then(() => true, (e) => String(e))`, true);
if (fsRequest !== true && mac) {
  // macOS Alloy tabs refuse a DevTools-made request ("not granted"); a real click is OS input, which tests never send.
  info(`page full screen not checked on macOS: requestFullscreen ${fsRequest}`);
} else {
  if (fsRequest !== true) info(`requestFullscreen: ${fsRequest}`);
  let fsState = '';
  const fsOk = await until(async () => {
    const l = await call('sidebar.layoutTest');
    const el = await page.js('!!document.fullscreenElement');
    fsState = `page ${l.page}, client ${l.clientDip} x ${l.scale}, window ${l.windowDip}, fullscreenElement ${el}`;
    return l.page[2] >= l.clientDip[0] * l.scale - 2 && el;
  }, 8000);
  check(fsOk, 'page full screen: the page covers the window', fsState);
}
shot('layout-06-fullscreen');
await page.js(`document.exitFullscreen().then(() => true, (e) => String(e))`, true);
const back = await expectLayout('full screen left: the page is back next to the rail', { peek: false, collapsed: true });
// macOS leaves full screen with an animation of the whole window (~1 s): the layout above is already right while the
// window is still screen-sized, so wait for the window's old size before comparing.
let backAgain = back;
const t0 = Date.now();
const sameAsBefore = await until(async () => {
  backAgain = await call('sidebar.layoutTest');
  return backAgain.page[0] === railBefore.page[0] && backAgain.page[2] === railBefore.page[2];
}, 5000);
info(`full screen left: the window had its old size after ${Date.now() - t0} ms`);
check(sameAsBefore, 'full screen left: same place and size as before', `${railBefore.page} -> ${backAgain.page}`);
if (sameAsBefore) await expectLayout('full screen left: the page fits the window at its old size', { peek: false, collapsed: true });

// ---------------------------------------------------------------- the page's own SPA navigation
await page.js(`nav(3)`);
await expectLayout('SPA navigation (pushState): the page keeps the area', { peek: false });
await call('sidebar.peek', { open: true });
await page.js(`nav(4)`);
await expectLayout('SPA navigation while peeking', { peek: true });
await call('sidebar.peek', { open: false });
await page.js(`history.back()`);
await expectLayout('SPA back: the page keeps the area', { peek: false });

// ---------------------------------------------------------------- a menu opened from the rail covers the page
const beforeMenu = await call('sidebar.layoutTest');
await call('sidebar.popup', { open: true });
if (mac) {
  // macOS: the page moves beside the panel (a page view reaching under the panel renders only its visible width).
  await expectLayout('a rail menu opens the panel; the page moves beside it (macOS)', { peek: true });
} else {
  const over = await expectLayout('a rail menu opens the panel over the page (the page keeps its place and size)', { overPage: true, peek: true });
  check(right(over.page) === right(beforeMenu.page) && over.page[2] === beforeMenu.page[2], 'the page under a rail menu: same size',
    `${beforeMenu.page} -> ${over.page}`);
}
shot('layout-07-rail-menu');
await call('sidebar.popup', { open: false });
const afterMenu = await expectLayout('the menu closed: the rail and the page exactly as before', { peek: false });
check(afterMenu.page.join() === beforeMenu.page.join(), 'after the rail menu: identical page bounds', `${afterMenu.page}`);

// ---------------------------------------------------------------- focus mode and its hover peek
await call('sidebar.setCollapsed', { collapsed: false });
await call('tabs.focusMode', { on: true });
const zen = await until(async () => sb.js(`document.documentElement.hasAttribute('data-zen')`), 3000);
if (zen) {
  await expectLayout('focus mode: the page fills the window next to the thin edge', { peek: false });
  await sb.send('Input.dispatchMouseEvent', { type: 'mouseMoved', x: 3, y: 300 });
  check(await until(async () => !(await sb.js(`document.documentElement.hasAttribute('data-zen')`)), 3000), 'focus mode: hovering the edge opens the panel');
  await expectLayout('focus mode peek: the page next to the panel', { peek: true });
  await sb.send('Input.dispatchMouseEvent', { type: 'mouseMoved', x: 2000, y: 300 });
  await sb.send('Input.dispatchMouseEvent', { type: 'mouseMoved', x: -50, y: -50 });
  await until(async () => sb.js(`document.documentElement.hasAttribute('data-zen')`), 3000);
  await expectLayout('focus mode: back to the edge', { peek: false });
  await call('tabs.focusMode', { on: false });
} else {
  info('focus mode command not found: step skipped');
}
await call('commands.run', { id: 'tabPanel.toggleExpandOnHover' });

server.close();
console.log(failed ? `RESULT FAIL (${failed})` : 'RESULT PASS');
process.exit(failed ? 1 : 0);
