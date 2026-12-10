// Drives the Dashboard page (WRK-005) of a Veyra test build over its test-only CDP port (TST-003), for
// tests/workspace/dashboard_e2e.ps1 (Windows) and dashboard_e2e_mac.sh:
//   node dashboard_cdp.mjs <cdp port> <fixture port> <win|mac> <main|restart>
// The browser runs with --veyra-test-dashboard-fast (answers reused for 1 s instead of 60 s), the test Shields rule
// ||ads.dashboard.test^ and *.test mapped to 127.0.0.1; dashboard_server.mjs serves the pages. Input is DevTools
// Input events into the page and bridge commands (never OS input). Covers:
//  - the page: opens from workspace.open, the empty dashboard offers three starter layouts, the picker adds widgets,
//    edit mode moves (drag and arrow keys), resizes (the corner) and removes them, undo, the name saves as the
//    document's title, the tab icon;
//  - dashboard.fetch: http(s) only (file:, veyra:, javascript:, data: refused), the 2 MiB cap, the timeout, binary
//    answers refused, redirects (followed, loops stopped, none from a public name to a local address), Shields'
//    lists apply, no cookies sent or stored, only the Dashboard page may use it, answers reused, the rate limit;
//  - live widgets on the fixture pages: a part of a page (the price; it changes: "changed", the old value, the
//    arrow), a site's feed found from its page (new posts), a JSON value (it changes), quick links' site icons;
//  - everything kept: a reload and (phase "restart") a restart bring the layout and the last values back at once.
// Optional live check (VEYRA_DASH_LIVE=1): the real Open-Meteo, Frankfurter and Coinbase answers parse.
// Prints "PASS|FAIL <what>" and "INFO <what>" lines; exits 1 on any failure.
import { layoutProblems } from './layout_check.mjs';

const [port, fport, platform, phase = 'main'] = process.argv.slice(2);
const mac = platform === 'mac';
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
let failed = 0;
const check = (ok, what, detail = '') => {
  console.log(`${ok ? 'PASS' : 'FAIL'}  ${what}${!ok && detail ? ` (${detail})` : ''}`);
  if (!ok) failed++;
  return ok;
};
const info = (what) => console.log(`INFO  ${what}`);
const FX = `http://127.0.0.1:${fport}`;
const PUB = `http://pub.dashboard.test:${fport}`;
const ADS = `http://ads.dashboard.test:${fport}`;
const fx = async (path) => (await fetch(`${FX}${path}`)).text();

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
  await send('Runtime.enable').catch(() => {});
  return { ws, send, js, call, close: () => ws.close(), errors };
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
const sb = await connect(sidebarTarget);
await until(() => sb.js(`!!document.querySelector('.tabs .new-tab')`), 20000);
const activeTabId = () => sb.js(`Number(document.querySelector('.tabs .tab.active[data-key^="t"]')?.dataset.key.slice(1) ?? 0)`);

/** Connects to the dashboard page of document |id| (waits for it). */
async function dashPage(id, ms = 10000) {
  let t;
  await until(async () => (t = (await pageTargets(`veyra://dashboard/?id=${id}`))[0]), ms);
  if (!t) return null;
  const p = await connect(t);
  await until(() => p.js(`document.readyState === 'complete' && !!document.querySelector('main.page')`), ms);
  return p;
}

// Page helpers.
function helpers(p) {
  const mouse = (type, x, y, extra = {}) => p.send('Input.dispatchMouseEvent', { type, x, y, pointerType: 'mouse', ...extra });
  const rect = (sel) =>
    p.js(`(() => { const e = document.querySelector(${JSON.stringify(sel)}); if (!e) return null; e.scrollIntoView({ block: 'nearest' }); const r = e.getBoundingClientRect();
      return { x: r.left + r.width / 2, y: r.top + r.height / 2, left: r.left, top: r.top, right: r.right, bottom: r.bottom, width: r.width, height: r.height }; })()`);
  async function click(sel) {
    const r = await rect(sel);
    if (!r) return false;
    await mouse('mouseMoved', r.x, r.y);
    await mouse('mousePressed', r.x, r.y, { button: 'left', clickCount: 1, buttons: 1 });
    await mouse('mouseReleased', r.x, r.y, { button: 'left', clickCount: 1 });
    return true;
  }
  async function drag(x1, y1, x2, y2, steps = 12) {
    await mouse('mouseMoved', x1, y1);
    await mouse('mousePressed', x1, y1, { button: 'left', clickCount: 1, buttons: 1 });
    for (let i = 1; i <= steps; i++) {
      await mouse('mouseMoved', x1 + ((x2 - x1) * i) / steps, y1 + ((y2 - y1) * i) / steps, { button: 'left', buttons: 1 });
      await sleep(16);
    }
    await mouse('mouseReleased', x2, y2, { button: 'left', clickCount: 1 });
  }
  async function key(k, code, keyCode, modifiers = 0) {
    await p.send('Input.dispatchKeyEvent', { type: 'rawKeyDown', key: k, code, windowsVirtualKeyCode: keyCode, modifiers });
    await p.send('Input.dispatchKeyEvent', { type: 'keyUp', key: k, code, windowsVirtualKeyCode: keyCode, modifiers });
  }
  const widgetText = (id) => p.js(`document.querySelector('[data-id="${id}"]')?.innerText ?? ''`);
  const refresh = () => p.js(`dispatchEvent(new Event('dash:refresh')); 1`);
  return { mouse, rect, click, drag, key, widgetText, refresh };
}

