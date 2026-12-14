// macOS Chrome-style tabs in their own windows (ADR-0002 "macOS", app/core/tab_browser.h), for
// tests/window/mac_chrome_tabs_e2e_mac.sh:   node mac_chrome_tabs_cdp.mjs <port> <extension id> [memory]
// Over the test-only CDP port (TST-003) and window.macTabWindowsTest / window.macInputTest (test builds only:
// NSEvents posted to Veyra's own queue, never to the desktop). Checks:
//   style       the active tab is Chrome style in its own window: a child window of the browser window, exactly
//               over the tab area, no shadow, rounded where it reaches the window's corners, not in the Window menu;
//   input       a click into the page and typing land there; the browser window keeps its active look while the tab
//               window has the keys; a click on the sidebar's address field takes the keys, the page keeps its text;
//               a mouse move over the page while the sidebar has the keys is a hover; a click back gives the page
//               the keys again;
//   permissions Veyra's policy answers first (DL-010: a page's second automatic download asks in Veyra's notice, no
//               Chrome bubble), anything else gets Chrome's permission bubble (a notification request: a window of
//               the tab's window);
//   print       window.print() opens Chrome's print preview (chrome://print);
//   pdf         a PDF opens in Chrome's PDF viewer (its extension frame);
//   extension   an unpacked MV3 extension is registered and its action popup runs (chrome.runtime);
//   tabs        switching through and closing many tabs: one shown tab window, the active one, on top; closed tabs'
//               windows go; closing the window while tabs still load leaves no window behind (the shell script
//               checks the process ends).
// With "memory": opens 10 tabs and prints "MEMORY <MB>" (the RSS sum of Veyra's processes, read by the script).
// Prints "PASS|FAIL <what>" and "INFO <what>" lines; exits 1 on any failure.
import { createServer } from 'node:http';

const [port, extensionId, mode] = process.argv.slice(2);
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
let failed = 0;
const check = (ok, what, detail = '') => {
  console.log(`${ok ? 'PASS' : 'FAIL'}  ${what}${detail ? ` (${detail})` : ''}`);
  if (!ok) failed++;
  return ok;
};
const info = (what) => console.log(`INFO  ${what}`);

// A minimal valid one-page PDF (offsets computed).
function pdfBytes() {
  const objs = [
    '<< /Type /Catalog /Pages 2 0 R >>',
    '<< /Type /Pages /Kids [3 0 R] /Count 1 >>',
    '<< /Type /Page /Parent 2 0 R /MediaBox [0 0 300 200] /Contents 4 0 R /Resources << /Font << /F1 5 0 R >> >> >>',
    null,
    '<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>',
  ];
  const stream = 'BT /F1 24 Tf 40 100 Td (Veyra PDF) Tj ET';
  objs[3] = `<< /Length ${stream.length} >>\nstream\n${stream}\nendstream`;
  let out = '%PDF-1.4\n';
  const offsets = [];
  objs.forEach((o, i) => {
    offsets.push(out.length);
    out += `${i + 1} 0 obj\n${o}\nendobj\n`;
  });
  const xref = out.length;
  out += `xref\n0 ${objs.length + 1}\n0000000000 65535 f \n`;
  for (const o of offsets) out += `${String(o).padStart(10, '0')} 00000 n \n`;
  out += `trailer\n<< /Size ${objs.length + 1} /Root 1 0 R >>\nstartxref\n${xref}\n%%EOF\n`;
  return Buffer.from(out, 'latin1');
}

