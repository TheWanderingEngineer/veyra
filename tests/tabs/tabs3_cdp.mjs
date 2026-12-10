// Tabs pack 3 over the test-only CDP port (TST-003), for tests/tabs/tabs3_e2e.ps1 (Windows) and
// tests/tabs/tabs3_e2e_mac.sh:  node tabs3_cdp.mjs <port> <win|mac> <one|two> <browserPid> [shotsDir]
// Two runs on one profile (the second one after a restart):
//   one  TAB-019 closing a tab shows the tab used before it (the bridge, a middle click on a row, a close from
//        another tab's menu keeps the active tab; "next to it" when the setting says so);
//        MEM-009 "Never sleep this tab": the menu toggle and the row's mark, "Sleep other tabs" leaves it awake, an
//        explicit "Sleep tab" still works;
//        TAB-014 a name survives a title that keeps changing, in-page navigations, a reload, sleep and wake, pinning;
//        TAB-018 a long place title is shortened cleanly;
//        VT-006 the auto-hiding panel: out, the page has the window's width; the pointer (simulated through
//        sidebar.autoHideTest: no OS input) resting over the page does nothing, at the edge it slides the panel in
//        (frames measured; Windows: the page keeps its place and size), it stays while the pointer is over it, a
//        menu is open, the sidebar holds the focus or the button is down, then slides out; the reveal and hide
//        delays and the edge follow the settings; Ctrl/Cmd+L brings it; the shortcut command turns it off.
//        Then the window is closed (window.close) so the session is saved.
//   two  after the restart: the named tabs (pinned one too) and the kept-awake tab are back with their state;
//        TAB-001 closing every tab leaves the window with a new tab page, Ctrl/Cmd+W on it does nothing.
// Prints "PASS|FAIL <what>" and "INFO <what>" lines; exits 1 on any failure.
import { createServer } from 'node:http';
import { execFileSync } from 'node:child_process';
import { writeFileSync } from 'node:fs';
import { dirname, join } from 'node:path';
import { fileURLToPath } from 'node:url';

const [port, platform, phase, browserPid, shotsDir] = process.argv.slice(2);
const mac = platform === 'mac';
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
let failed = 0;
const check = (ok, what, detail = '') => {
  console.log(`${ok ? 'PASS' : 'FAIL'}  ${what}${detail ? ` (${detail})` : ''}`);
  if (!ok) failed++;
  return ok;
};
const info = (what) => console.log(`INFO  ${what}`);