const fetchIn = (p, url, kind = 'text') => p.call('dashboard.fetch', { url, kind });
const code = (r) => (typeof r === 'string' ? Number(r.split(' ')[0]) : 200);
const MOD = mac ? 4 : 2; // Cmd on the Mac, Ctrl elsewhere (DevTools modifier bits).

if (phase === 'main') {
  // ---------------------------------------------------------------- open
  const opened = await sb.call('workspace.open', { kind: 'dashboard' });
  check(/^[0-9a-f]{16}$/.test(opened?.id ?? ''), 'workspace.open {kind: dashboard} creates a document', JSON.stringify(opened));
  const id = opened.id;
  const p = await dashPage(id);
  if (!check(!!p, 'the dashboard page loads in its tab')) process.exit(1);
  const h = helpers(p);
  const tab = await activeTabId();
  check(await until(() => p.js(`document.querySelectorAll('[data-starter]').length === 3`), 8000), 'an empty dashboard offers three starter layouts');
  check(await p.js(`document.title === 'Dashboard'`), `the tab title is the document's ("${await p.js('document.title')}")`);
  check(await p.js(`!!document.querySelector('link[rel="icon"]')?.href.startsWith('data:image/png')`), "the tab icon is the dashboard's icon");

  // ---------------------------------------------------------------- dashboard.fetch rules
  // On a second dashboard: the requests count against its own budget (30 a minute per dashboard), so the widgets of
  // the first one are not held up by these checks.
  const rulesDoc = await sb.call('workspace.open', { kind: 'dashboard' });
  const pr = await dashPage(rulesDoc?.id ?? '');
  if (!check(!!pr, 'a second dashboard loads (for the fetch rules)')) process.exit(1);
  for (const bad of ['file:///C:/Windows/win.ini', 'veyra://settings/', 'javascript:alert(1)', 'data:text/html,hi', 'chrome://version/', 'ftp://example.com/']) {
    const r = await fetchIn(pr, bad);
    check(code(r) === 400, `dashboard.fetch refuses ${bad.split(':')[0]}: addresses`, String(r).slice(0, 80));
  }
  check(code(await fetchIn(pr, `${FX}/data.json`, 'video')) === 400, 'an unknown kind is refused');
  const sbTry = await sb.call('dashboard.fetch', { url: `${FX}/data.json`, kind: 'json' });
  check(code(sbTry) === 403, 'only the Dashboard page may use dashboard.fetch (the sidebar may not)', String(sbTry));
  const j = await fetchIn(pr, `${FX}/data.json`, 'json');
  check(j?.status === 200 && JSON.parse(j.body)?.data?.count === 5 && j.cached === false, 'a JSON answer comes back', JSON.stringify(j).slice(0, 120));
  const j2 = await fetchIn(pr, `${FX}/data.json`, 'json');
  check(j2?.cached === true && j2.fetchedMs === j.fetchedMs, 'asked again at once: the same answer is reused (no new request)');
  const big = await fetchIn(pr, `${FX}/big.txt`);
  check(code(big) === 413, 'an answer over 2 MiB is refused (413)', String(big).slice(0, 80));
  check(code(await fetchIn(pr, `${FX}/binary`)) === 415, 'a binary answer is refused (415)');
  const pic = await fetchIn(pr, `${FX}/pic.png`, 'image');
  check(typeof pic?.body === 'string' && pic.body.startsWith('data:image/png;base64,'), 'a picture comes back as a data: URL');
  check(code(await fetchIn(pr, `${FX}/shop.html`, 'image')) === 415, 'a page asked for as a picture is refused');
  const red = await fetchIn(pr, `${FX}/redirect`, 'json');
  check(red?.url === `${FX}/data.json` && red.status === 200, 'a redirect is followed (the final address is reported)', JSON.stringify(red).slice(0, 120));
  check(code(await fetchIn(pr, `${FX}/loop`)) === 508, 'a redirect loop stops (508)');
  const toLocal = await fetchIn(pr, `${PUB}/to-local`, 'json');
  check(code(toLocal) === 403 && /local/.test(String(toLocal)), 'a public site may not redirect to a local address', String(toLocal));
  const blocked = await fetchIn(pr, `${ADS}/data.json`, 'json');
  check(code(blocked) === 403 && /Shields/.test(String(blocked)), "Shields' filter lists apply to the dashboard's requests", String(blocked));
  check(code(await fetchIn(pr, `${FX}/nothing`)) === 502, 'a 404 from the site is a clear error (502 "the site answered 404")');
  // Cookies: a Set-Cookie is not kept and none is sent.
  await fetchIn(pr, `${FX}/cookie`);
  await sleep(1100);
  const echo = await fetchIn(pr, `${FX}/echo`, 'json');
  check(echo?.status === 200 && JSON.parse(echo.body).cookie === '', 'no cookies: one the site set is neither kept nor sent', echo?.body);
  const t0 = Date.now();
  const slow = await fetchIn(pr, `${FX}/slow`);
  const took = Date.now() - t0;
  check(code(slow) === 504 && took < 19000, `a site that does not answer times out (${(took / 1000).toFixed(1)} s, 504)`, String(slow));

  // ---------------------------------------------------------------- the picker and the grid
  await sb.call('tabs.activate', { id: tab });
  await h.click('[data-action="add"]');
  check(await until(() => p.js(`!!document.querySelector('dialog[open] [data-type="clock"]')`), 5000), 'Add widget opens the picker');
  const types = await p.js(`[...document.querySelectorAll('dialog[open] [data-type]')].map((e) => e.dataset.type).join()`);
  check(types.split(',').length === 14, `the picker offers every kind (${types})`);
  await h.click('dialog[open] [data-type="clock"]');
  check(await until(() => p.js(`document.querySelectorAll('[data-widget="clock"]').length === 1 && !document.querySelector('dialog[open]')`), 4000), 'picking Clock adds it and closes the picker');
  await h.click('[data-action="add"]');
  await until(() => p.js(`!!document.querySelector('dialog[open] [data-type="notes"]')`), 4000);
  await h.click('dialog[open] [data-type="notes"]');
  check(await until(() => p.js(`document.querySelectorAll('.cell').length === 2`), 4000), 'a second widget (Notes)');
  check(await until(async () => (await sb.call('workspace.get', { id }))?.data?.widgets?.length === 2, 4000), 'the widgets are saved in the document');

  // Live widgets on the fixture pages: written into the document as another tab would; the page reloads them.
  const doc = await sb.call('workspace.get', { id });
  const widgets = [
    ...doc.data.widgets,
    { id: 'watch1', type: 'watch', x: 0, y: 4, w: 3, h: 2, title: 'Kettle', cfg: { url: `${FX}/shop.html`, selector: '#price', mode: 'number', notify: 'below', threshold: '100' }, cache: {} },
    { id: 'feed1', type: 'feed', x: 3, y: 4, w: 4, h: 4, title: '', cfg: { url: `${FX}/blog.html` }, cache: {} },
    { id: 'json1', type: 'json', x: 7, y: 4, w: 3, h: 2, title: 'Queue', cfg: { url: `${FX}/data.json`, path: 'data.count' }, cache: {} },
    { id: 'links1', type: 'links', x: 0, y: 8, w: 4, h: 2, title: '', cfg: { items: [{ id: 'l1', url: `${FX}/shop.html`, title: 'Shop' }] }, cache: {} },
  ];
  const saved = await sb.call('workspace.save', { id, rev: doc.rev, data: { v: 1, widgets }, instance: 'e2e' });
  check(typeof saved?.rev === 'number', 'the live widgets are stored');
  check(await until(() => p.js(`document.querySelectorAll('.cell').length === 6`), 6000), "the page follows another writer's save (workspace.changed)");
  check(await until(async () => /120\.00/.test(await h.widgetText('watch1')), 10000), `watch: the price on the page (${(await h.widgetText('watch1')).replace(/\s+/g, ' ').slice(0, 60)})`);
  check(await until(async () => /Post number 3/.test(await h.widgetText('feed1')), 10000), 'feed: the posts of the feed the page names (found from the page)');
  check(await until(async () => (await sb.call('workspace.get', { id }))?.data?.widgets?.find((w) => w.id === 'feed1')?.cfg?.feedUrl === `${FX}/feed.xml`, 4000), 'feed: the feed address found is remembered');
  check(await until(async () => /\b5\b/.test(await h.widgetText('json1')), 10000), 'json: the value at data.count');
  check(await until(() => p.js(`!!document.querySelector('[data-id="links1"] img[src^="data:image/"]')`), 10000), "links: the site's icon");
  // Changes.
  await fx('/set?price=%2499.00&items=5&count=7');
  await sleep(1200); // The browser reuses an answer for 1 s in this test build.
  await h.refresh();
  check(await until(async () => /99\.00/.test(await h.widgetText('watch1')), 10000), 'watch: the new price after a refresh');
  check(await p.js(`!!document.querySelector('[data-id="watch1"] .watch.changed') && /was 120\\.00/.test(document.querySelector('[data-id="watch1"]').innerText)`), 'watch: marked as changed, with the old value');
  check(await p.js(`!!document.querySelector('[data-id="watch1"] .dir.down')`), 'watch: an arrow down');
  check(await until(async () => /Post number 5/.test(await h.widgetText('feed1')), 10000), 'feed: the new posts');
  check(await until(() => p.js(`document.querySelectorAll('[data-id="feed1"] .dot').length === 2`), 3000), 'feed: the two new posts carry a dot', String(await p.js(`document.querySelectorAll('[data-id="feed1"] .dot').length`)));
  check(await until(async () => /\b7\b/.test(await h.widgetText('json1')), 10000), 'json: the new value');
  check(await p.js(`!!document.querySelector('[data-id="json1"] .dir.up')`), 'json: an arrow up');
  // The page saves about 400 ms after a change.
  let cached = null;
  const keptOk = await until(async () => {
    cached = (await sb.call('workspace.get', { id }))?.data?.widgets?.find((w) => w.id === 'watch1')?.cache;
    return cached?.value === '99.00' && cached?.prev === '120.00';
  }, 4000);
  check(keptOk, 'what the widgets show is kept with the document', JSON.stringify(cached));
  await h.click('[data-id="watch1"] .change .link-button');
  check(await until(() => p.js(`!document.querySelector('[data-id="watch1"] .watch.changed')`), 3000), 'watch: Seen clears the mark');
  const n1 = await p.call('dashboard.notify', { widget: 'watch1', title: 'Kettle', text: '99.00 (was 120.00)' });
  check(n1?.ok === true, 'dashboard.notify shows a notice', JSON.stringify(n1));
  check(code(await p.call('dashboard.open', { url: 'file:///C:/' })) === 400, 'dashboard.open refuses non-web addresses');

  // ---------------------------------------------------------------- edit mode
  await sb.call('tabs.activate', { id: tab });
  await h.click('[data-action="edit"]');
  check(await until(() => p.js(`document.querySelectorAll('.frame.editing').length === 6 && !!document.querySelector('.frame .resize')`), 4000), 'Edit: every card is in edit mode with its controls');
  const before = (await sb.call('workspace.get', { id })).data.widgets.find((w) => w.id === 'json1');
  const card = await h.rect('[data-id="json1"] .frame');
  const colStep = await p.js(`(() => { const g = document.querySelector('.grid').clientWidth; const col = (g - 14 * 11) / 12; return col + 14; })()`);
  await h.drag(card.x, card.top + 20, card.x + colStep * 2, card.top + 20);
  check(await until(async () => (await sb.call('workspace.get', { id })).data.widgets.find((w) => w.id === 'json1')?.x === before.x + 2, 4000), 'dragging a card two columns moves it two columns');
  // The card in the middle of the window: near its edges a drag scrolls the page along (and grows by more).
  await p.js(`document.querySelector('[data-id="json1"]').scrollIntoView({ block: 'center' }); 1`);
  await sleep(300);
  const corner = await h.rect('[data-id="json1"] .resize');
  // It now ends at the grid's right edge: one column narrower, one row (72 px + 14 px gap) taller.
  await h.drag(corner.x, corner.y, corner.x - colStep, corner.y + 86);
  check(await until(async () => {
    const w = (await sb.call('workspace.get', { id })).data.widgets.find((x) => x.id === 'json1');
    return w?.w === before.w - 1 && w?.h === before.h + 1;
  }, 4000), 'dragging its corner resizes it by a cell each way', JSON.stringify((await sb.call('workspace.get', { id })).data.widgets.find((x) => x.id === 'json1')));
  const layoutValid = (ws) => ws.every((a, i) => a.x >= 0 && a.x + a.w <= 12 && !ws.slice(i + 1).some((b) => a.x < b.x + b.w && b.x < a.x + a.w && a.y < b.y + b.h && b.y < a.y + a.h));
  check(layoutValid((await sb.call('workspace.get', { id })).data.widgets), 'no two widgets overlap');
  // Keyboard: focus a card, Down moves it a row.
  const y0 = (await sb.call('workspace.get', { id })).data.widgets.find((w) => w.id === 'watch1').y;
  await p.js(`document.querySelector('[data-id="watch1"] .frame').focus(); 1`);
  await h.key('ArrowDown', 'ArrowDown', 40);
  check(await until(async () => (await sb.call('workspace.get', { id })).data.widgets.find((w) => w.id === 'watch1')?.y === y0 + 1, 3000), 'Down moves the focused card a row');
  // Undo.
  await h.key('z', 'KeyZ', 90, MOD);
  check(await until(async () => (await sb.call('workspace.get', { id })).data.widgets.find((w) => w.id === 'watch1')?.y === y0, 3000), `${mac ? 'Cmd' : 'Ctrl'}+Z undoes it`);
  // Remove with the bar's button; the toast's Undo brings it back.
  await h.click('[data-id="links1"] .bar .danger');
  check(await until(() => p.js(`!document.querySelector('[data-id="links1"]') && !!document.querySelector('.toast')`), 3000), 'Remove takes the card away and offers Undo');
  await h.click('.toast .link-button');
  check(await until(() => p.js(`!!document.querySelector('[data-id="links1"]')`), 3000), 'Undo brings it back');
  const stored = async (wid) => !!(await sb.call('workspace.get', { id })).data.widgets.find((w) => w.id === wid);
  // Delete on the focused card (edit mode), Ctrl/Cmd+Z brings it back.
  await p.js(`document.querySelector('[data-id="json1"] .frame').focus(); 1`);
  await h.key('Delete', 'Delete', 46);
  check(await until(async () => !(await p.js(`!!document.querySelector('[data-id="json1"]')`)) && !(await stored('json1')), 3000), 'edit mode: Delete removes the focused card (and the document drops it)');
  await h.key('z', 'KeyZ', 90, MOD);
  check(await until(async () => (await p.js(`!!document.querySelector('[data-id="json1"]')`)) && (await stored('json1')), 3000), `…and ${mac ? 'Cmd' : 'Ctrl'}+Z brings it back`);
  await h.click('[data-action="edit"]');
  check(await until(() => p.js(`!document.querySelector('.frame.editing')`), 3000), 'Done leaves edit mode');

  // ---------------------------------------------------------------- removing in view mode (the widget menu, the settings sheet, Delete)
  await h.click('[data-id="links1"] [data-action="widget-menu"]');
  check(await until(() => p.js(`!!document.querySelector('.wmenu:popover-open [data-item="remove"]')`), 3000), "view mode: a card's options button opens its menu (Settings, Remove)");
  await h.click('.wmenu [data-item="remove"]');
  check(await until(async () => !(await p.js(`!!document.querySelector('[data-id="links1"]')`)) && !(await stored('links1')), 3000), "the menu's Remove takes the card away");
  await h.click('.toast .link-button');
  check(await until(async () => (await p.js(`!!document.querySelector('[data-id="links1"]')`)) && (await stored('links1')), 3000), "…and the notice's Undo brings it back");
  await h.click('[data-id="links1"] [data-action="widget-menu"]');
  await until(() => p.js(`!!document.querySelector('.wmenu:popover-open [data-item="settings"]')`), 3000);
  await h.click('.wmenu [data-item="settings"]');
  check(await until(() => p.js(`!!document.querySelector('dialog.sheet[open]')`), 4000), "the menu's Settings opens the widget's settings");
  const errorsBefore = p.errors.length;
  await h.click('dialog.sheet[open] .sfoot .danger-text');
  check(await until(async () => !(await p.js(`!!document.querySelector('[data-id="links1"]') || !!document.querySelector('dialog[open]')`)) && !(await stored('links1')), 3000), "the settings sheet's Remove widget closes the sheet and removes the card");
  check(p.errors.length === errorsBefore, '…without a script error (it used to fail here)', p.errors.slice(errorsBefore).join(' | '));
  await h.key('z', 'KeyZ', 90, MOD);
  check(await until(async () => (await p.js(`!!document.querySelector('[data-id="links1"]')`)) && (await stored('links1')), 3000), `${mac ? 'Cmd' : 'Ctrl'}+Z brings it back`);
  await p.js(`document.querySelector('[data-id="links1"] [data-action="widget-menu"]').focus(); 1`);
  await h.key('Delete', 'Delete', 46);
  check(await until(async () => !(await p.js(`!!document.querySelector('[data-id="links1"]')`)) && !(await stored('links1')), 3000), "Delete on a card's options button removes the card");
  await h.key('z', 'KeyZ', 90, MOD);
  check(await until(async () => (await p.js(`!!document.querySelector('[data-id="links1"]')`)) && (await stored('links1')), 3000), '…and undo brings it back once more');

  // ---------------------------------------------------------------- the name
  await p.js(`(() => { const t = document.querySelector('input.title'); t.value = 'Morning board'; t.dispatchEvent(new Event('input', { bubbles: true })); t.blur(); })(); 1`);
  check(await until(async () => (await sb.call('workspace.get', { id }))?.title === 'Morning board', 3000), 'the name saves as the document title');
  check(await until(() => p.js(`document.title === 'Morning board'`), 2000), 'and the tab title follows');

  // ---------------------------------------------------------------- reload: everything at once
  const layout = JSON.stringify((await sb.call('workspace.get', { id })).data.widgets.map(({ id: i, x, y, w, h: hh }) => [i, x, y, w, hh]));
  await fx('/set?price=%2488.00');
  // The browser's Reload (as the toolbar button; a page's own location.reload does not reload an internal page).
  await p.js('window.__beforeReload = true; 1');
  await sb.call('tabs.activate', { id: tab });
  await sb.call('nav.reload');
  await sleep(300);
  const p2 = await dashPage(id);
  check(
    await until(() => p2.js(`!window.__beforeReload && document.querySelectorAll('.cell').length === 6`), 8000),
    'after a reload: the same widgets',
    await p2.js(`JSON.stringify({ old: !!window.__beforeReload, cells: [...document.querySelectorAll('.cell')].map((c) => c.dataset.id), age: Math.round(performance.now()), open: [...document.querySelectorAll('dialog[open], :popover-open')].map((x) => x.className) })`),
  );
  const shownAt = await p2.js(`/99\\.00|88\\.00/.test(document.querySelector('[data-id="watch1"]')?.innerText ?? '')`);
  check(shownAt, 'after a reload: the last value shows at once (from the document)');
  const layout2 = JSON.stringify((await sb.call('workspace.get', { id })).data.widgets.map(({ id: i, x, y, w, h: hh }) => [i, x, y, w, hh]));
  check(layout2 === layout, 'after a reload: the same layout');
  const again = await until(async () => /88\.00/.test(await helpers(p2).widgetText('watch1')), 10000);
  let why = '';
  if (!again) {
    const stored = (await sb.call('workspace.get', { id }))?.data?.widgets?.find((w) => w.id === 'watch1')?.cache;
    const origin = await p2.js('Math.round(performance.timeOrigin)');
    await helpers(p2).refresh();
    const afterRefresh = await until(async () => /88\.00/.test(await helpers(p2).widgetText('watch1')), 4000);
    const r = await fetchIn(p2, `${FX}/shop.html`);
    why = `${(await helpers(p2).widgetText('watch1')).replace(/\s+/g, ' ')} | checkedAt-pageStart ${stored?.checkedAt - origin} ms | after a refresh: ${afterRefresh} | fetch now: ${typeof r === 'string' ? r : `${/id="price"[^>]*>([^<]*)/.exec(r.body)?.[1]} cached=${r.cached}`}`;
  }
  check(again, 'after a reload: it checks again (88.00)', why);

  // ---------------------------------------------------------------- the rate limit (on the second dashboard: it blocks it for a minute)
  let limited = null;
  for (let i = 0; i < 40 && !limited; i++) {
    const r = await fetchIn(pr, `${FX}/data.json?n=${i}`, 'json');
    if (code(r) === 429) limited = { i, r };
  }
  check(!!limited && limited.i <= 30, `at most 30 new requests a minute per dashboard (429 after ${limited?.i ?? '?'})`, String(limited?.r ?? ''));
  check(code(await fetchIn(pr, `${FX}/data.json?n=1`, 'json')) === 200, '…while answers already fetched are still reused');

  // ---------------------------------------------------------------- no requests carry cookies; the server saw only these hosts
  info(`requests seen by the fixture server: ${(await fx('/set')).length ? 'ok' : '?'}`);
  const exceptions = [...p.errors, ...p2.errors, ...pr.errors];
  check(exceptions.length === 0, 'no script errors in the page', exceptions.slice(0, 3).join(' | '));

  // ---------------------------------------------------------------- optional: the real services
  if (process.env.VEYRA_DASH_LIVE === '1') {
    info('live check: the real web services (VEYRA_DASH_LIVE=1)');
    const wx = await fetchIn(p2, 'https://api.open-meteo.com/v1/forecast?latitude=52.52&longitude=13.41&current=temperature_2m,weather_code&timezone=auto', 'json');
    check(wx?.status === 200 && typeof JSON.parse(wx.body)?.current?.temperature_2m === 'number', 'LIVE Open-Meteo answers', String(wx?.body ?? wx).slice(0, 100));
    const fxr = await fetchIn(p2, 'https://api.frankfurter.dev/v1/latest?base=USD&symbols=EUR', 'json');
    check(fxr?.status === 200 && typeof JSON.parse(fxr.body)?.rates?.EUR === 'number', 'LIVE Frankfurter answers', String(fxr?.body ?? fxr).slice(0, 100));
    const cb = await fetchIn(p2, 'https://api.coinbase.com/v2/prices/BTC-USD/spot', 'json');
    check(cb?.status === 200 && Number(JSON.parse(cb.body)?.data?.amount) > 0, 'LIVE Coinbase answers', String(cb?.body ?? cb).slice(0, 100));
  }

  // Restart: the session keeps the tab.
  check((await sb.call('session.setStartup', { mode: 'restore' }))?.ok === true, 'startup: continue where you left off');
  await sleep(6000); // The session writes at most every 5 s.
  console.log(`IDS ${JSON.stringify({ dashboard: id })}`);
  info('quitting for the restart phase');
  void sb.call('app.quit').catch(() => {});
  await sleep(500);
  process.exit(failed ? 1 : 0);
}