const server = createServer((req, res) => {
  const url = req.url ?? '/';
  if (url.startsWith('/doc.pdf')) {
    res.writeHead(200, { 'content-type': 'application/pdf' });
    return res.end(pdfBytes());
  }
  if (url.startsWith('/dl/')) {
    res.writeHead(200, { 'content-type': 'text/plain', 'content-disposition': 'attachment; filename="probe.txt"' });
    return res.end('probe');
  }
  if (url.startsWith('/slow')) {
    // A page that keeps loading (the window closes while it does).
    res.writeHead(200, { 'content-type': 'text/html' });
    res.write('<!doctype html><title>Slow</title><body>slow');
    setTimeout(() => res.end(), 20000);
    return;
  }
  res.writeHead(200, { 'content-type': 'text/html; charset=utf-8' });
  if (url.startsWith('/multi')) {
    // Two automatic downloads: the second one asks (DL-010, Veyra's notice).
    return res.end(`<!doctype html><title>Multi</title><body>multi<script>
      for (const [i, d] of [[1, 0], [2, 400]]) setTimeout(() => { const a = document.createElement('a');
        a.href = '/dl/' + i; a.download = 'probe.txt'; document.body.append(a); a.click(); }, 300 + d);
    </script></body>`);
  }
  const p = url.replace(/[^a-z0-9]/g, '') || 'input';
  res.end(`<!doctype html><title>Page ${p}</title>
    <style>body{margin:0;font:16px sans-serif} #q{position:absolute;left:40px;top:40px;width:400px;height:40px;font-size:20px}</style>
    <body><input id="q"><div style="position:absolute;left:40px;top:120px">${p}</div><script>
      window.moves = 0; addEventListener('mousemove', () => window.moves++);
    </script></body>`);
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
  const js = async (expression, gesture = false) => {
    const r = await send('Runtime.evaluate', { expression, awaitPromise: true, returnByValue: true, userGesture: gesture });
    if (r.exceptionDetails) throw new Error(JSON.stringify(r.exceptionDetails).slice(0, 300));
    return r.result.value;
  };
  const call = (cmd, args = {}) =>
    js(`new Promise((res) => window.cefQuery({ request: JSON.stringify({ v: 1, cmd: ${JSON.stringify(cmd)}, args: ${JSON.stringify(args)} }),
      persistent: false, onSuccess: (r) => { try { res(JSON.parse(r)); } catch { res(r); } }, onFailure: (c, m) => res(c + ' ' + m) }))`);
  return { ws, send, js, call, close: () => ws.close() };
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

const tw = () => sb.call('window.macTabWindowsTest');
const stateTabs = async () => (await sb.call('window.stateTest'))?.state?.tabs ?? [];
const pageTarget = async (prefix) => (await targets()).find((x) => x.type === 'page' && x.url.startsWith(prefix));
const activeId = async () => (await sb.call('window.stateTest'))?.state?.activeId;
async function openTab(url) {
  await sb.call('tabs.new', { url });
  let id = null;
  await until(async () => {
    const a = await activeId();
    return (await stateTabs()).some((t) => t.id === a && t.url === url) && (id = a);
  }, 10000);
  return id;
}
const visibleTabWindows = (s) => (s?.tabWindows ?? []).filter((w) => w.visible && w.overArea);
// Shown windows that are neither the browser window nor attached to it (none expected but bubbles of a tab window).
const strays = (s) => (s?.others ?? []).filter((o) => o.parent !== 'tab-window');
// Key and hover checks need Veyra to be the active app; macOS may refuse that while someone uses the Mac (then the
// posted keys still reach the window, but no window is key): those checks are skipped as INFO.
let appActive = false;
const checkActive = (ok, what, detail = '') => (appActive ? check(ok, what, detail) : info(`skipped (Veyra not the active app): ${what} ${detail}`));

// Memory: 10 tabs, then the RSS sum of Veyra's processes (the script passes the browser's pid tree through ps).
if (mode === 'memory') {
  for (let i = 0; i < 10; i++) await openTab(`${origin}/m${i}`);
  await sleep(4000);
  console.log(`TABS ${(await stateTabs()).length}`);
  console.log('MEMORY_READY');
  await sleep(6000);  // The script reads the memory now.
  process.exit(0);
}

if (mode === 'probe') {
  const u = `${origin}/input`;
  await openTab(u);
  await sleep(1500);
  const pg = await connect(await pageTarget(u));
  const brief = (x) => JSON.stringify({ active: x.activeView, tw: (x.tabWindows ?? []).map((w) => [w.view, w.visible, w.children.length]), others: (x.others ?? []).map((o) => [o.cls, o.view, o.width, o.height, o.x, o.parent]), own: x.ownTabWindows });
  const first = await activeId();
  console.log('first', first, brief(await tw()));
  const second = await openTab(`${origin}/t1`);
  console.log('second', second, brief(await tw()));
  await sb.call('tabs.activate', { id: first });
  await sleep(800);
  console.log('activated first', JSON.stringify((await stateTabs()).map((t) => [t.id, t.active])), brief(await tw()));
  await openTab(`${origin}/multi`);
  let n = null;
  await until(async () => (n = await sb.call('window.noticeTest'))?.id === 'downloads.multiple', 10000);
  console.log('notice', n?.id, JSON.stringify((await tw()).tabWindows));
  await sb.call('window.noticeTest', { click: 0 });
  let last0 = '';
  for (let i = 0; i < 30; i++) {
    const b = brief(await tw());
    if (b !== last0) console.log('after block', i * 100, b);
    last0 = b;
    await sleep(100);
  }
  await sb.call('tabs.activate', { id: first });
  for (let i = 0; i < 40; i++) {
    const b = brief(await tw());
    if (b !== last0) console.log('after switch', i * 100, b);
    last0 = b;
    await sleep(100);
  }
  console.log('before', brief(await tw()));
  pg.send('Runtime.evaluate', { expression: 'Notification.requestPermission()', userGesture: true }).catch(() => {});
  let last = '';
  for (let i = 0; i < 40; i++) {
    const b = brief(await tw());
    if (b !== last) console.log(i * 100, b);
    last = b;
    await sleep(100);
  }
  process.exit(0);
}
// 1. Style and window.
const pageUrl = `${origin}/input`;
const pageId = await openTab(pageUrl);
for (const t of await stateTabs()) if (t.url.startsWith('veyra://newtab')) await sb.call('tabs.close', { id: t.id });
await until(async () => (await tw())?.activeVisible === true, 8000);
let s = await tw();
info(`tab windows ${JSON.stringify(s).slice(0, 600)}`);
check(s.ownWindows === true && s.activeStyle === 'chrome', 'the tab is Chrome style in its own window', `${s.activeStyle} own=${s.ownWindows}`);
const shown = visibleTabWindows(s);
check(shown.length === 1, 'one tab window shown, exactly over the tab area', String(shown.length));
check(shown.length === 1 && !shown[0].shadow && !shown[0].inWindowMenu, 'no shadow, not in the Window menu', JSON.stringify(shown[0] ?? {}));
check(shown.length === 1 && shown[0].cornerRadius > 0, 'rounded where it meets the window corners', String(shown[0]?.cornerRadius));
check(s.activeOnTop === true, 'the active tab is on top');

// 2. Input.
const act = await sb.call('window.macInputTest', { activate: true });
info(`activate ${JSON.stringify(act)}`);
appActive = await until(async () => (await tw())?.appActive === true, 5000);
if (!appActive) info('macOS did not make Veyra the active app');
const page = await connect(await pageTarget(pageUrl));
await sb.call('window.macInputTest', { click: [240, 60], inPage: true });
await until(() => page.js("document.activeElement?.id === 'q'"), 3000);
await sb.call('window.macInputTest', { keys: 'hello' });
check(await until(async () => (await page.js("document.getElementById('q').value")) === 'hello', 4000), 'click and typing reach the page',
  await page.js("document.getElementById('q').value"));
s = await tw();
checkActive(visibleTabWindows(s)[0]?.key === true, 'the tab window has the keys', JSON.stringify(visibleTabWindows(s)[0] ?? {}));
checkActive(s.windowActive === true && s.keyLook === true, 'the browser window keeps its active look', `active=${s.windowActive} keyLook=${s.keyLook}`);

const address = await sb.js(`(() => { const e = document.querySelector('input[aria-label="Address and search bar"],input[placeholder="Search or enter address"]');
  if (!e) return null; const r = e.getBoundingClientRect(); return [r.left + r.width / 2, r.top + r.height / 2]; })()`);
if (check(!!address, 'sidebar address field found')) {
  await sb.call('window.macInputTest', { click: address });
  await until(() => sb.js("document.activeElement?.matches('input[aria-label=\"Address and search bar\"],input[placeholder=\"Search or enter address\"]')"), 3000);
  await sb.call('window.macInputTest', { keys: 'abc' });
  await sleep(400);
  const addr = await sb.js("document.activeElement?.value ?? ''");
  check(/abc/.test(addr), 'a click on the sidebar takes the keys', addr);
  check((await page.js("document.getElementById('q').value")) === 'hello', 'the page keeps its text', await page.js("document.getElementById('q').value"));
  s = await tw();
  checkActive(s.key === true && s.windowActive === true, 'the browser window is key again', `key=${s.key}`);
  // Hover while the sidebar has the keys.
  const before = await page.js('window.moves');
  for (const [x, y] of [[300, 300], [320, 310], [340, 320]]) {
    await sb.call('window.macInputTest', { move: [x, y], inPage: true });
    await sleep(80);
  }
  await until(async () => (await page.js('window.moves')) > before, 2000);
  const moves = (await page.js('window.moves')) - before;
  checkActive(moves > 0, 'hover over the page while the sidebar has the keys', `${moves} moves`);
  await sb.call('window.macInputTest', { keys: '\x1b' });
}
await sb.call('window.macInputTest', { click: [400, 60], inPage: true });
await sleep(300);
await sb.call('window.macInputTest', { keys: 'x' });
check(await until(async () => (await page.js("document.getElementById('q').value")) === 'hellox', 4000), 'a click back gives the page the keys',
  await page.js("document.getElementById('q').value"));

// 3. Permissions: Veyra's policy first, then Chrome's bubble.
{
  const url = `${origin}/multi`;
  await openTab(url);
  let n = null;
  const asked = await until(async () => (n = await sb.call('window.noticeTest'))?.id === 'downloads.multiple', 10000);
  s = await tw();
  // A permission bubble is 320 x ~180; Chrome's 64 x 64 "download started" animation may show for a moment.
  const bubbles = (visibleTabWindows(s)[0]?.children ?? []).filter((c) => c.visible && c.width >= 200);
  check(asked && bubbles.length === 0, "Veyra's policy answers first (DL-010 notice, no Chrome bubble)", `${n?.id} bubbles=${JSON.stringify(bubbles)}`);
  if (asked) await sb.call('window.noticeTest', { click: 0 });
  await sleep(500);
}
{
  // A background tab asks (the first page, behind the download page): its window must stay hidden.
  page.send('Runtime.evaluate', { expression: 'Notification.requestPermission()', userGesture: true }).catch(() => {});
  await sleep(2000);
  s = await tw();
  check(strays(s).length === 0 && visibleTabWindows(s).length === 1 && visibleTabWindows(s)[0].view === s.activeView &&
    (await activeId()) !== pageId, 'a background tab asking for a permission stays hidden',
    JSON.stringify({ strays: strays(s), shown: visibleTabWindows(s).map((w) => w.view), active: s.activeView }));
  // Chosen, it shows with Chrome's bubble.
  await sb.call('tabs.activate', { id: pageId });
  await until(async () => (await activeId()) === pageId && (await tw())?.activeVisible === true, 4000);
  let kids = [];
  const shownBubble = await until(async () => {
    s = await tw();
    kids = (visibleTabWindows(s)[0]?.children ?? []).filter((c) => c.visible);
    return kids.length > 0;
  }, 8000);
  check(shownBubble, "Chrome's permission bubble shows over the page", JSON.stringify(kids));
  check(strays(s).length === 0, 'the tab window stays attached to the browser window', JSON.stringify(strays(s)));
  if (!shownBubble) {
    info(`other windows ${JSON.stringify(s.others)}`);
    info(`permission ${await page.js('Notification.permission').catch((e) => String(e))}`);
  }
  await page.send('Page.reload', {});
  await sleep(1500);
}

// 4. Print preview.
{
  const p = await connect(await pageTarget(pageUrl));
  p.send('Runtime.evaluate', { expression: 'window.print()', userGesture: true }).catch(() => {});
  check(await until(async () => !!(await pageTarget('chrome://print')), 10000), "Chrome's print preview opens (chrome://print)");
  await sb.call('window.macInputTest', { keys: '\x1b' });
  await until(async () => !(await pageTarget('chrome://print')), 5000);
  p.close();
}

// 5. PDF viewer.
{
  await openTab(`${origin}/doc.pdf`);
  check(await until(async () => (await targets()).some((t) => t.url.startsWith('chrome-extension://mhjfbmdgcfjbbpaeojofohoefgiehjai/')), 10000),
    "a PDF opens in Chrome's PDF viewer");
}

// 6. Extension (loaded unpacked by the script) and its popup.
{
  await sb.call('extensions.refresh');
  let opened = null;
  await until(async () => {
    opened = await sb.call('extensions.open', { id: extensionId });
    return !(typeof opened === 'string' && /^40[49]/.test(opened));
  }, 12000);
  check(!(typeof opened === 'string' && /^40/.test(opened)), 'the unpacked extension is registered', JSON.stringify(opened));
  let popup = null;
  await until(async () => !!(popup = await pageTarget(`chrome-extension://${extensionId}/popup.html`)), 8000);
  if (check(!!popup, 'its action popup opens')) {
    const pp = await connect(popup);
    const id = await pp.js('chrome.runtime.id').catch((e) => String(e));
    check(id === extensionId, 'the popup runs the extension (chrome.runtime)', id);
    pp.close();
    await sb.call('window.macInputTest', { keys: '\x1b' });
  }
}

// 7. Many tabs: switching and closing.
{
  const ids = [];
  for (let i = 0; i < 6; i++) ids.push(await openTab(`${origin}/t${i}`));
  let ok = true;
  let detail = '';
  for (const id of [...ids].reverse()) {
    await sb.call('tabs.activate', { id });
    const settled = await until(async () => {
      s = await tw();
      return (await activeId()) === id && s.activeVisible && s.activeOnTop && visibleTabWindows(s).length === 1 &&
        visibleTabWindows(s)[0].view === s.activeView;
    }, 4000);
    if (!settled) {
      ok = false;
      detail = `tab ${id}: ${JSON.stringify(visibleTabWindows(s).length)} shown, active ${s.activeVisible}/${s.activeOnTop}`;
    }
  }
  s = await tw();
  if (strays(s).length) detail += ` strays ${JSON.stringify(strays(s))}`;
  check(ok && strays(s).length === 0, 'switching tabs shows exactly the active tab window', detail);
  const before = (await tw()).ownTabWindows;
  for (const id of ids) sb.call('tabs.close', { id }).catch(() => {});
  const gone = await until(async () => (await tw()).ownTabWindows <= before - ids.length, 8000);
  s = await tw();
  check(gone, "closed tabs' windows go", `${before} -> ${s.ownTabWindows}`);
  check(visibleTabWindows(s).length === 1 && s.activeVisible, 'one tab window shown after closing', String(visibleTabWindows(s).length));
}

// 8. Close the window while tabs load (the script checks Veyra then quits by itself, no crash).
for (let i = 0; i < 4; i++) sb.call('tabs.new', { url: `${origin}/slow?${i}` }).catch(() => {});
await sleep(600);
info('closing the window while tabs load');
sb.call('app.quit').catch(() => {});
await sleep(500);
server.close();
console.log(failed ? `RESULT FAIL (${failed})` : 'RESULT PASS');
process.exit(failed ? 1 : 0);
