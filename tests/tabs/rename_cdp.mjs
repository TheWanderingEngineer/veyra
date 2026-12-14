// Renaming a tab (TAB-014) every way a person does it, over the test-only CDP port (TST-003), for
// tests/tabs/rename_e2e.ps1 (Windows) and tests/tabs/rename_e2e_mac.sh:  node rename_cdp.mjs <port> <win|mac>
//   1. double-click the title of a loaded tab that is not the active one;
//   2. the same on a sleeping tab (its browser is created again when it becomes active, as a restored tab's is);
//   3. the tab menu (right-click) > "Rename tab…";
//   4. the command palette: "Rename tab" (tab.rename) on the active tab;
//   then the names survive a reload of the page and a navigation, and the shorter titles (TAB-018) and the hover
//   card leave them alone.
// The bug this catches (0.2.9, macOS): a double-click on another tab's title activates that tab first, and its page
// took the keyboard a moment after the name field opened, so typing went to the page and the field stayed or closed
// unchanged. macOS: the clicks and keys are real NSEvents posted to Veyra's own window (window.macInputTest, test
// builds only), and the native first responder must be the sidebar's view while the field is open. Windows: DevTools
// mouse and key input into the sidebar page (DevTools input does not move the OS focus, so there the check is that
// the field keeps the focus when the page would take it: a blur closes it). Never OS input on the desktop.
// Prints "PASS|FAIL <what>" and "INFO <what>" lines; exits 1 on any failure.
import { createServer } from 'node:http';

const [port, platform] = process.argv.slice(2);
const mac = platform === 'mac';
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
let failed = 0;
const check = (ok, what, detail = '') => {
  console.log(`${ok ? 'PASS' : 'FAIL'}  ${what}${detail ? ` (${detail})` : ''}`);
  if (!ok) failed++;
  return ok;
};

// Long titles (TAB-018 shortens them in the row; a name the user gave must win).
const server = createServer((req, res) => {
  const p = (req.url ?? '/').replace(/[^a-z0-9]/g, '');
  res.writeHead(200, { 'content-type': 'text/html; charset=utf-8' });
  res.end(`<!doctype html><title>Page ${p.toUpperCase()} - a fairly long title that the tab list shortens | Example Site</title>
    <body>${p}<input id="q" autofocus></body>`);
});
await new Promise((r) => server.listen(0, '127.0.0.1', r));
const origin = `http://127.0.0.1:${server.address().port}`;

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
  const js = async (expression) => {
    const r = await send('Runtime.evaluate', { expression, awaitPromise: true, returnByValue: true });
    if (r.exceptionDetails) throw new Error(JSON.stringify(r.exceptionDetails).slice(0, 300));
    return r.result.value;
  };
  const call = (cmd, args = {}) =>
    js(`new Promise((res) => window.cefQuery({ request: JSON.stringify({ v: 1, cmd: ${JSON.stringify(cmd)}, args: ${JSON.stringify(args)} }),
      persistent: false, onSuccess: (r) => { try { res(JSON.parse(r)); } catch { res(r); } }, onFailure: (c, m) => res(c + ' ' + m) }))`);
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
const tabByPage = async (p) => (await stateTabs()).find((t) => t.url === `${origin}/${p}`);
for (const p of ['a', 'b', 'c', 'd']) {
  await sb.call('tabs.new', { url: `${origin}/${p}` });
  await until(async () => (await tabByPage(p))?.pageTitle?.startsWith(`Page ${p.toUpperCase()}`), 10000);
}
for (const t of await stateTabs()) if (t.url.startsWith('veyra://newtab')) await sb.call('tabs.close', { id: t.id });
const ids = {};
for (const p of ['a', 'b', 'c', 'd']) ids[p] = (await tabByPage(p))?.id;
if (!check(Object.values(ids).every(Boolean), 'four pages open', JSON.stringify(ids))) process.exit(1);
check((await tabByPage('a'))?.title.length < (await tabByPage('a'))?.pageTitle.length, 'shorter titles are on (TAB-018)',
  (await tabByPage('a'))?.title);
if (mac) console.log('INFO  activate', JSON.stringify(await sb.call('window.macInputTest', { activate: true })));
await sleep(500);

// The list scrolls smoothly: scrolled at once, and the point is measured once it stays on the row's title.
const rowTitleAt = (id) =>
  sb.js(`(async () => { const e = document.querySelector('[data-key="t${id}"] .title'); if (!e) return null;
    e.scrollIntoView({ block: 'nearest', behavior: 'instant' });
    let last = '';
    for (let i = 0; i < 60; i++) {
      await new Promise((r) => requestAnimationFrame(() => requestAnimationFrame(r)));
      const r = e.getBoundingClientRect(); const p = [r.left + Math.min(24, r.width / 2), r.top + r.height / 2];
      if (JSON.stringify(p) === last && e.contains(document.elementFromPoint(p[0], p[1]))) return p;
      last = JSON.stringify(p);
    }
    return null; })()`);