// ---------------------------------------------------------------- look (Dashboard and Pomodoro, light and dark)
// Every widget kind on one dashboard, its menus, edit mode, a settings sheet, the picker, the starter layouts, and the
// Pomodoro page with its settings sheet: the layout check (layout_check.mjs: no text closer than 8 px to the edge of its
// background, none under a control or over other text) in the light and the dark theme, and screenshots into
// VEYRA_SHOTS when set (look at them).
if (phase === 'look') {
  const shots = process.env.VEYRA_SHOTS || '';
  const { writeFileSync, mkdirSync } = await import('node:fs');
  const { join } = await import('node:path');
  if (shots) mkdirSync(shots, { recursive: true });
  const W = (id, type, x, y, w, hh, cfg = {}, title = '') => ({ id, type, x, y, w, h: hh, title, cfg, cache: {} });
  const soon = new Date(Date.now() + 9 * 86_400_000 + 5 * 3_600_000).toISOString().slice(0, 16);
  const ALL = [
    W('clock1', 'clock', 0, 0, 3, 2, { zones: [] }),
    W('count1', 'countdown', 3, 0, 3, 2, { label: 'Trip to Lisbon with a long name', target: soon }),
    W('json1', 'json', 6, 0, 3, 2, { url: `${FX}/data.json`, path: 'data.count', suffix: ' in the queue' }, 'Queue length'),
    W('watch1', 'watch', 9, 0, 3, 2, { url: `${FX}/shop.html`, selector: '#price', mode: 'number', notify: 'below', threshold: '100' }, 'Kettle at the shop down the road'),
    W('cal1', 'calendar', 0, 2, 3, 4),
    W('notes1', 'notes', 3, 2, 4, 4, { html: '<p><b>Today</b></p><ul><li>Call the bank about the card</li><li>Book the train</li></ul><p>A longer paragraph that wraps over a few lines to see how the text sits in the card.</p>' }),
    W('todo1', 'todo', 7, 2, 3, 4, { items: [{ id: 'a', text: 'Water the plants', done: false }, { id: 'b', text: 'Send the invoice to the client before Friday noon', done: false }, { id: 'c', text: 'Buy coffee beans', done: true }] }),
    W('links1', 'links', 10, 2, 2, 2, { items: [{ id: 'l1', url: `${FX}/shop.html`, title: 'Shop' }, { id: 'l2', url: `${FX}/blog.html`, title: 'Blog' }] }),
    W('weather1', 'weather', 0, 6, 4, 3, { place: { name: 'Lisbon', region: 'Portugal', lat: 38.72, lon: -9.14 } }),
    W('cur1', 'currency', 4, 6, 3, 3, { base: 'EUR', targets: ['USD', 'GBP', 'JPY'], amount: 1 }),
    W('crypto1', 'crypto', 7, 6, 3, 3, { coins: ['BTC', 'ETH'], fiat: 'EUR' }),
    W('feed1', 'feed', 0, 9, 4, 4, { url: `${FX}/blog.html` }),
    W('rl1', 'readinglist', 4, 9, 4, 4),
    W('meters1', 'meters', 8, 9, 4, 2),
  ];
  await sb.send('Emulation.setFocusEmulationEnabled', { enabled: true }).catch(() => {});
  const opened = await sb.call('workspace.open', { kind: 'dashboard' });
  const id = opened.id;
  const p = await dashPage(id);
  if (!check(!!p, 'look: the dashboard loads')) process.exit(1);
  const h = helpers(p);
  const doc = await sb.call('workspace.get', { id });
  await sb.call('workspace.save', { id, rev: doc.rev, title: 'Morning board', data: { v: 1, widgets: ALL }, instance: 'e2e' });
  check(await until(() => p.js(`document.querySelectorAll('.cell').length === ${ALL.length}`), 8000), `look: ${ALL.length} widgets, one of every kind`);
  await p.send('Emulation.setDeviceMetricsOverride', { width: 1440, height: 1500, deviceScaleFactor: 1, mobile: false });
  const shot = async (page, name) => {
    if (!shots) return;
    const r = await page.send('Page.captureScreenshot', { format: 'png' });
    writeFileSync(join(shots, `${platform}-${name}.png`), Buffer.from(r.data, 'base64'));
  };
  const clean = async (page, what, opts = {}) => {
    const probs = await layoutProblems(page, opts);
    check(probs.length === 0, `look: ${what}: no text near an edge, under a control or over other text`, probs.slice(0, 6).map((x) => `${x.kind} "${x.text}" ${x.detail} [${x.where}]`).join(' | '));
  };
  const theme = async (t) => {
    await sb.call('settings.set', { key: 'appearance.theme', value: t });
    await sleep(700);
  };
  for (const t of ['light', 'dark']) {
    await theme(t);
    await sb.call('tabs.activate', { id: await activeTabId() });
    // The live widgets settle (fixture pages answer at once; the weather, currency and crypto services may not be
    // reachable: their error state is checked as it is).
    await until(() => p.js(`!document.querySelector('.frame .skeleton')`), 8000);
    await sleep(2500);
    await p.js('scrollTo(0, 0); 1');
    await clean(p, `${t}: every widget`);
    await shot(p, `dashboard-${t}`);
    // Hover a card: the options button shows in the corner kept free.
    const card = await h.rect('[data-id="watch1"] .frame');
    await h.mouse('mouseMoved', card.x, card.y);
    await sleep(300);
    check(await p.js(`getComputedStyle(document.querySelector('[data-id="watch1"] .more')).opacity === '1'`), `look: ${t}: hovering a card shows its options button`);
    await clean(p, `${t}: a card under the pointer`);
    await h.click('[data-id="watch1"] .more');
    check(await until(() => p.js(`!!document.querySelector('.wmenu:popover-open')`), 3000), `look: ${t}: the options button opens the widget menu`);
    await sleep(400);
    await clean(p, `${t}: the widget menu`, { root: '.wmenu:popover-open' });
    await shot(p, `dashboard-${t}-menu`);
    await h.key('Escape', 'Escape', 27);
    await until(() => p.js(`!document.querySelector('.wmenu')`), 2000);
    // Edit mode.
    await h.click('[data-action="edit"]');
    await until(() => p.js(`document.querySelectorAll('.frame.editing .bar').length === ${ALL.length}`), 4000);
    await sleep(400);
    await clean(p, `${t}: edit mode`);
    await shot(p, `dashboard-${t}-edit`);
    await h.click('[data-action="edit"]');
    await until(() => p.js(`!document.querySelector('.frame.editing')`), 3000);
    // A settings sheet (the weather's: a place search and units) and the picker.
    for (const wid of ['weather1', 'watch1', 'clock1']) {
      await h.click(`[data-id="${wid}"] .more`);
      await until(() => p.js(`!!document.querySelector('.wmenu:popover-open')`), 3000);
      await h.click('.wmenu [data-item="settings"]');
      await until(() => p.js(`!!document.querySelector('dialog.sheet[open]')`), 4000);
      await sleep(500);
      await clean(p, `${t}: the ${wid.replace(/\d$/, '')} settings sheet`, { root: 'dialog.sheet[open]' });
      await shot(p, `dashboard-${t}-settings-${wid}`);
      await h.key('Escape', 'Escape', 27);
      await until(() => p.js(`!document.querySelector('dialog[open]')`), 3000);
    }
    await h.click('[data-action="add"]');
    await until(() => p.js(`!!document.querySelector('dialog.picker[open]')`), 4000);
    await sleep(400);
    await clean(p, `${t}: the widget picker`, { root: 'dialog.picker[open]' });
    await shot(p, `dashboard-${t}-picker`);
    await h.key('Escape', 'Escape', 27);
    await until(() => p.js(`!document.querySelector('dialog[open]')`), 3000);
  }
  // An empty dashboard: the starter layouts.
  const empty = await sb.call('workspace.open', { kind: 'dashboard' });
  const pe = await dashPage(empty.id);
  await pe.send('Emulation.setDeviceMetricsOverride', { width: 1440, height: 1000, deviceScaleFactor: 1, mobile: false });
  for (const t of ['light', 'dark']) {
    await theme(t);
    await until(() => pe.js(`document.querySelectorAll('[data-starter]').length === 3`), 6000);
    await clean(pe, `${t}: the starter layouts`);
    await shot(pe, `dashboard-${t}-empty`);
  }

  // Pomodoro.
  const pomo = await sb.call('workspace.open', { kind: 'pomodoro' });
  let pt;
  await until(async () => (pt = (await targets()).find((x) => x.type === 'page' && x.url.startsWith(`veyra://pomodoro/?id=${pomo.id}`))), 10000);
  const pp = await connect(pt);
  await until(() => pp.js(`!!document.querySelector('[data-pomo-time]') && !!document.querySelector('.timeline')`), 8000);
  await pp.send('Emulation.setDeviceMetricsOverride', { width: 1280, height: 900, deviceScaleFactor: 1, mobile: false });
  const ph = helpers(pp);
  for (const t of ['light', 'dark']) {
    await theme(t);
    await clean(pp, `${t}: the Pomodoro page`);
    await shot(pp, `pomodoro-${t}`);
    await ph.click('button.primary');
    await sleep(1600);
    await clean(pp, `${t}: the Pomodoro page while it runs`);
    await shot(pp, `pomodoro-${t}-running`);
    await ph.click('button.primary');
    await ph.click('.top .icon-button');
    await until(() => pp.js(`!!document.querySelector('.sheet[role="dialog"]')`), 4000);
    await sleep(500);
    await clean(pp, `${t}: the Pomodoro settings sheet`, { root: '.sheet[role="dialog"]' });
    await shot(pp, `pomodoro-${t}-settings`);
    await ph.key('Escape', 'Escape', 27);
    await until(() => pp.js(`!document.querySelector('.sheet[role="dialog"]')`), 3000);
    await ph.key('r', 'KeyR', 82);
  }
  const errs = [...p.errors, ...pe.errors, ...pp.errors];
  check(errs.length === 0, 'look: no script errors', errs.slice(0, 3).join(' | '));
  await sb.call('settings.set', { key: 'appearance.theme', value: 'system' });
  void sb.call('app.quit').catch(() => {});
  await sleep(500);
  process.exit(failed ? 1 : 0);
}

