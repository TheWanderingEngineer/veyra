// Drives Shields v3 over the test-only CDP port (TST-003) for tests/shields/shields_v3_e2e.ps1 / _mac.sh.
//   node shields_v3_cdp.mjs <cdpPort> <fixturePort> <shotsDir|"">
// Serves local fixture pages on 127.0.0.1:<fixturePort> (the browser maps *.test there with --host-resolver-rules)
// and checks, in real tabs, with CDP mouse and key events into the pages only (no desktop input):
//   SEC-023 pop-up guard: a click-anywhere window.open, an invisible full-page link, an invisible ad iframe over the
//     page, a link whose address is swapped on mousedown, a tab-under, several tabs from one click, an about:blank
//     pop-up, an ad iframe nobody clicked and a $popup list rule are blocked; a target=_blank link, middle and
//     Ctrl/Cmd clicks, a sign-in pop-up from the site's own button still open; "Allow on this site" lets them through;
//     the Shields counter and the panel's "Pop-ups blocked" count;
//   SHLD-002 lists added by address: add (title, rule count, its rules block), refresh (conditional request),
//     errors (404, redirect, not a list), remove;
//   SHLD-007 Hide element: the "Hidden · Undo" placeholder appears where the element was, Undo (keyboard) shows it
//     again and removes the rule, and the placeholder goes away by itself.
// Prints "PASS|FAIL <what>" lines and exits 1 on any failure. Needs a global WebSocket (Node 22+, or Node 20 with
// --experimental-websocket).
import { mkdirSync, writeFileSync } from 'node:fs';
import http from 'node:http';

const [cdpPort, fixturePort, shotsDir] = process.argv.slice(2);
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
let failed = 0;
const check = (ok, what, detail = '') => {
  console.log(`${ok ? 'PASS' : 'FAIL'}  ${what}${!ok && detail ? ` (${detail})` : ''}`);
  if (!ok) failed++;
};
const info = (text) => console.log(`INFO  ${text}`);
const MAC = process.platform === 'darwin';

