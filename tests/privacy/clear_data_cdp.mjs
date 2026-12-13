// One phase of tests/privacy/clear_data_e2e.ps1 (PRIV-022, HIS-003): drives Veyra's first tab over the test-only
// CDP port (TST-003): CDP mouse events into the page, never desktop input.
//   node clear_data_cdp.mjs <cdpPort> <fixturePort> <phase> <realSites, comma separated or "-">
// Phases:
//   browse   load the loopback fixture on two sites (sets a cookie) and the real sites
//   clear    the cookie survived the restart; Settings > Privacy > "Clear data…" (cookies + cache): the dialog
//            tells about the next start, clearing works, the cookie is gone
//   verify   after the restart that removed the host lists: loopback pages load, the cookie is still gone
//   history  veyra://history "Delete browsing history…" (Last hour): the dialog tells about the next start
//   store    site storage on both loopback sites (localStorage, IndexedDB, Cache Storage, a service worker), a
//            setting of Veyra's own downloads page (localStorage of veyra://downloads), a bookmark and a password
// Since the PRIV-022 follow-up ("Cookies" also clears site storage) the clear phase also keeps a page of one site
// open in a second tab (an IndexedDB connection) during the clear; right after it the storage of both sites is
// gone (live), and the open page lives on and reads empty storage. verify also checks that after the restart site
// storage is still gone and Veyra's setting, the bookmark, the password and the history (not selected) stay.
// Prints "PASS|FAIL|INFO <what>" lines; exits 1 on any failure.
import { createServer } from 'node:http';

const [cdpPort, fixturePort, phase, realArg] = process.argv.slice(2);
const realSites = realArg && realArg !== '-' ? realArg.split(',').filter(Boolean) : [];
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
let failed = 0;
const check = (ok, what, detail = '') => {
  console.log(`${ok ? 'PASS' : 'FAIL'}  ${phase}: ${what}${!ok && detail ? ` (${detail})` : ''}`);
  if (!ok) failed++;
  return ok;
};
const info = (what) => console.log(`INFO  ${phase}: ${what}`);

// ------------------------------------------------------------------ loopback fixture (two sites)

const SITE = `http://127.0.0.1:${fixturePort}`;
const OTHER = `http://localhost:${fixturePort}`;
// Writes every kind of site storage, then titles the page "stored" (or "store failed: ...").
const STORE_JS = `(async () => {
  try {
    localStorage.setItem('veyrast', 'v1');
    const db = await new Promise((res, rej) => {
      const r = indexedDB.open('veyrast', 1);
      r.onupgradeneeded = () => r.result.createObjectStore('s');
      r.onsuccess = () => res(r.result);
      r.onerror = () => rej(r.error);
    });
    await new Promise((res, rej) => {
      const t = db.transaction('s', 'readwrite');
      t.objectStore('s').put('v1', 'k');
      t.oncomplete = res;
      t.onerror = () => rej(t.error);
    });
    db.close();
    await (await caches.open('veyrast')).put('/cached', new Response('v1'));
    await navigator.serviceWorker.register('/sw.js');
    await navigator.serviceWorker.ready;
    document.title = 'stored';
  } catch (e) {
    document.title = 'store failed: ' + e;
  }
})();`;
// window.check(): what the site still has: {ls, idb, cache, sw}.
const CHECK_JS = `window.check = async () => ({
  ls: localStorage.getItem('veyrast'),
  idb: (await indexedDB.databases()).some((d) => d.name === 'veyrast'),
  cache: (await caches.keys()).includes('veyrast'),
  sw: (await navigator.serviceWorker.getRegistrations()).length,
});
document.title = 'checked';`;
// A page open during the clear: holds an IndexedDB connection and notes when Chromium closes it.
const OPEN_JS = `window.dbClosed = false;
const r = indexedDB.open('veyrast');
r.onsuccess = () => { window.db = r.result; r.result.onclose = () => { window.dbClosed = true; }; document.title = 'open'; };`;
const server = createServer((req, res) => {
  const url = new URL(req.url, SITE);
  const html = { 'content-type': 'text/html; charset=utf-8', 'cache-control': 'max-age=3600' };
  if (url.pathname === '/set.html') {
    res.writeHead(200, { ...html, 'set-cookie': 'cleartest=1; Path=/; Max-Age=86400' });
    res.end('<!doctype html><title>set</title><img src="/pic.svg">');
  } else if (url.pathname === '/read.html') {
    res.writeHead(200, { 'content-type': 'text/html; charset=utf-8', 'cache-control': 'no-store' });
    res.end('<!doctype html><title>read</title><script>document.title = "read " + (document.cookie || "none");</script>');
  } else if (url.pathname === '/storage.html') {
    res.writeHead(200, { 'content-type': 'text/html; charset=utf-8', 'cache-control': 'no-store' });
    res.end(`<!doctype html><title>storing</title><script>${STORE_JS}</script>`);
  } else if (url.pathname === '/check.html' || url.pathname === '/open.html') {
    res.writeHead(200, { 'content-type': 'text/html; charset=utf-8', 'cache-control': 'no-store' });
    res.end(`<!doctype html><title>checking</title><script>${CHECK_JS}${url.pathname === '/open.html' ? OPEN_JS : ''}</script>`);
  } else if (url.pathname === '/sw.js') {
    res.writeHead(200, { 'content-type': 'text/javascript', 'cache-control': 'no-store' });
    res.end("self.addEventListener('fetch', () => {});");
  } else if (url.pathname === '/pic.svg') {
    res.writeHead(200, { 'content-type': 'image/svg+xml', 'cache-control': 'max-age=3600' });
    res.end('<svg xmlns="http://www.w3.org/2000/svg" width="4" height="4"/>');
  } else {
    res.writeHead(404).end();
  }
});
await new Promise((r) => server.listen(Number(fixturePort), '127.0.0.1', r));
const server6 = createServer((req, res) => server.emit('request', req, res));
await new Promise((r) => server6.once('error', () => r()).listen(Number(fixturePort), '::1', r));

