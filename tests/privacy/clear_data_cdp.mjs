// One phase of tests/privacy/clear_data_e2e.ps1 (PRIV-022, HIS-003): drives Veyra's first tab over the test-only
// CDP port (TST-003): CDP mouse events into the page, never desktop input.
//   node clear_data_cdp.mjs <cdpPort> <fixturePort> <phase> <realSites, comma separated or "-">
// Phases:
//   browse   load the loopback fixture on two sites (sets a cookie) and the real sites
//   clear    the cookie survived the restart; Settings > Privacy > "Clear data…" (cookies + cache): the dialog
//            tells about the next start, clearing works, the cookie is gone
//   verify   after the restart that removed the host lists: loopback pages load, the cookie is still gone
//   history  veyra://history "Delete browsing history…" (Last hour): the dialog tells about the next start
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
const server = createServer((req, res) => {
  const url = new URL(req.url, SITE);
  const html = { 'content-type': 'text/html; charset=utf-8', 'cache-control': 'max-age=3600' };
  if (url.pathname === '/set.html') {
    res.writeHead(200, { ...html, 'set-cookie': 'cleartest=1; Path=/; Max-Age=86400' });
    res.end('<!doctype html><title>set</title><img src="/pic.svg">');
  } else if (url.pathname === '/read.html') {
    res.writeHead(200, { 'content-type': 'text/html; charset=utf-8', 'cache-control': 'no-store' });
    res.end('<!doctype html><title>read</title><script>document.title = "read " + (document.cookie || "none");</script>');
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
let target = null;
for (let waited = 0; waited < 60000 && !target; waited += 300) {
  target = (await targets()).find((x) => x.type === 'page' && !x.url.startsWith('veyra://ui') && !x.url.startsWith('devtools:'));
  if (!target) await sleep(300);
}
if (!target) {
  console.log(`FAIL  ${phase}: no tab to drive`);
  process.exit(1);
}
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
    const timer = setTimeout(() => pending.delete(id) && rej(new Error(`${method} timed out`)), 30000);
    pending.set(id, { res: (v) => (clearTimeout(timer), res(v)), rej: (e) => (clearTimeout(timer), rej(e)) });
    ws.send(JSON.stringify({ id, method, params }));
  });
const js = async (expression) => {
  const r = await send('Runtime.evaluate', { expression, awaitPromise: true, returnByValue: true });
  if (r.exceptionDetails) throw new Error(JSON.stringify(r.exceptionDetails).slice(0, 300));
  return r.result.value;
};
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
} else if (phase === 'clear') {
  check((await readCookie()) === 'cleartest=1', 'the cookie survived the restart (control)');
  check(await navigate('veyra://settings/', '', 20000), 'settings page opens');
  await until(() => js(`!!document.querySelector('nav')`), 10000);
  check(await click('nav a, nav button', 'Privacy'), 'Privacy section entry found');
  check(await until(() => click('button', 'Clear data'), 10000), '"Clear data…" button found');
  check(await until(() => js(`!!document.querySelector('dialog[open]')`), 10000), 'the Clear browsing data dialog opens');
  const hint = await dialogHint();
  check(NEXT_START.test(hint), 'the dialog says part of the clean-up runs at the next start', hint);
  check(await click('dialog[open] button.danger', 'Clear'), 'Clear pressed');
  check(await until(() => js(`!document.querySelector('dialog[open]')`), 10000), 'the dialog closes');
  const toast = await until(() => js(`document.body.innerText.includes('Cookies and cache cleared')`), 10000);
  check(toast, 'the page reports "Cookies and cache cleared"');
  check((await readCookie()) === 'none', 'the cookie is gone');
} else if (phase === 'verify') {
  check((await readCookie()) === 'none', 'the cleared cookie stays gone after the restart');
  check(await navigate(`${SITE}/set.html?again=1`, 'set'), 'loopback page loads after the restart');
  check(await navigate(`${OTHER}/read.html`, 'read'), 'second loopback site loads after the restart');
  check((await readCookie()) === 'cleartest=1', 'cookies work after the clean-up (set again by the page)');
  check(await navigate('veyra://settings/', '', 20000), 'settings page still opens');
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

ws.close();
server.close();
server6.close();
process.exit(failed ? 1 : 0);
