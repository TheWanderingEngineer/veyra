// Driver of tests/security/https_only_e2e.ps1 (Windows) and https_only_e2e_mac.sh: "Always use secure connections"
// (SEC-020 HTTPS-Only, security audit 2026-12-12 S8(c)).
//   node https_only_cdp.mjs <cdpPort> <httpPort> <plainPort> <httpsPort> <workDir>
// Serves, on loopback only: <httpPort> and <plainPort> plain http, <httpsPort> https (a throwaway self-signed
// certificate made with openssl in <workDir>; Veyra runs with --ignore-certificate-errors). Veyra maps *.example and
// *.test to 127.0.0.1 (--host-resolver-rules) and, through its test switch --veyra-https-only-test=<httpPort>:<httpsPort>,
// sends upgrades of <httpPort> URLs to <httpsPort>. So:
//   secure.example:<httpPort>  a host that also speaks https (upgrades go to the https server),
//   plain.example:<plainPort>  a host without https (its "https" port answers plain http: the TLS handshake fails),
//   localhost / site.test      exempt hosts (loopback, a local-only name).
// Drives the browser over its test-only CDP port (no desktop input). Prints "PASS|FAIL|INFO <what>"; exit 1 on a FAIL.
import { createServer } from 'node:http';
import { createServer as createHttpsServer } from 'node:https';
import { execFileSync } from 'node:child_process';
import { existsSync, readFileSync } from 'node:fs';
import { join } from 'node:path';

const [cdpPort, httpPort, plainPort, httpsPort, workDir] = process.argv.slice(2);
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
let failed = 0;
const check = (ok, what, detail = '') => {
  console.log(`${ok ? 'PASS' : 'FAIL'}  ${what}${detail ? ` (${detail})` : ''}`);
  if (!ok) failed++;
  return ok;
};
const info = (what) => console.log(`INFO  ${what}`);
setTimeout(() => {
  console.log('FAIL  driver watchdog: still running after 4 minutes');
  process.exit(1);
}, 240000).unref();

// ---------------------------------------------------------------- servers
// Every request is logged as "<server> <method> <host><path>"; pages are titled "<server> <path>".
const seen = [];
const page = (title, body = '') =>
  `<!doctype html><meta charset="utf-8"><title>${title}</title><body><h1>${title}</h1>${body}`;
function handler(name) {
  return (req, res) => {
    const u = new URL(req.url ?? '/', 'http://x');
    seen.push(`${name} ${req.method} ${req.headers.host}${u.pathname}`);
    if (name === 'https' && u.pathname === '/down') {
      // An https page that sends its visitors back to http:// (a downgrade).
      res.writeHead(302, { location: `http://secure.example:${httpPort}/landing`, 'cache-control': 'no-store' });
      return res.end();
    }
    res.writeHead(200, { 'content-type': 'text/html; charset=utf-8', 'cache-control': 'no-store' });
    res.end(page(`${name.toUpperCase()} ${u.pathname}`));
  };
}

function openssl() {
  const candidates = [process.env.OPENSSL, 'openssl', 'C:/Program Files/Git/usr/bin/openssl.exe', 'C:/Program Files/Git/mingw64/bin/openssl.exe', '/usr/bin/openssl'];
  for (const c of candidates) {
    if (!c) continue;
    try {
      execFileSync(c, ['version'], { stdio: 'ignore' });
      return c;
    } catch {
      /* next */
    }
  }
  return '';
}
const ssl = openssl();
if (!ssl) {
  check(false, 'openssl found (needed for the test https server certificate)');
  process.exit(1);
}
const keyPath = join(workDir, 'key.pem');
const certPath = join(workDir, 'cert.pem');
execFileSync(ssl, ['req', '-x509', '-newkey', 'rsa:2048', '-nodes', '-keyout', keyPath, '-out', certPath, '-days', '2',
  '-subj', '/CN=veyra-https-only-test'], { stdio: 'ignore' });