// ------------------------------------------------------------------ CDP

const targets = async () => {
  try {
    return await (await fetch(`http://127.0.0.1:${cdpPort}/json/list`)).json();
  } catch {
    return [];
  }
};
// The tab to drive: the first tab, opened on about:blank (--veyra-start-url). Veyra's own pages (its UI, the
// windowless wheel overlay) are not tabs; the clear phase's second tab starts on the fixture (/keep.html; Veyra's
// error page, veyra://error/, until this script serves the fixture).
const isTab = (x) =>
  x.type === 'page' && !x.url.startsWith('veyra://ui') && !x.url.startsWith('veyra://wheel') && !x.url.startsWith('devtools:');
let target = null;
for (let waited = 0; waited < 60000 && !target; waited += 300) {
  target = (await targets()).find((x) => isTab(x) && x.url === 'about:blank');
  if (!target) await sleep(300);
}
if (!target) {
  console.log(`FAIL  ${phase}: no tab to drive`);
  process.exit(1);
}
// A CDP session on one target: {send, js, close}.
const attach = async (wsUrl) => {
  const ws = new WebSocket(wsUrl);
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
      const timer = setTimeout(() => pending.delete(id) && rej(new Error(`${method} timed out`)), 30000);
      pending.set(id, { res: (v) => (clearTimeout(timer), res(v)), rej: (e) => (clearTimeout(timer), rej(e)) });
      ws.send(JSON.stringify({ id, method, params }));
    });
  const js = async (expression) => {
    const r = await send('Runtime.evaluate', { expression, awaitPromise: true, returnByValue: true });
    if (r.exceptionDetails) throw new Error(JSON.stringify(r.exceptionDetails).slice(0, 300));
    return r.result.value;
  };
  return { send, js, close: () => ws.close() };
};
const main = await attach(target.webSocketDebuggerUrl);
const { send, js } = main;
const until = async (fn, wait = 15000) => {
  for (let waited = 0; waited < wait; waited += 250) {
    try {
      if (await fn()) return true;
    } catch {
      /* Navigating. */
    }
    await sleep(250);
  }
  return false;
};
const navigate = async (url, title, wait = 15000) => {
  await send('Page.navigate', { url });
  await sleep(300);
  return until(
    async () => (await js('document.readyState')) === 'complete' && (!title || (await js('document.title')).startsWith(title)),
    wait,
  );
};
// Clicks the first element matching |selector| whose text starts with |text| (CDP mouse events into the page).
const click = async (selector, text = '') => {
  const box = await js(`(() => {
    const e = [...document.querySelectorAll(${JSON.stringify(selector)})]
      .find((x) => x.textContent.trim().startsWith(${JSON.stringify(text)}) && x.getClientRects().length);
    if (!e) return null;
    e.scrollIntoView({ block: 'center' });
    const b = e.getBoundingClientRect();
    return { x: b.x + b.width / 2, y: b.y + b.height / 2 };
  })()`);
  if (!box) return false;
  for (const type of ['mouseMoved', 'mousePressed', 'mouseReleased']) {
    await send('Input.dispatchMouseEvent', { type, x: box.x, y: box.y, button: 'left', clickCount: 1 });
  }
  return true;
};
const readCookie = async () => {
  if (!(await navigate(`${SITE}/read.html`, 'read '))) return null;
  return (await js('document.title')).slice('read '.length);
};
const dialogHint = () => js(`document.querySelector('dialog[open] .hint')?.textContent.replace(/\\s+/g, ' ').trim() ?? ''`);
const NEXT_START = /hidden lists of visited sites are removed .*the next time Veyra starts/;
const SITE_DATA = /"Cookies" also clears site data .*the next time Veyra starts/;
// Bridge commands from a veyra:// page (its own allow-list applies).
const bridge = (cmd, args = {}) =>
  js(`new Promise((res) => window.cefQuery({ request: JSON.stringify({ v: 1, cmd: ${JSON.stringify(cmd)}, args: ${JSON.stringify(args)} }),
    persistent: false, onSuccess: (r) => res(JSON.parse(r)), onFailure: (c, m) => res({ error: c, message: m }) }))`);