// ---------------------------------------------------------------- fixture server
const at = (host) => `http://${host}:${fixturePort}`;
const SITE = at('video.popup.test');
const AD = at('shop.farsite.test'); // a neutral name: the real lists block ads.* / popad pop-ups
const IDP = at('login.idp.test');
const OTHER = at('news.other.test');
const LISTS = at('lists.shields.test');
const requests = [];
const html = (body, script = '') =>
  `<!doctype html><html lang="en"><head><meta charset="utf-8"><title>v3 fixture</title>
<style>body{font:16px system-ui;margin:0;padding:24px;min-height:1400px} button,a{font-size:18px}</style></head>
<body>${body}<script>${script}</script></body></html>`;
const PAGES = {
  '/plain': html(
    `<p id="text" style="height:200px">Some article text. Clicking anywhere here should not open an ad.</p>
     <p><a id="samelink" href="#sec">Same-page link</a></p><div id="sec" style="height:400px"></div>`,
    `document.addEventListener('click', () => window.open(${JSON.stringify(AD + '/go?p=anywhere')}));`,
  ),
  '/overlay-link': html(
    `<button id="under" onclick="window.underClicked = (window.underClicked || 0) + 1">Play</button>
     <a id="ov" href="${AD}/go?p=ovl" target="_blank" style="position:fixed;inset:0;opacity:0;z-index:99999"></a>`,
  ),
  '/overlay-iframe': html(
    `<button id="under" onclick="window.underClicked = (window.underClicked || 0) + 1">Play</button>
     <iframe id="ovf" src="${AD}/frame" style="position:fixed;inset:0;width:100vw;height:100vh;border:0;opacity:0.01;z-index:99999"></iframe>`,
  ),
  '/swap': html(
    `<a id="dl" href="${SITE}/download" target="_blank">Download the file</a>`,
    `document.getElementById('dl').addEventListener('mousedown', function () { this.href = ${JSON.stringify(AD + '/go?p=swap')}; });`,
  ),
  '/tabunder': html(
    `<a id="nx" href="${OTHER}/next" target="_blank">Next episode</a>`,
    `document.getElementById('nx').addEventListener('click', () => setTimeout(() => { location.href = ${JSON.stringify(AD + '/under')}; }, 150));`,
  ),
  '/repeat': html(
    `<button id="multi">Open</button>`,
    `document.getElementById('multi').addEventListener('click', () => { for (const p of ['a', 'b', 'c']) window.open(${JSON.stringify(IDP)} + '/' + p); });`,
  ),
  '/blank': html(`<button id="bl">Open</button>`, `document.getElementById('bl').addEventListener('click', () => { window.open('about:blank'); });`),
  '/adframe': html(
    `<p id="text" style="height:200px">Article text.</p><iframe id="adf" src="${AD}/autoopen" style="width:300px;height:250px;border:0"></iframe>`,
    `document.getElementById('text').addEventListener('click', () => document.getElementById('adf').contentWindow.postMessage('go', '*'));`,
  ),
  '/legit': html(
    `<p><a id="blank" href="${OTHER}/article" target="_blank">Read the article (new tab)</a></p>
     <p><a id="plainlink" href="${OTHER}/mid">A plain link</a></p>
     <p><button id="signin">Sign in with IdP</button></p>
     <p><a id="listpop" href="${at('x.listpop.test')}/x" target="_blank">Listed pop-up host</a></p>`,
    `document.getElementById('signin').addEventListener('click', () => window.open(${JSON.stringify(IDP + '/oauth?client=1')}, 'signin', 'width=500,height=600'));`,
  ),
  '/hide': html(
    `<p>Before the promo.</p><div id="promo2" class="promo-box" style="width:320px;height:140px;background:#e3e3ea;border-radius:8px;padding:12px">Promo you want gone</div>
     <p id="afterpromo">After the promo.</p><img id="tracked" src="${at('img.userblocked.test')}/pixel.png" alt="">`,
  ),
};
let listBody = '! Title: Veyra test list\n! Expires: 1 day\n||img.userblocked.test^\n';
const server = http.createServer((req, res) => {
  const host = String(req.headers.host || '');
  requests.push({ host, url: req.url, inm: req.headers['if-none-match'] || '' });
  if (req.url === '/favicon.ico') return res.writeHead(404).end();
  if (host.startsWith('lists.')) {
    if (req.url === '/list.txt') {
      if (req.headers['if-none-match'] === '"v1"') return res.writeHead(304).end();
      res.writeHead(200, { 'content-type': 'text/plain', etag: '"v1"' });
      return res.end(listBody);
    }
    if (req.url === '/moved.txt') return res.writeHead(302, { location: `${LISTS}/list.txt` }).end();
    if (req.url === '/page.txt') {
      res.writeHead(200, { 'content-type': 'text/html' });
      return res.end('<html><body>Not a list</body></html>');
    }
    return res.writeHead(404).end('not found');
  }
  if (host.startsWith('img.')) {
    res.writeHead(200, { 'content-type': 'image/png' });
    return res.end(Buffer.from('iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR42mP8z8BQDwAEhQGAhKmMIQAAAABJRU5ErkJggg==', 'base64'));
  }
  if (host.startsWith('shop.') && req.url === '/frame') {
    res.writeHead(200, { 'content-type': 'text/html' });
    return res.end(`<!doctype html><body style="margin:0;height:100vh" onclick="window.open('/go?p=ovf')"></body>`);
  }
  if (host.startsWith('shop.') && req.url === '/autoopen') {
    res.writeHead(200, { 'content-type': 'text/html' });
    return res.end(`<!doctype html><body>ad<script>addEventListener('message', () => window.open('/go?p=frame'));</script></body>`);
  }
  const page = host.startsWith('video.') ? PAGES[req.url.split('?')[0]] : null;
  res.writeHead(200, { 'content-type': 'text/html; charset=utf-8', 'cache-control': 'no-store' });
  res.end(page ?? html(`<h1>${host}${req.url}</h1>`));
});
await new Promise((r) => server.listen(Number(fixturePort), '127.0.0.1', r));