if (!existsSync(certPath)) {
  check(false, 'test certificate created');
  process.exit(1);
}
const listen = (server, port) => new Promise((r) => server.listen(Number(port), '127.0.0.1', r));
await listen(createServer(handler('http')), httpPort);
// The plain server gets the https attempts as TLS bytes it cannot parse: counted, so the test sees each attempt.
let tlsAttempts = 0;
const plainServer = createServer(handler('plain'));
plainServer.on('clientError', (_err, socket) => {
  tlsAttempts++;
  socket.destroy();
});
await listen(plainServer, plainPort);
await listen(createHttpsServer({ key: readFileSync(keyPath), cert: readFileSync(certPath) }, handler('https')), httpsPort);

const SECURE = `http://secure.example:${httpPort}`;
const PLAIN = `http://plain.example:${plainPort}`;
const PLAIN2 = `http://plain2.example:${plainPort}`;
const WARN = 'veyra://insecure-site/';

// ---------------------------------------------------------------- CDP
async function targets() {
  try {
    return await (await fetch(`http://127.0.0.1:${cdpPort}/json/list`)).json();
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
      persistent: false, onSuccess: (r) => { try { res(JSON.parse(r)); } catch { res(r); } }, onFailure: (c, m) => res({ errorCode: c, error: m }) }))`);
  const close = () => {
    try {
      ws.close();
    } catch {
      /* gone */
    }
  };
  return { ws, send, js, call, close, target };
}
const untilFn = async (fn, ms = 10000) => {
  for (let waited = 0; waited < ms; waited += 150) {
    try {
      if (await fn()) return true;
    } catch {
      /* Not yet. */
    }
    await sleep(150);
  }
  return false;
};

let ui = null;
await untilFn(async () => {
  const t = (await targets()).find((x) => x.type === 'page' && x.url.startsWith('veyra://ui/'));
  if (!t) return false;
  const c = await connect(t);
  if (await untilFn(() => c.js("typeof window.cefQuery === 'function'"), 5000)) ui = c;
  return !!ui;
}, 30000);
if (!ui) {
  check(false, 'sidebar page reachable over the test CDP port');
  process.exit(1);
}

// Tabs only: not the sidebar, not the Quick Wheel's hidden page (created shortly after start, it could be taken
// for the tab openTab just opened) and not DevTools.
const pageTargets = async () =>
  (await targets()).filter(
    (x) =>
      x.type === 'page' &&
      !x.url.startsWith('veyra://ui/') &&
      !x.url.startsWith('veyra://wheel') &&
      !x.url.startsWith('devtools:'),
  );
/** Opens |url| in a new foreground tab; resolves with the target id of the new tab (by its first URL change). */
async function openTab(url) {
  const before = new Set((await pageTargets()).map((t) => t.id));
  await ui.call('tabs.new', { url });
  let id = '';
  await untilFn(async () => {
    const t = (await pageTargets()).find((x) => !before.has(x.id));
    if (t) id = t.id;
    return !!t;
  }, 10000);
  return id;
}
/** Waits until target |id| shows a URL accepted by |want| (and its document is complete); its URL or ''. */
async function waitUrl(id, want, ms = 15000) {
  let last = '';
  const ok = await untilFn(async () => {
    const t = (await pageTargets()).find((x) => x.id === id);
    if (!t) return false;
    last = t.url;
    if (!want(t.url)) return false;
    const c = await connect(t);
    try {
      return await c.js("document.readyState === 'complete' && !!document.body && document.body.innerText.length > 0");
    } finally {
      c.close();
    }
  }, ms);
  if (!ok) info(`tabs now: ${(await pageTargets()).map((t) => `${t.id.slice(0, 6)} ${t.url}`).join(' | ')} (waited for ${id.slice(0, 6)})`);
  return ok ? last : `(still ${last || 'nothing'})`;
}
async function inTab(id, expr) {
  const t = (await pageTargets()).find((x) => x.id === id);
  if (!t) return undefined;
  const c = await connect(t);
  try {
    return await c.js(expr);
  } finally {
    c.close();
  }
}
const closeTab = async (id) => {
  const t = (await pageTargets()).find((x) => x.id === id);
  if (!t) return;
  const c = await connect(t);
  await c.send('Page.close').catch(() => {});
  c.close();
};
const warnFor = (url) => (u) => u.startsWith(WARN) && decodeURIComponent(u.slice(u.indexOf('?url=') + 5)) === url;
const requested = (line) => seen.includes(line);
const setHttpsOnly = async (on) => {
  const r = await ui.call('settings.set', { key: 'security.httpsOnly', value: on });
  return check(r && r.value === on, `settings.set security.httpsOnly=${on}`, JSON.stringify(r));
};

try {
  // ------------------------------------------------------------ off (the default): plain http loads as before
  const all = await ui.call('settings.getAll');
  const pref = (all.items ?? []).find((p) => p.key === 'security.httpsOnly');
  info(`settings.getAll security.httpsOnly: ${JSON.stringify(pref)}`);
  check(pref && pref.value === false && pref.default === false, 'the setting exists and is off by default');
  let id = await openTab(`${PLAIN}/off`);
  let url = await waitUrl(id, (u) => u === `${PLAIN}/off`);
  check(url === `${PLAIN}/off` && (await inTab(id, 'document.title')) === 'PLAIN /off', 'setting off: a plain http page loads', url);
  await closeTab(id);

  // ------------------------------------------------------------ on
  await setHttpsOnly(true);

  // A host that also speaks https: upgraded, the http server never sees the page request.
  id = await openTab(`${SECURE}/s`);
  url = await waitUrl(id, (u) => u.startsWith('https://'));
  check(url === `https://secure.example:${httpsPort}/s`, 'an https-capable host is upgraded to https', url);
  check((await inTab(id, 'document.title')) === 'HTTPS /s', 'the https page is shown');
  check(!requested(`http GET secure.example:${httpPort}/s`), 'the http:// address was never asked');
  check(requested(`https HEAD secure.example:${httpsPort}/s`), 'Veyra asked the https:// address first (HEAD)');
  await closeTab(id);

  // Exempt hosts load directly over http.
  for (const [what, u] of [['localhost', `http://localhost:${plainPort}/exempt`], ['a .test name', `http://site.test:${plainPort}/exempt`]]) {
    id = await openTab(u);
    url = await waitUrl(id, (x) => x === u);
    check(url === u && (await inTab(id, 'document.title')) === 'PLAIN /exempt', `exempt host (${what}) loads over http`, url);
    await closeTab(id);
  }

  // A host without https: the warning page, and the page itself was never fetched over http.
  id = await openTab(`${PLAIN}/p`);
  url = await waitUrl(id, warnFor(`${PLAIN}/p`));
  check(url.startsWith(WARN), 'a host without https shows the warning page', url);
  const text = (await inTab(id, 'document.body.innerText')) ?? '';
  check(text.includes("This site doesn't support a secure connection") &&
        text.includes('Your internet provider or others on the network can see and change this page.') &&
        text.includes(`plain.example:${plainPort}`), 'the warning names the site and says what the risk is', text.slice(0, 200));
  check((await inTab(id, 'document.title')) === 'Not secure', 'tab title "Not secure"');
  check(!requested(`plain GET plain.example:${plainPort}/p`), 'nothing was loaded over http before the user chose');
  check(tlsAttempts > 0, 'Veyra tried https:// first (the http-only port saw a TLS handshake)', `${tlsAttempts}`);
  // "Go back" with nothing to go back to: the new tab page.
  await inTab(id, "document.getElementById('go-back').click(), true");
  url = await waitUrl(id, (u) => u.startsWith('veyra://newtab'));
  check(url.startsWith('veyra://newtab'), '"Go back" without history opens the new tab page', url);

  // "Go back" with history: the page before.
  await inTab(id, `location.href = ${JSON.stringify(`http://localhost:${plainPort}/before`)}, true`).catch(() => {});
  url = await waitUrl(id, (u) => u === `http://localhost:${plainPort}/before`);
  await inTab(id, `location.href = ${JSON.stringify(`${PLAIN}/p2`)}, true`);
  url = await waitUrl(id, warnFor(`${PLAIN}/p2`));
  check(url.startsWith(WARN), 'a link-like navigation to the host without https shows the warning too', url);
  await inTab(id, "document.getElementById('go-back').click(), true");
  url = await waitUrl(id, (u) => u === `http://localhost:${plainPort}/before`);
  check(url === `http://localhost:${plainPort}/before`, '"Go back" returns to the page before', url);

  // "Continue to site": the http page loads, and the choice is remembered for the host.
  await inTab(id, `location.href = ${JSON.stringify(`${PLAIN}/p3`)}, true`);
  url = await waitUrl(id, warnFor(`${PLAIN}/p3`));
  await inTab(id, "document.getElementById('proceed').click(), true");
  url = await waitUrl(id, (u) => u === `${PLAIN}/p3`);
  check(url === `${PLAIN}/p3` && (await inTab(id, 'document.title')) === 'PLAIN /p3', '"Continue to site" loads the http page', url);
  const hist = await inTab(id, 'history.length');
  info(`history length after continuing: ${hist}`);
  await closeTab(id);
  const attemptsBefore = tlsAttempts;
  id = await openTab(`${PLAIN}/again`);
  url = await waitUrl(id, (u) => u === `${PLAIN}/again` || u.startsWith(WARN));
  check(url === `${PLAIN}/again`, 'the choice is remembered: the same host loads without a warning', url);
  check(tlsAttempts === attemptsBefore, 'no https attempt for a remembered host', `${tlsAttempts - attemptsBefore}`);
  await closeTab(id);
  // ...for that host only.
  id = await openTab(`${PLAIN2}/other`);
  url = await waitUrl(id, (u) => u.startsWith(WARN) || u === `${PLAIN2}/other`);
  check(url.startsWith(WARN), 'another host without https still warns', url);
  await closeTab(id);

  // A site whose https page sends visitors back to http://: warned (no loop).
  id = await openTab(`${SECURE}/down`);
  url = await waitUrl(id, (u) => u.startsWith(WARN));
  check(warnFor(`${SECURE}/landing`)(url), 'an https page that redirects back to http:// shows the warning', url);
  check(!requested(`http GET secure.example:${httpPort}/landing`), 'the downgraded http:// page was not loaded');
  await closeTab(id);

  // ------------------------------------------------------------ off again
  await setHttpsOnly(false);
  id = await openTab(`${PLAIN2}/off2`);
  url = await waitUrl(id, (u) => u === `${PLAIN2}/off2` || u.startsWith(WARN));
  check(url === `${PLAIN2}/off2`, 'setting off again: the http page loads directly', url);
  await closeTab(id);

  // ------------------------------------------------------------ the settings row
  id = await openTab('veyra://settings/#privacy');
  await waitUrl(id, (u) => u.startsWith('veyra://settings/'));
  const row = await untilFn(async () => !!(await inTab(id, "!!document.getElementById('https-only')")), 10000);
  const label = row ? await inTab(id, "document.querySelector('#https-only .label')?.textContent ?? ''") : '';
  check(row && label === 'Always use secure connections', 'Settings shows "Always use secure connections"', label);
  await closeTab(id);
} catch (e) {
  check(false, 'driver error', String(e?.stack ?? e));
}
info(`server log: ${seen.join(' | ')}`);
ui.close();
process.exit(failed ? 1 : 0);