const field = () =>
  sb.js(`(() => { const f = document.querySelector('[data-act="edit"]'); return f ? { row: f.closest('[data-key]')?.dataset.key ?? 'menu',
    focused: document.activeElement === f, docFocus: document.hasFocus(), value: f.value } : null; })()`);
// A move is a hover (no button held: a button on a move would drag a tab).
const mouse = async (type, at, button = 'left', clickCount = 1) =>
  sb.send('Input.dispatchMouseEvent', { type, x: at[0], y: at[1], button: type === 'mouseMoved' ? 'none' : button,
    clickCount: type === 'mouseMoved' ? 0 : clickCount, buttons: type === 'mousePressed' ? (button === 'left' ? 1 : 2) : 0 });
async function doubleClick(at) {
  if (mac) return sb.call('window.macInputTest', { doubleClick: at });
  await mouse('mouseMoved', at);
  for (const n of [1, 2]) {
    await mouse('mousePressed', at, 'left', n);
    await mouse('mouseReleased', at, 'left', n);
  }
}
/** Types |text| and Enter where the keys go now (macOS: the window's first responder). */
async function type(text) {
  if (mac) return sb.call('window.macInputTest', { keys: `${text}\n` });
  await sb.send('Input.insertText', { text });
  for (const t of ['rawKeyDown', 'char', 'keyUp']) {
    await sb.send('Input.dispatchKeyEvent', { type: t, key: 'Enter', code: 'Enter', windowsVirtualKeyCode: 13, ...(t === 'char' ? { text: '\r' } : {}) });
  }
}
/** macOS: where the keys go (the sidebar's view, not a tab's). */
const nativeFocus = async () => (mac ? (await sb.call('window.macInputTest', {}))?.focus ?? '' : '');
// A tab's page has them: inside the tab container (Alloy tabs) or a tab's own window (Chrome-style tabs, macOS).
const keysInSidebar = (focus) => !mac || (!/VeyraTabContainerView|tab-window/.test(focus) && /BridgedContentView/.test(focus));

/** The field opened for |id|, still has the keys 1.5 s later (when a page that took them would have), then |name|. */
async function renameWith(label, id, name) {
  const opened = await until(async () => (await field())?.row === `t${id}`, 4000);
  if (!check(opened, `${label}: the name field opens in the tab's row`, JSON.stringify(await field()))) return;
  await sleep(1500);
  const f = await field();
  const focus = await nativeFocus();
  check(f?.row === `t${id}` && f.focused && keysInSidebar(focus), `${label}: the field keeps the keys`,
    `${JSON.stringify(f)}${mac ? ` native: ${focus.slice(0, 90)}` : ''}`);
  await type(name);
  check(await until(async () => (await stateTabs()).find((t) => t.id === id)?.title === name, 4000), `${label}: the tab is named "${name}"`,
    JSON.stringify((await stateTabs()).find((t) => t.id === id)?.title));
  check(await until(async () => (await field()) === null, 2000), `${label}: the field closed`);
  const row = await sb.js(`document.querySelector('[data-key="t${id}"] .title')?.textContent.trim()`);
  check(row === name, `${label}: the row shows the name, not a shortened page title`, row);
}

// 1. Double-click a loaded tab that is not the active one.
await doubleClick(await rowTitleAt(ids.a));
await renameWith('double-click, inactive tab', ids.a, 'Name one');

// 2. A sleeping tab: activating it creates its browser again, which used to take the keys.
check((await sb.call('tabs.sleep', { id: ids.b }))?.ok === true, 'tab B sleeps');
await until(async () => (await stateTabs()).find((t) => t.id === ids.b)?.sleeping === true, 5000);
await doubleClick(await rowTitleAt(ids.b));
await renameWith('double-click, sleeping tab', ids.b, 'Name two');
check((await stateTabs()).find((t) => t.id === ids.b)?.sleeping === false, 'tab B woke up (it is the active tab now)');