// Pages: /p/<name> with a fixed title; /live changes its title every 250 ms and navigates in the page (pushState and
// a #hash) every second; /place has a long location-like title.
const server = createServer((req, res) => {
  const url = req.url ?? '/';
  res.writeHead(200, { 'content-type': 'text/html; charset=utf-8' });
  if (url.startsWith('/live')) {
    res.end(`<!doctype html><title>Live 0</title><body>live<script>
      let n = 0; setInterval(() => { document.title = 'Live ' + (++n) + ' new messages'; }, 250);
      let k = 0; setInterval(() => { k++; if (k % 2) history.pushState({}, '', '/live/step' + k); else location.hash = 'h' + k; }, 1000);
    </script></body>`);
  } else if (url.startsWith('/place')) {
    res.end('<!doctype html><title>Unayzah, Al Qassim, Saudi Arabia Weather Forecast | AccuWeather</title><body>place</body>');
  } else {
    const p = url.replace(/[^a-z0-9]/gi, '');
    res.end(`<!doctype html><title>Page ${p}</title><body>${p}</body>`);
  }
});
await new Promise((r) => server.listen(0, '127.0.0.1', r));
const origin = `http://127.0.0.1:${server.address().port}`;
const pageUrl = (p) => `${origin}/p/${p}`;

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
  ws.onclose = () => {
    for (const p of pending.values()) p.rej(new Error('closed'));
    pending.clear();
  };
  const send = (method, params = {}) =>
    new Promise((res, rej) => {
      const id = ++seq;
      pending.set(id, { res, rej });
      ws.send(JSON.stringify({ id, method, params }));
    });
  // Never waits more than 15 s (a page that went to sleep or closed answers nothing).
  const js = async (expression) => {
    const r = await Promise.race([send('Runtime.evaluate', { expression, awaitPromise: true, returnByValue: true }),
      sleep(15000).then(() => { throw new Error('no answer in 15 s'); })]);
    if (r.exceptionDetails) throw new Error(JSON.stringify(r.exceptionDetails).slice(0, 300));
    return r.result.value;
  };
  const call = (cmd, args = {}) =>
    js(`new Promise((res) => window.cefQuery({ request: JSON.stringify({ v: 1, cmd: ${JSON.stringify(cmd)}, args: ${JSON.stringify(args)} }),
      persistent: false, onSuccess: (r) => { try { res(JSON.parse(r)); } catch { res(r); } }, onFailure: (c, m) => res('error ' + c + ' ' + m) }))`);
  return { ws, send, js, call };
}
const until = async (fn, ms = 8000) => {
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

let sidebarTarget;
for (let i = 0; i < 150 && !sidebarTarget; i++) {
  sidebarTarget = (await targets()).find((x) => x.type === 'page' && x.url.startsWith('veyra://ui/'));
  if (!sidebarTarget) await sleep(300);
}
if (!check(!!sidebarTarget, 'sidebar target')) process.exit(1);
const sb = await connect(sidebarTarget);
await until(() => sb.js("typeof window.cefQuery === 'function' && document.querySelectorAll('.tabs [data-key^=t]').length > 0"), 15000);

const stateTabs = async () => (await sb.call('window.stateTest'))?.state?.tabs ?? [];
const activeId = async () => (await sb.call('window.stateTest'))?.state?.activeId;
const tab = async (id) => (await stateTabs()).find((t) => t.id === id);
const byUrl = async (u) => (await stateTabs()).find((t) => t.url === u || t.url.startsWith(u));
async function open(u) {
  await sb.call('tabs.new', { url: u });
  await until(async () => (await byUrl(u))?.pageTitle && !(await byUrl(u)).loading, 10000);
  return (await byUrl(u))?.id;
}
async function shot(name) {
  if (!shotsDir) return;
  try {
    const r = await sb.send('Page.captureScreenshot', { format: 'png' });
    writeFileSync(join(shotsDir, `${name}-sidebar.png`), Buffer.from(r.data, 'base64'));
    if (!mac && browserPid) {
      execFileSync('powershell', ['-NoProfile', '-ExecutionPolicy', 'Bypass', '-File',
        join(dirname(fileURLToPath(import.meta.url)), 'tabsplus_shot.ps1'), browserPid, join(shotsDir, `${name}-window.png`)], { stdio: 'ignore' });
    }
  } catch (e) {
    info(`shot ${name} failed: ${e.message}`);
  }
}
const mouse = async (type, at, button = 'left') =>
  sb.send('Input.dispatchMouseEvent', { type, x: at[0], y: at[1], button: type === 'mouseMoved' ? 'none' : button,
    clickCount: type === 'mouseMoved' ? 0 : 1, buttons: type === 'mousePressed' ? ({ left: 1, right: 2, middle: 4 })[button] : 0 });
const rowAt = (id) =>
  sb.js(`(async () => { const e = document.querySelector('[data-key="t${id}"]'); if (!e) return null;
    e.scrollIntoView({ block: 'nearest', behavior: 'instant' });
    await new Promise((r) => requestAnimationFrame(() => requestAnimationFrame(r)));
    const r = e.getBoundingClientRect(); return [r.left + Math.min(40, r.width / 2), r.top + r.height / 2]; })()`);

// A settings page for settings.set (only veyra://settings may change settings).
let settings = null;
async function openSettings() {
  if (settings) return settings;
  await sb.call('tabs.new', { url: 'veyra://settings/' });
  for (let i = 0; i < 60 && !settings; i++) {
    const t = (await targets()).find((x) => x.type === 'page' && x.url.startsWith('veyra://settings'));
    if (t) settings = await connect(t);
    else await sleep(200);
  }
  if (settings) await until(() => settings.js("typeof window.cefQuery === 'function'"), 8000);
  // It must stay awake for settings.set (MEM-009 is what keeps it so).
  const st = (await stateTabs()).find((t) => t.url.startsWith('veyra://settings'));
  if (st) await sb.call('tabs.keepAwake', { id: st.id, on: true });
  return settings;
}
const setPref = async (key, value) => {
  const r = await (await openSettings()).call('settings.set', { key, value });
  if (typeof r === 'string' && r.startsWith('error')) info(`settings.set ${key}: ${r}`);
  return r;
};

if (phase === 'one') {
  // ---------------------------------------------------------------- TAB-019: the tab used before
  await openSettings();
  const s = await byUrl('veyra://settings');
  const a = await open(pageUrl('a'));
  const b = await open(pageUrl('b'));
  const c = await open(pageUrl('c'));
  const d = await open(pageUrl('d'));
  check([s?.id, a, b, c, d].every(Boolean), 'five tabs open', JSON.stringify([s?.id, a, b, c, d]));
  for (const id of [b, a, d]) {
    await sb.call('tabs.activate', { id });
    await sleep(300);
  }
  await sb.call('tabs.close', { id: d });
  check(await until(async () => (await activeId()) === a, 3000), 'closing the active tab shows the one used before it (not its neighbour)',
    `active ${await activeId()}, wanted ${a} (neighbour ${c})`);
  await sb.call('tabs.close', { id: c });
  await sleep(500);
  check((await activeId()) === a, 'closing another tab keeps the active one', `active ${await activeId()}`);
  await sb.call('tabs.activate', { id: s.id });
  await sleep(300);
  await sb.call('tabs.activate', { id: a });
  await sleep(300);
  {
    // A middle click on the active row.
    const at = await rowAt(a);
    await mouse('mouseMoved', at);
    await mouse('mousePressed', at, 'middle');
    await mouse('mouseReleased', at, 'middle');
  }
  check(await until(async () => !(await tab(a)) && (await activeId()) === s.id, 3000), 'a middle click closes the row, the tab used before shows',
    `active ${await activeId()}, wanted ${s.id} (neighbour ${b})`);
  // "Next to it".
  check((await setPref('tabs.afterClose', 'next'))?.ok !== false, 'setting: after closing a tab, go to the tab next to it');
  const e = await open(pageUrl('e'));
  for (const id of [e, b]) {
    await sb.call('tabs.activate', { id });
    await sleep(300);
  }
  const order = (await stateTabs()).map((t) => t.id);
  const neighbour = order[order.indexOf(b) + 1] ?? order[order.indexOf(b) - 1];
  await sb.call('tabs.close', { id: b });
  check(await until(async () => (await activeId()) === neighbour, 3000), '"next to it": the neighbour shows', `active ${await activeId()}, wanted ${neighbour}`);
  await setPref('tabs.afterClose', 'recent');

  // ---------------------------------------------------------------- MEM-009: never sleep this tab
  const f = await open(pageUrl('f'));
  const g = await open(pageUrl('g'));
  check((await sb.call('tabs.keepAwake', { id: f, on: true }))?.ok === true, 'tabs.keepAwake on');
  check(await until(async () => (await tab(f))?.keepAwake === true, 2000), 'the state says keepAwake');
  check(await until(() => sb.js(`document.querySelector('[data-key="t${f}"]')?.hasAttribute('data-awake') === true`), 3000), 'the row has its mark');
  await sb.call('tabs.sleepOthers', { id: g });
  await sleep(1200);
  const afterSleep = await stateTabs();
  check(afterSleep.find((t) => t.id === f)?.sleeping === false, '"Sleep other tabs" leaves it awake');
  check(afterSleep.find((t) => t.id === e)?.sleeping === true, '"Sleep other tabs" put another tab to sleep',
    afterSleep.map((t) => `${t.id}:${t.sleeping}`).join(' '));
  {
    // The tab menu shows the toggle as on.
    const at = await rowAt(f);
    await mouse('mouseMoved', at);
    await mouse('mousePressed', at, 'right');
    await mouse('mouseReleased', at, 'right');
    const item = await until(() => sb.js(`[...document.querySelectorAll('[role="menuitemcheckbox"]')].some((x) => /Never sleep this tab/.test(x.textContent) && x.getAttribute('aria-checked') === 'true')`), 3000);
    check(item, 'the tab menu shows "Never sleep this tab" checked');
    await shot('keep-awake-menu-dark');
    await setPref('appearance.theme', 'light');
    await sleep(700);
    await shot('keep-awake-menu-light');
    await setPref('appearance.theme', 'dark');
    await sb.send('Input.dispatchKeyEvent', { type: 'rawKeyDown', key: 'Escape', code: 'Escape', windowsVirtualKeyCode: 27 });
    await sb.send('Input.dispatchKeyEvent', { type: 'keyUp', key: 'Escape', code: 'Escape', windowsVirtualKeyCode: 27 });
    await sleep(400);
  }
  await sb.call('tabs.sleep', { id: f });
  check(await until(async () => (await tab(f))?.sleeping === true, 3000), 'an explicit "Sleep tab" still sleeps it');
  await sb.call('tabs.activate', { id: f });
  await until(async () => (await tab(f))?.sleeping === false, 5000);

  // ---------------------------------------------------------------- TAB-018 / TAB-014: names
  const place = await open(`${origin}/place`);
  check((await tab(place))?.title === 'Unayzah Weather Forecast', 'a long place title is shortened cleanly', (await tab(place))?.title);
  const live = await open(`${origin}/live`);
  check((await sb.call('tabs.rename', { id: live, name: 'My live tab' }))?.ok !== false, 'rename the live tab');
  await sleep(2600); // Ten title changes and two in-page navigations.
  let lt = await tab(live);
  check(lt?.title === 'My live tab' && lt?.renamed === true && /^Live \d+/.test(lt?.pageTitle ?? ''),
    'the name stays while the page keeps changing its title and navigating in the page', JSON.stringify({ title: lt?.title, page: lt?.pageTitle, url: lt?.url }));
  await sb.call('tabs.activate', { id: live });
  await sb.call('nav.reload');
  await sleep(1500);
  check((await tab(live))?.title === 'My live tab', 'a reload keeps the name');
  // Sleep and wake on a quieter named tab (the live page keeps running scripts, the sleep probe may refuse it).
  check((await sb.call('tabs.rename', { id: g, name: 'Name G' }))?.ok !== false, 'rename tab G');
  await sb.call('tabs.sleep', { id: g });
  await until(async () => (await tab(g))?.sleeping === true, 4000);
  check((await tab(g))?.sleeping === true && (await tab(g))?.title === 'Name G', 'asleep, the tab keeps the name', JSON.stringify(await tab(g)));
  await sb.call('tabs.activate', { id: g });
  await until(async () => (await tab(g))?.sleeping === false, 5000);
  await sleep(1500);
  check((await tab(g))?.title === 'Name G', 'woken up, the tab keeps the name');
  await sb.call('tabs.pin', { id: live, pinned: true });
  await sleep(800);
  lt = await tab(live);
  check(lt?.pinned === true && lt?.title === 'My live tab', 'pinned, the tab keeps the name');
  await sb.call('tabs.activate', { id: g });

  // ---------------------------------------------------------------- VT-006: the auto-hiding panel
  const ah = (args = {}) => sb.call('sidebar.autoHideTest', args);
  check((await ah())?.on === false, 'auto-hide is off by default');
  const before = await ah();
  await setPref('appearance.autoHideSidebar', true);
  check(await until(async () => (await ah()).on && (await ah()).width === 1, 3000), 'on: the panel is a 1 DIP edge', JSON.stringify(await ah()));
  await sb.call('tabs.activate', { id: g });
  await sleep(600);
  let st = await ah({ pointer: [400, 300] });
  const clientPx = Math.round(st.clientDip[0] * st.scale);
  if (mac) check(st.page[2] >= clientPx - Math.ceil(st.scale) - 1, 'out: the page has the window\'s width (but the edge)', JSON.stringify(st.page));
  else check(st.page[0] <= 0 && st.page[2] >= clientPx - 1, 'out: the page has the window\'s whole width', `page ${JSON.stringify(st.page)} client ${clientPx}px`);
  check(await until(() => sb.js(`document.documentElement.hasAttribute('data-autohide')`), 2000), 'the sidebar knows (data-autohide)');
  await sleep(700);
  check(!(await ah()).shown, 'the pointer over the page does not bring the panel');
  const pageOut = (await ah()).page;
  await ah({ pointer: [1, 300] });
  // Measure the slide: widths over time.
  const frames = [];
  const t0 = Date.now();
  while (Date.now() - t0 < 1200) {
    const x = await ah();
    frames.push([Date.now() - t0, x.width]);
    if (x.shown && !x.sliding && x.width === x.fullWidth) break;
  }
  st = await ah();
  const distinct = new Set(frames.map((x) => x[1])).size;
  const firstMove = frames.find((x) => x[1] > 1)?.[0] ?? -1;
  const done = frames.find((x) => x[1] === st.fullWidth)?.[0] ?? -1;
  check(st.shown && st.width === st.fullWidth, 'at the edge the panel slides in', JSON.stringify({ width: st.width, full: st.fullWidth }));
  check(distinct >= 5 && done - firstMove >= 120 && done - firstMove <= 450, 'it slides over several frames (about 200 ms)',
    `${distinct} widths, ${firstMove} -> ${done} ms`);
  info(`slide frames: ${frames.map((x) => x.join(':')).join(' ')}`);
  if (!mac) check(JSON.stringify(st.page) === JSON.stringify(pageOut), 'Windows: the page keeps its place and size (no reflow)', `${JSON.stringify(pageOut)} -> ${JSON.stringify(st.page)}`);
  else info(`macOS page out ${JSON.stringify(pageOut)} in ${JSON.stringify(st.page)}`);
  await shot('autohide-in-dark');
  await setPref('appearance.theme', 'light');
  await sleep(700);
  await shot('autohide-in-light');
  await setPref('appearance.theme', 'dark');
  await ah({ pointer: [120, 300] });
  await sleep(900);
  check((await ah()).shown, 'it stays while the pointer is over it');
  await ah({ pointer: [700, 300] });
  await sleep(150);
  check((await ah()).shown, 'it waits for the hide delay before it goes');
  check(await until(async () => !(await ah()).shown && (await ah()).width === 1, 1500), 'then it slides out');
  await shot('autohide-out');
  // Things that keep it: a menu, a hold (focus), the button down.
  for (const [what, on, off] of [
    ['a sidebar menu', () => sb.call('sidebar.popup', { open: true }), () => sb.call('sidebar.popup', { open: false })],
    ['the sidebar\'s focus', () => sb.call('sidebar.autoHideHold', { on: true }), () => sb.call('sidebar.autoHideHold', { on: false })],
    ['the button held down', () => ah({ pressed: true }), () => ah({ pressed: false })],
  ]) {
    await ah({ pointer: [1, 300] });
    await until(async () => (await ah()).shown && !(await ah()).sliding, 2000);
    await on();
    await ah({ pointer: [700, 300] });
    await sleep(1000);
    check((await ah()).shown, `it stays while ${what} keeps it`);
    await off();
    check(await until(async () => !(await ah()).shown, 2000), `and goes once ${what} lets go`);
  }
  // Ctrl/Cmd+L brings it.
  await sb.call('commands.run', { id: 'location.focus' });
  check(await until(async () => (await ah()).shown, 1500), 'Ctrl/Cmd+L brings it (the address field)');
  await sb.call('sidebar.autoHideHold', { on: false });
  await sb.js('document.activeElement?.blur()');
  await until(async () => !(await ah()).shown, 4000);
  // The settings: reveal "relaxed" (600 ms), a wide edge, hide after 1 s.
  await setPref('appearance.autoHideReveal', 'relaxed');
  await setPref('appearance.autoHideEdge', 8);
  await setPref('appearance.autoHideLinger', '1000');
  st = await ah();
  check(st.revealMs === 600 && st.edge === 8 && st.lingerMs === 1000, 'the settings reach the window', JSON.stringify({ r: st.revealMs, e: st.edge, l: st.lingerMs }));
  await ah({ pointer: [6, 300] });
  await sleep(350);
  check(!(await ah()).shown, '"Relaxed": not yet after 350 ms (6 px in: inside the wide edge)');
  check(await until(async () => (await ah()).shown, 1500), '"Relaxed": it comes after about 600 ms');
  await ah({ pointer: [700, 300] });
  await sleep(700);
  check((await ah()).shown, 'hide after 1 s: still there after 700 ms');
  check(await until(async () => !(await ah()).shown, 2000), 'hide after 1 s: then it goes');
  // The shortcut's command turns it off.
  await sb.call('commands.run', { id: 'sidebar.autoHide' });
  check(await until(async () => !(await ah()).on && (await ah()).width === before.width, 3000), 'the shortcut (sidebar.autoHide) turns it off: the panel is back',
    JSON.stringify(await ah()));
  check(await until(() => sb.js(`!document.documentElement.hasAttribute('data-autohide')`), 2000), 'the sidebar knows (no data-autohide)');
  await ah({ pointer: null });
  await setPref('appearance.autoHideReveal', 'quick');
  await setPref('appearance.autoHideEdge', 4);
  await setPref('appearance.autoHideLinger', '300');

  // The session is saved as the window closes.
  info('closing the window');
  if (settings) settings.ws.close();
  await Promise.race([sb.call('commands.run', { id: 'window.close' }).catch(() => {}), sleep(3000)]);
} else {
  // ---------------------------------------------------------------- after the restart
  await sleep(1500);
  const tabs = await stateTabs();
  const live = tabs.find((t) => t.url.includes('/live'));
  const g = tabs.find((t) => t.url.endsWith('/p/g')); // The test server has another port now.
  const f = tabs.find((t) => t.url.endsWith('/p/f'));
  check(live?.pinned === true && live?.title === 'My live tab' && live?.renamed === true, 'the pinned named tab is back with its name',
    JSON.stringify({ title: live?.title, pinned: live?.pinned }));
  check(g?.title === 'Name G', 'a named tab is back with its name', g?.title);
  check(f?.keepAwake === true, 'the kept-awake tab is back with it', JSON.stringify(f));
  // TAB-018 is still on: the place tab is shortened after the restart too.
  const place = tabs.find((t) => t.url.includes('/place'));
  check(place?.title === 'Unayzah Weather Forecast', 'shortened titles after the restart', place?.title);
  // TAB-001: closing every tab keeps the window.
  for (const t of await stateTabs()) await sb.call('tabs.close', { id: t.id });
  await sleep(1500);
  let left = await stateTabs();
  check(left.length === 1 && left[0].url.startsWith('veyra://newtab') && !left[0].pinned, 'closing every tab leaves a new tab page; the window stays',
    left.map((t) => t.url).join(' '));
  await sb.call('commands.run', { id: 'tab.close' });
  await sleep(1000);
  left = await stateTabs();
  check(left.length === 1 && left[0].url.startsWith('veyra://newtab'), 'Ctrl/Cmd+W on the only new tab page does nothing');
  await shot('last-tab-ntp');
}

sb.ws.close();
server.close();
process.exit(failed ? 1 : 0);