const openUi = async (url) => (await navigate(url, '', 20000)) && (await until(() => js("typeof window.cefQuery === 'function'"), 10000));
// What a loopback site still stores (check.html): {ls, idb, cache, sw}, or null.
const siteCheck = async (origin) => ((await navigate(`${origin}/check.html`, 'checked')) ? js('window.check()') : null);
const gone = (c) => !!c && c.ls === null && !c.idb && !c.cache && c.sw === 0;
// What must survive a cookies clear (fixed names: the fixture port changes every run).
const KEEP_KEY = 'veyra-clearst-keep';
const BOOKMARK = 'https://bookmark.example/clearst';
const LOGIN = { url: 'https://login.example/', username: 'clearst-user', password: 'clearst-Pw-12345' };

await send('Page.enable');

if (phase === 'browse') {
  check(await navigate(`${SITE}/set.html`, 'set'), 'loopback page loads (sets a cookie)');
  check(await navigate(`${OTHER}/set.html`, 'set'), 'second loopback site loads');
  check((await readCookie()) === 'cleartest=1', 'the cookie is set');
  for (const url of realSites) {
    const ok = await navigate(url, '', 30000);
    check(ok, `real site loads: ${url}`);
    await sleep(2500); // Reporting / NEL headers, HTTP/3 discovery.
    if (ok) await navigate(url, '', 30000); // A second load (alt-svc learned on the first).
  }
  await sleep(3000);
} else if (phase === 'store') {
  for (const origin of [SITE, OTHER]) {
    const ok = await navigate(`${origin}/storage.html`, 'stored', 20000);
    check(ok, `${origin} stores localStorage, IndexedDB, Cache Storage and a service worker`, ok ? '' : await js('document.title').catch(() => ''));
    const c = await siteCheck(origin);
    check(!!c && c.ls === 'v1' && c.idb && c.cache && c.sw === 1, `${origin} reads all four back`, JSON.stringify(c));
  }
  check(await openUi('veyra://downloads/'), 'downloads page opens');
  await js(`localStorage.setItem('${KEEP_KEY}', 'keep')`);
  check((await js(`localStorage.getItem('${KEEP_KEY}')`)) === 'keep', "a setting in Veyra's own page storage (veyra://downloads)");
  check(await openUi('veyra://bookmarks/'), 'bookmarks page opens');
  const b = await bridge('bookmarks.add', { title: 'clearst', url: BOOKMARK });
  check(!b.error, 'a bookmark is added', JSON.stringify(b));
  check(await openUi('veyra://settings/'), 'settings page opens');
  let p = { error: 503 };
  for (let waited = 0; waited < 20000 && p.error === 503; waited += 500) {
    p = await bridge('passwords.add', LOGIN);
    if (p.error === 503) await sleep(500);
  }
  check(!p.error, 'a password is saved', JSON.stringify(p));
  await sleep(1500);
} else if (phase === 'clear') {
  check((await readCookie()) === 'cleartest=1', 'the cookie survived the restart (control)');
  // A page of SITE stays open in the second tab during the clear, with an IndexedDB connection.
  // The second tab (--veyra-start-urls=<SITE>/keep.html, an error page until this script serves the fixture).
  let keepTarget = null;
  for (let waited = 0; waited < 15000 && !keepTarget; waited += 300) {
    keepTarget = (await targets()).find((x) => isTab(x) && x.id !== target.id);
    if (!keepTarget) await sleep(300);
  }
  let keep = null;
  if (!keepTarget) info(`tabs: ${(await targets()).map((x) => `${x.type} ${x.url}`).join(', ')}`);
  if (check(!!keepTarget, 'a second tab for a page left open during the clear')) {
    keep = await attach(keepTarget.webSocketDebuggerUrl);
    await keep.send('Page.navigate', { url: `${SITE}/open.html` });
    check(await until(async () => (await keep.js('document.title')) === 'open', 15000), 'the open page holds an IndexedDB connection');
    check((await keep.js("localStorage.getItem('veyrast')")) === 'v1', 'the open page reads its localStorage before the clear');
  }
  check(await navigate('veyra://settings/', '', 20000), 'settings page opens');
  await until(() => js(`!!document.querySelector('nav')`), 10000);
  check(await click('nav a, nav button', 'Privacy'), 'Privacy section entry found');
  check(await until(() => click('button', 'Clear data'), 10000), '"Clear data…" button found');
  check(await until(() => js(`!!document.querySelector('dialog[open]')`), 10000), 'the Clear browsing data dialog opens');
  const hint = await dialogHint();
  check(NEXT_START.test(hint), 'the dialog says part of the clean-up runs at the next start', hint);
  check(SITE_DATA.test(hint), 'the dialog says "Cookies" also clears site data', hint);
  check(await click('dialog[open] button.danger', 'Clear'), 'Clear pressed');
  check(await until(() => js(`!document.querySelector('dialog[open]')`), 10000), 'the dialog closes');
  const toast = await until(() => js(`document.body.innerText.includes('Cookies, site data and cache cleared')`), 40000);
  check(toast, 'the page reports "Cookies, site data and cache cleared"');
  check((await readCookie()) === 'none', 'the cookie is gone');
  // Live: both sites' storage is gone now, the open one's (open tab) and the other's (found on disk).
  for (const origin of [SITE, OTHER]) {
    const c = await siteCheck(origin);
    check(gone(c), `${origin}: localStorage, IndexedDB, Cache Storage and service worker gone at once`, JSON.stringify(c));
  }
  if (keep) {
    const state = await keep
      .js("({ title: document.title, ls: localStorage.getItem('veyrast'), closed: window.dbClosed })")
      .catch((e) => ({ error: String(e) }));
    check(state.title === 'open', 'the page open during the clear did not crash and still runs', JSON.stringify(state));
    check(state.ls === null, 'the open page now reads its localStorage as empty', JSON.stringify(state));
    check(state.closed === true, 'the open page got the IndexedDB "close" event', JSON.stringify(state));
    keep.close();
  }
} else if (phase === 'verify') {
  check((await readCookie()) === 'none', 'the cleared cookie stays gone after the restart');
  check(await navigate(`${SITE}/set.html?again=1`, 'set'), 'loopback page loads after the restart');
  check(await navigate(`${OTHER}/read.html`, 'read'), 'second loopback site loads after the restart');
  check((await readCookie()) === 'cleartest=1', 'cookies work after the clean-up (set again by the page)');
  check(await navigate('veyra://settings/', '', 20000), 'settings page still opens');
  for (const origin of [SITE, OTHER]) {
    const c = await siteCheck(origin);
    check(gone(c), `${origin}: site storage still gone after the restart`, JSON.stringify(c));
  }
  check(await openUi('veyra://downloads/'), 'downloads page opens');
  check((await js(`localStorage.getItem('${KEEP_KEY}')`)) === 'keep', "Veyra's own page storage stays (veyra://downloads)");
  check(await openUi('veyra://bookmarks/'), 'bookmarks page opens');
  const b = await bridge('bookmarks.search', { query: 'clearst' });
  check(JSON.stringify(b).includes('bookmark.example'), 'the bookmark stays', JSON.stringify(b).slice(0, 200));
  check(await openUi('veyra://settings/'), 'settings page opens');
  let p = { error: 503 };
  for (let waited = 0; waited < 20000 && p.error === 503; waited += 500) {
    p = await bridge('passwords.list');
    if (p.error === 503) await sleep(500);
  }
  check(JSON.stringify(p).includes(LOGIN.username), 'the saved password stays', JSON.stringify(p).slice(0, 200));
  check(await openUi('veyra://history/'), 'history page opens');
  const h = await bridge('history.search', { query: '127.0.0.1' });
  check(Array.isArray(h.items) && h.items.length > 0, 'the history stays (not selected)', JSON.stringify(h).slice(0, 200));
} else if (phase === 'history') {
  check(await navigate('veyra://history/', '', 20000), 'history page opens');
  check(await until(() => click('button', 'Delete browsing history'), 10000), '"Delete browsing history…" button found');
  check(await until(() => js(`!!document.querySelector('dialog[open]')`), 10000), 'the time range dialog opens');
  const hint = await dialogHint();
  check(NEXT_START.test(hint) && /whatever the range/.test(hint), 'the dialog says the hidden lists go in full at the next start', hint);
  check(await click('dialog[open] button.danger', 'Delete'), 'Delete pressed (Last hour)');
  check(await until(() => js(`!document.querySelector('dialog[open]')`), 10000), 'the dialog closes');
  await sleep(1500);
} else {
  check(false, `unknown phase ${phase}`);
}

main.close();
server.close();
server6.close();
process.exit(failed ? 1 : 0);