// 3. The tab menu: right-click, "Rename tab…".
{
  const at = await rowTitleAt(ids.c);
  const layout = () => sb.js(`[...document.querySelectorAll('.tabs [data-key], .tabs > *')].slice(0, 12).map((e) => (e.dataset.key ?? e.className.split(' ')[0]) + '@' + Math.round(e.getBoundingClientRect().top) + '+' + Math.round(e.getBoundingClientRect().height)).join(' ') + ' scroll=' + (document.querySelector('.scroller')?.scrollTop ?? '?')`);
  const before = await layout();
  await sb.js(`window.__ev = []; for (const e of ['contextmenu', 'pointerdown', 'pointerup', 'blur', 'focus']) window.addEventListener(e, (ev) => window.__ev.push(e + ':' + (ev.button ?? '') + ':' + (ev.target?.className?.baseVal ?? ev.target?.className ?? 'win')), true)`);
  await mouse('mouseMoved', at);
  await mouse('mousePressed', at, 'right');
  await mouse('mouseReleased', at, 'right');
  let item = null;
  await until(async () => (item = await sb.js(`(() => { const b = [...document.querySelectorAll('[role="menuitem"]')].find((e) => /^Rename tab/.test(e.textContent.trim()));
    if (!b) return null; const r = b.getBoundingClientRect(); return [r.left + r.width / 2, r.top + r.height / 2]; })()`)), 4000);
  if (check(!!item, 'tab menu: "Rename tab…" is there', item ? '' : JSON.stringify(await sb.js(`({ at: ${JSON.stringify(at)}, items: [...document.querySelectorAll('[role="menuitem"]')].map((e) => e.textContent.trim().slice(0, 24)),
      field: !!document.querySelector('[data-act="edit"]'), active: document.activeElement?.className, events: window.__ev,
      hit: document.elementFromPoint(${at[0]}, ${at[1]})?.className, row: (() => { const r = document.querySelector('[data-key="t${ids.c}"]')?.getBoundingClientRect(); return r && [r.left, r.top, r.width, r.height]; })(),
      inner: [innerWidth, innerHeight, devicePixelRatio, visualViewport?.scale] })`)) + ` before: ${before} after: ${await layout()}`)) {
    if (mac) await sb.call('window.macInputTest', { click: item });
    else {
      await mouse('mousePressed', item);
      await mouse('mouseReleased', item);
    }
    await renameWith('tab menu', ids.c, 'Name three');
  }
}

// 4. The command palette on the active tab (D).
await sb.call('tabs.activate', { id: ids.d });
await sleep(600);
{
  let pal = null;
  await sb.call('palette.open', { mode: 'all' });
  for (let i = 0; i < 50 && !pal; i++) {
    const t = (await targets()).find((x) => x.type === 'page' && x.url.startsWith('veyra://palette'));
    if (t) pal = await connect(t);
    else await sleep(200);
  }
  if (check(!!pal, 'palette: it opens')) {
    await until(() => pal.js(`document.activeElement?.tagName === 'INPUT'`), 5000);
    await pal.send('Input.insertText', { text: 'Rename tab' });
    const first = await until(async () => (await pal.js(`document.getElementById('opt-0')?.dataset.key`)) === 'cmd:tab.rename', 5000);
    check(first, 'palette: "Rename tab" is the first match', await pal.js(`document.getElementById('opt-0')?.textContent.trim()`).catch(() => ''));
    // The palette closes on Enter: its page may never answer the key events, so they are not waited for long.
    for (const t of ['rawKeyDown', 'char', 'keyUp']) {
      const sent = pal.send('Input.dispatchKeyEvent', { type: t, key: 'Enter', code: 'Enter', windowsVirtualKeyCode: 13, ...(t === 'char' ? { text: '\r' } : {}) });
      await Promise.race([sent.catch(() => {}), sleep(1000)]);
    }
    pal.ws.close();
    await renameWith('palette', ids.d, 'Name four');
  }
}

// The names stay: a reload, a navigation in the tab, the hover card.
await sb.call('nav.reload');
await sleep(1500);
const all = await stateTabs();
check(all.find((t) => t.id === ids.d)?.title === 'Name four' && all.find((t) => t.id === ids.d)?.renamed === true, 'a reload keeps the name');
await sb.call('nav.go', { text: `${origin}/e` });
check(await until(async () => (await stateTabs()).find((t) => t.id === ids.d)?.url === `${origin}/e`, 8000), 'the renamed tab navigated');
await sleep(800);
const d = (await stateTabs()).find((t) => t.id === ids.d);
check(d?.title === 'Name four' && d?.pageTitle?.startsWith('Page E'), 'a navigation keeps the name (the page title changes under it)', JSON.stringify({ title: d?.title, page: d?.pageTitle }));
const names = (await stateTabs()).filter((t) => t.renamed).map((t) => t.title).sort();
check(JSON.stringify(names) === JSON.stringify(['Name four', 'Name one', 'Name three', 'Name two']), 'all four names are there', names.join(', '));

sb.ws.close();
server.close();
process.exit(failed ? 1 : 0);