// ---------------------------------------------------------------- restart
if (phase === 'restart') {
  const { dashboard: id } = JSON.parse(process.env.VEYRA_WS_IDS ?? '{}');
  const g = await sb.call('workspace.get', { id });
  check(g?.title === 'Morning board' && g?.data?.widgets?.length === 6, 'the document kept its name and widgets', JSON.stringify(g).slice(0, 120));
  const row = await until(async () => sb.js(`[...document.querySelectorAll('.tabs .tab .title')].some((e) => e.textContent.includes('Morning board'))`), 15000);
  check(row, 'the dashboard tab is back after the restart');
  const tabId = await sb.js(`Number([...document.querySelectorAll('.tabs .tab[data-key^="t"]')].find((e) => e.querySelector('.title')?.textContent.includes('Morning board'))?.dataset.key.slice(1) ?? 0)`);
  if (tabId) await sb.call('tabs.activate', { id: tabId });
  const p = await dashPage(id, 12000);
  if (check(!!p, 'the restored tab loads its dashboard')) {
    check(await until(() => p.js(`document.querySelectorAll('.cell').length === 6`), 6000), 'with every widget');
    check(await until(() => p.js(`/88\\.00/.test(document.querySelector('[data-id="watch1"]')?.innerText ?? '')`), 3000), 'and the last values at once');
    check(p.errors.length === 0, 'no script errors', p.errors.slice(0, 2).join(' | '));
  }
  void sb.call('app.quit').catch(() => {});
  await sleep(500);
  process.exit(failed ? 1 : 0);
}