// ---------------------------------------------------------------- CDP
async function list() {
  return (await fetch(`http://127.0.0.1:${cdpPort}/json/list`)).json();
}
async function findTarget(pred, ms = 20000) {
  for (let waited = 0; waited < ms; waited += 250) {
    try {
      const t = (await list()).find(pred);
      if (t) return t;
    } catch {
      /* Not up yet. */
    }
    await sleep(250);
  }
  throw new Error('target not found');
}
async function connect(target) {
  const ws = new WebSocket(target.webSocketDebuggerUrl);
  await new Promise((res, rej) => ((ws.onopen = res), (ws.onerror = rej)));
  let seq = 0;
  const pending = new Map();
  const exceptions = [];
  ws.onmessage = (m) => {
    const msg = JSON.parse(m.data);
    if (msg.id && pending.has(msg.id)) {
      const p = pending.get(msg.id);
      pending.delete(msg.id);
      msg.error ? p.rej(new Error(JSON.stringify(msg.error))) : p.res(msg.result);
    } else if (msg.method === 'Runtime.exceptionThrown') {
      exceptions.push(msg.params.exceptionDetails?.exception?.description ?? msg.params.exceptionDetails?.text);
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
    if (r.exceptionDetails) throw new Error(`evaluate: ${JSON.stringify(r.exceptionDetails).slice(0, 300)}`);
    return r.result.value;
  };
  const q = (cmd, args = {}) =>
    js(`new Promise((res, rej) => window.cefQuery({ request: ${JSON.stringify(JSON.stringify({ v: 1, cmd, args }))},
      onSuccess: (r) => res(r ? JSON.parse(r) : null), onFailure: (c, m) => rej(new Error(c + ' ' + m)) }))`);
  /** A full click (press + release) with |button| and CDP |modifiers| (2 = Ctrl, 4 = Meta). */
  const click = async (x, y, button = 'left', modifiers = 0) => {
    const buttons = { left: 1, middle: 4, right: 2 }[button];
    await send('Input.dispatchMouseEvent', { type: 'mouseMoved', x, y, button: 'none', modifiers });
    await send('Input.dispatchMouseEvent', { type: 'mousePressed', x, y, button, buttons, clickCount: 1, modifiers });
    await sleep(40);
    await send('Input.dispatchMouseEvent', { type: 'mouseReleased', x, y, button, buttons: 0, clickCount: 1, modifiers });
  };
  const key = async (k, code, keyCode, text) => {
    await send('Input.dispatchKeyEvent', { type: text ? 'keyDown' : 'rawKeyDown', key: k, code, windowsVirtualKeyCode: keyCode, text });
    await send('Input.dispatchKeyEvent', { type: 'keyUp', key: k, code, windowsVirtualKeyCode: keyCode });
  };
  await send('Runtime.enable');
  await send('Page.enable');
  return { send, js, q, click, key, exceptions, close: () => ws.close() };
}
const until = async (fn, ms = 5000) => {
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
const shot = async (c, name) => {
  if (!shotsDir) return;
  mkdirSync(shotsDir, { recursive: true });
  const r = await c.send('Page.captureScreenshot', { format: 'png' });
  writeFileSync(`${shotsDir}/${name}.png`, Buffer.from(r.data, 'base64'));
};

const side = await connect(await findTarget((t) => t.url.startsWith('veyra://ui/')));
check(await until(() => side.js('typeof window.cefQuery === "function"'), 15000), 'sidebar bridge is up');
check(await until(async () => (await side.q('shields.getSettings')).lists.length > 0, 60000), 'Shields settings answer');

const pageIds = async () => new Set((await list()).filter((t) => t.type === 'page').map((t) => t.id));
/** Opens |url| in a new (active) tab and connects to it; returns the connection and the tab id. */
async function openTab(url) {
  const before = await pageIds();
  await side.q('tabs.new', { url });
  const t = await findTarget((t) => t.type === 'page' && !before.has(t.id) && t.url.startsWith(url.split('?')[0]));
  const c = await connect(t);
  await until(() => c.js('document.readyState === "complete"'), 15000);
  await sleep(700); // the agent's hello and the first overlay scan
  c.tabId = (await side.q('shields.get')).tabId;
  return c;
}
const center = (c, sel) =>
  c.js(`(() => { const b = document.querySelector(${JSON.stringify(sel)}).getBoundingClientRect();
    return { x: Math.round(b.x + Math.min(b.width / 2, 60)), y: Math.round(b.y + b.height / 2) }; })()`);
/** Clicks |sel| in |c| and returns the page targets that appeared within |wait| ms. */
async function clickAndWatch(c, sel, { button = 'left', modifiers = 0, wait = 1500 } = {}) {
  await side.q('tabs.activate', { id: c.tabId });
  await until(() => c.js('document.hasFocus()'), 2000);
  const before = await pageIds();
  const p = await center(c, sel);
  await c.click(p.x, p.y, button, modifiers);
  await sleep(wait);
  // The Quick Wheel's overlay page (veyra://wheel/, UI-060) loads in the background about 2.5 s after start: not a pop-up.
  return (await list()).filter((t) => t.type === 'page' && !before.has(t.id) && !t.url.startsWith('veyra://wheel'));
}
const decisions = async () => (await side.q('shields.testPopups', { clear: true })).decisions;
const describe = (d) => d.map((x) => `${x.blocked ? 'blocked' : 'allowed'}:${x.reason}:${x.url}`).join(', ');
const saw = (pred) => requests.some(pred);
const adHits = (p) => saw((r) => r.host.startsWith('shop.') && r.url.includes(`p=${p}`));

await decisions();

// ---------------------------------------------------------------- 1. pop-up patterns that are blocked
{
  const c = await openTab(`${SITE}/plain`);
  let opened = await clickAndWatch(c, '#text');
  let d = await decisions();
  check(opened.length === 0 && !adHits('anywhere'), 'click-anywhere window.open on page text is blocked', `${opened.map((t) => t.url)} ${describe(d)}`);
  check(d.some((x) => x.blocked && x.reason === 'plain-click'), 'decision: plain-click', describe(d));
  opened = await clickAndWatch(c, '#samelink');
  d = await decisions();
  check(opened.length === 0, 'click-anywhere handler on a link click is blocked too', describe(d));
  const tab = await side.q('shields.get');
  check(tab.popups >= 2 && tab.blocked >= tab.popups, 'the Shields counter counts blocked pop-ups', JSON.stringify(tab));
  await shot(c, '01-click-anywhere');
}
{
  const c = await openTab(`${SITE}/overlay-link`);
  const defused = await c.js(`getComputedStyle(document.getElementById('ov')).pointerEvents === 'none'`);
  check(defused, 'an invisible full-page link is defused before any click');
  const opened = await clickAndWatch(c, '#under');
  check(opened.length === 0 && !adHits('ovl'), 'clicking it opens nothing', opened.map((t) => t.url).join());
  check((await c.js('window.underClicked')) === 1, 'the click reaches the button under the overlay');
  check((await side.q('shields.get')).popups >= 1, 'the defused overlay counts as a blocked pop-up');
}
{
  const c = await openTab(`${SITE}/overlay-iframe`);
  check(await until(() => c.js(`getComputedStyle(document.getElementById('ovf')).pointerEvents === 'none'`), 3000), 'an invisible ad iframe over the page is defused');
  const opened = await clickAndWatch(c, '#under');
  check(opened.length === 0 && !adHits('ovf'), 'clicking it opens nothing', opened.map((t) => t.url).join());
  check((await c.js('window.underClicked')) === 1, 'the click reaches the page under the iframe');
}
{
  const c = await openTab(`${SITE}/swap`);
  const opened = await clickAndWatch(c, '#dl');
  const d = await decisions();
  check(!adHits('swap'), 'a link swapped to an ad on mousedown does not open the ad', describe(d));
  check(opened.length === 1 && opened[0].url.startsWith(`${SITE}/download`), 'the link the user clicked opens instead', opened.map((t) => t.url).join());
  check(d.some((x) => x.blocked && x.reason === 'link-swap'), 'decision: link-swap', describe(d));
}
{
  const c = await openTab(`${SITE}/tabunder`);
  const opened = await clickAndWatch(c, '#nx', { wait: 2000 });
  check(opened.length === 1 && opened[0].url.startsWith(`${OTHER}/next`), 'the target=_blank link opens', opened.map((t) => t.url).join());
  check(!saw((r) => r.host.startsWith('shop.') && r.url === '/under'), 'the tab-under (opener sent to an ad) is cancelled');
  check((await c.js('location.href')) === `${SITE}/tabunder`, 'the opener stays on its page', await c.js('location.href'));
  await decisions();
}
{
  const c = await openTab(`${SITE}/repeat`);
  const opened = await clickAndWatch(c, '#multi');
  const d = await decisions();
  check(opened.length === 1, 'one click opens at most one tab', `${opened.length}: ${describe(d)}`);
  check(d.filter((x) => x.blocked && x.reason === 'repeat').length === 2, 'decision: repeat (twice)', describe(d));
}
{
  const c = await openTab(`${SITE}/blank`);
  const opened = await clickAndWatch(c, '#bl');
  const d = await decisions();
  check(opened.length === 0, 'an about:blank pop-up is blocked', describe(d));
}
{
  const c = await openTab(`${SITE}/adframe`);
  const opened = await clickAndWatch(c, '#text');
  const d = await decisions();
  check(opened.length === 0 && !adHits('frame'), 'an ad iframe nobody clicked cannot open a tab', describe(d));
}

// ---------------------------------------------------------------- 2. pop-ups that still open
{
  const c = await openTab(`${SITE}/legit`);
  let opened = await clickAndWatch(c, '#blank');
  let d = await decisions();
  check(opened.length === 1 && opened[0].url.startsWith(`${OTHER}/article`), 'a target=_blank link the user clicks opens', describe(d));
  opened = await clickAndWatch(c, '#plainlink', { button: 'middle' });
  d = await decisions();
  check(opened.length === 1 && opened[0].url.startsWith(`${OTHER}/mid`), 'a middle click on a link opens a tab', `${opened.map((t) => t.url)} ${describe(d)}`);
  opened = await clickAndWatch(c, '#plainlink', { modifiers: MAC ? 4 : 2 });
  d = await decisions();
  check(opened.length === 1 && opened[0].url.startsWith(`${OTHER}/mid`), `a ${MAC ? 'Cmd' : 'Ctrl'}+click on a link opens a tab`, `${opened.map((t) => t.url)} ${describe(d)}`);
  opened = await clickAndWatch(c, '#signin');
  d = await decisions();
  check(opened.length === 1 && opened[0].url.startsWith(`${IDP}/oauth`), "a sign-in pop-up from the site's own button opens", describe(d));
  opened = await clickAndWatch(c, '#listpop');
  d = await decisions();
  check(opened.length === 0 && d.some((x) => x.blocked && x.reason === 'list'), 'a $popup list rule blocks even a clicked link', describe(d));
  check(c.exceptions.length === 0, 'no page script errors', c.exceptions.join(' | '));
}

// ---------------------------------------------------------------- 3. "Allow on this site" in the Shields panel
{
  const c = await openTab(`${SITE}/plain`);
  await clickAndWatch(c, '#text');
  await decisions();
  // The panel: Shields button in the sidebar.
  const opened = await side.js(`(() => { const b = document.querySelector('.sh > .icon-button'); if (!b) return false; b.click(); return true; })()`);
  check(opened, 'the Shields button is there');
  check(await until(() => side.js(`!!document.querySelector('.pop .pops')`), 3000), 'the panel shows "Pop-ups blocked: N"');
  const line = await side.js(`document.querySelector('.pop .pops')?.textContent.replace(/\\s+/g, ' ').trim()`);
  check(/Pop-ups blocked: \d+/.test(line ?? '') && /Allow on this site/.test(line ?? ''), 'with the count and "Allow on this site"', line);
  await shot(side, '02-panel-popups');
  await side.js(`[...document.querySelectorAll('.pop .pops button')].find((b) => b.textContent.includes('Allow'))?.click()`);
  check(await until(async () => (await side.q('shields.get')).popupsAllowed === true, 3000), 'Allow on this site sets it for the site');
  const allowList = (await side.q('shields.getSettings')).popupAllow ?? [];
  check(allowList.some((h) => 'video.popup.test'.endsWith(h)), 'the site is listed in Settings data', JSON.stringify(allowList));
  await side.js(`document.querySelector('.sh > .icon-button')?.click()`);
  await c.send('Page.reload', { ignoreCache: true });
  await until(() => c.js('document.readyState === "complete"'), 10000);
  await sleep(700);
  const allowed = await clickAndWatch(c, '#text');
  check(allowed.length === 1 && adHits('anywhere'), 'pop-ups then open on that site', allowed.map((t) => t.url).join());
  const r = await side.q('shields.setPopups', { tabId: c.tabId, allow: false });
  check(r.popupsAllowed === false, 'blocking them again works');
}

// ---------------------------------------------------------------- 4. filter lists added by address (SHLD-002)
{
  const before = requests.length;
  let s = await side.q('shields.addList', { url: `${LISTS}/list.txt` }).catch((e) => ({ error: String(e) }));
  check(!!s.added && s.userLists?.some((l) => l.id === s.added), 'shields.addList adds the list', JSON.stringify(s).slice(0, 300));
  const id = s.added;
  const ok = await until(async () => {
    s = await side.q('shields.getSettings');
    const l = s.userLists.find((x) => x.id === id);
    return l && l.status === 'ok' && l.rules === 1;
  }, 60000);
  const l = s.userLists.find((x) => x.id === id);
  check(ok, 'it is downloaded: 1 rule', JSON.stringify(l));
  check(l?.title === 'Veyra test list', 'its "! Title:" is shown', l?.title);
  check(requests.slice(before).filter((r) => r.host.startsWith('lists.')).every((r) => r.url === '/list.txt'), 'only that address was fetched');
  // Its rule blocks once the engines are rebuilt in the background (a few seconds): reload until a load of the
  // page no longer reaches the image host.
  const imgHits = () => requests.filter((r) => r.host.startsWith('img.userblocked')).length;
  const c = await openTab(`${SITE}/hide`);
  let blocks = false;
  for (let i = 0; i < 30 && !blocks; i++) {
    const n = imgHits();
    await c.send('Page.reload', { ignoreCache: true });
    await sleep(300);
    await until(() => c.js('document.readyState === "complete"'), 10000);
    await sleep(300);
    blocks = imgHits() === n;
    if (!blocks) await sleep(700);
  }
  check(blocks, "the added list's rule blocks requests");
  // Refresh: a conditional request.
  await side.q('shields.refreshList', { id });
  check(await until(() => saw((r) => r.host.startsWith('lists.') && r.inm === '"v1"'), 10000), 'refresh sends If-None-Match (ETag)');
  // Errors.
  const bad = await side.q('shields.addList', { url: 'ftp://lists.shields.test/x' }).then(() => 'ok', (e) => String(e));
  check(bad.includes('400'), 'a non-http(s) address is refused', bad);
  const dup = await side.q('shields.addList', { url: `${LISTS}/list.txt` }).then(() => 'ok', (e) => String(e));
  check(dup.includes('409'), 'the same list twice is refused', dup);
  const errs = {};
  for (const path of ['/missing.txt', '/moved.txt', '/page.txt']) {
    const r = await side.q('shields.addList', { url: `${LISTS}${path}` });
    errs[path] = r.added;
  }
  const settled = await until(async () => {
    s = await side.q('shields.getSettings');
    return Object.values(errs).every((x) => s.userLists.find((l) => l.id === x)?.status === 'error');
  }, 20000);
  const err = (p) => s.userLists.find((l) => l.id === errs[p])?.error ?? '';
  check(settled, 'failed downloads show an error', JSON.stringify(s.userLists.map((l) => [l.url, l.status, l.error])));
  check(err('/missing.txt').includes('404'), '404 error text', err('/missing.txt'));
  check(err('/moved.txt').includes('redirect'), 'a redirect is not followed', err('/moved.txt'));
  check(err('/page.txt') === 'not a filter list', 'a web page is not a list', err('/page.txt'));
  // The settings page shows them.
  const settings = await openTab('veyra://settings/#shields');
  check(await until(() => settings.js(`document.body.innerText.includes('Veyra test list')`), 10000), 'Settings > Shields lists the added list');
  check(await settings.js(`document.body.innerText.includes('Download failed: HTTP 404')`), 'with the error of a failed one');
  await settings.js(`document.getElementById('shields-userlists').scrollIntoView()`);
  await shot(settings, '03-settings-user-lists');
  // Remove them all.
  for (const x of [id, ...Object.values(errs)]) await side.q('shields.removeList', { id: x });
  s = await side.q('shields.getSettings');
  check(s.userLists.length === 0, 'removeList removes them');
  let unblocked = false;
  for (let i = 0; i < 30 && !unblocked; i++) {
    const n = imgHits();
    await c.send('Page.reload', { ignoreCache: true });
    await sleep(300);
    await until(() => c.js('document.readyState === "complete"'), 10000);
    unblocked = await until(() => imgHits() > n, 1000);
  }
  check(unblocked, 'its rule stops blocking once removed');
  settings.close();
}

// ---------------------------------------------------------------- 5. Hide element: placeholder and Undo (SHLD-007)
{
  const c = await openTab(`${SITE}/hide`);
  const visible = () => c.js(`getComputedStyle(document.getElementById('promo2')).display !== 'none'`);
  const hideIt = async () => {
    await side.q('tabs.activate', { id: c.tabId });
    await until(() => c.js('document.hasFocus()'), 2000);
    await side.q('shields.startPicker', { tabId: c.tabId });
    await until(() => c.js(`!!document.querySelector('veyra-picker')`), 3000);
    const p = await center(c, '#promo2');
    await c.click(p.x, p.y);
    await sleep(200);
    await c.key('Enter', 'Enter', 13, '\r');
  };
  await hideIt();
  check(await until(async () => !(await visible()), 3000), 'Hide hides the element');
  check(await until(() => c.js(`!!document.querySelector('veyra-hidden')`), 2000), 'a "Hidden · Undo" placeholder appears where it was');
  await sleep(300);
  await shot(c, '04-hidden-placeholder');
  const rule = (await side.q('shields.getRules')).pickerRules.find((p) => p.site === 'popup.test' || p.rule.includes('popup.test'));
  check(!!rule, 'the rule was saved', JSON.stringify((await side.q('shields.getRules')).pickerRules));
  // Undo has the focus: Enter.
  await c.key('Enter', 'Enter', 13, '\r');
  check(await until(() => visible(), 2000), 'Undo (keyboard) shows the element again at once');
  check(await until(async () => !(await side.q('shields.getRules')).pickerRules.some((p) => p.rule === rule?.rule), 3000), 'Undo removes the rule');
  check(await until(() => c.js(`!document.querySelector('veyra-hidden')`), 2000), 'the placeholder goes away after Undo');
  // Without Undo it fades out by itself.
  await hideIt();
  check(await until(async () => !(await visible()), 3000), 'hidden again');
  check(await until(() => c.js(`!!document.querySelector('veyra-hidden')`), 2000), 'the placeholder shows again');
  check(await until(() => c.js(`!document.querySelector('veyra-hidden')`), 8000), 'and leaves by itself after a few seconds');
  check(!(await visible()), 'the element stays hidden');
  const rules = await side.q('shields.getRules');
  for (const p of rules.pickerRules) await side.q('shields.removePickerRule', { rule: p.rule });
  check(c.exceptions.length === 0, 'no page script errors', c.exceptions.join(' | '));
}

side.close();
server.close();
console.log(failed ? `RESULT FAIL (${failed})` : 'RESULT PASS');
process.exit(failed ? 1 : 0);
