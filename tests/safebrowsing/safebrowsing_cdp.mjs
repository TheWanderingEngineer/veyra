// Drives a Veyra test build over its test-only CDP port (TST-003) for tests/safebrowsing/safebrowsing_e2e.ps1
// (Windows) and tests/safebrowsing/safebrowsing_e2e_mac.sh: dangerous-site warnings from local lists
// (SAFE-001..003, docs/adr/0016-local-safe-browsing-lists.md).
//   node safebrowsing_cdp.mjs <cdpPort> <listPort>
// Veyra runs with --veyra-safebrowsing-lists-test=http://127.0.0.1:<listPort>/lists/ ; this script serves the
// lists and the test sites from one loopback server on <listPort>. Sites use *.localhost names (Chromium
// resolves them to the loopback address without DNS), so the server sees which host each request was for
// and can tell that a listed site was never contacted. No OS input; buttons are clicked by script.
// Prints "PASS|FAIL <what>" and "INFO <what>" lines; exits 1 on any failure.
import { createServer } from 'node:http';

const [port, listPort] = process.argv.slice(2);
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
let failed = 0;
const check = (ok, what, detail = '') => {
  console.log(`${ok ? 'PASS' : 'FAIL'}  ${what}${detail ? ` (${detail})` : ''}`);
  if (!ok) failed++;
  return ok;
};
const info = (what) => console.log(`INFO  ${what}`);

// ---------------------------------------------------------------- lists and sites
const PHISHING_V1 = `! Title: Veyra test phishing list
! Expires: 12 hours
phish.localhost
frame-phish.localhost
redir-phish.localhost
off-phish.localhost
private-phish.localhost
http-phish.example
! Address entries carry the port of the address (the test server is not on port 80).
||good.localhost:${listPort}/bad.html^$all
! Shared hosts: never flagged as a whole, only by address.
github.io
docs.google.com
blogspot.com
||docs.google.com/forms/d/e/BAD/viewform^$all
`;
const PHISHING_V2 = PHISHING_V1 + 'newphish.localhost\n';
const MALWARE = `! Title: Veyra test malware list
malware.localhost
||files.localhost:${listPort}/payload.zip^$all
`;
let phishing = PHISHING_V1;
const etagOf = (s) => `"${s.length}"`;

const log = []; // "<host> <path>" of every request
const server = createServer((req, res) => {
  const host = (req.headers.host ?? '').replace(/:\d+$/, '').toLowerCase();
  const u = new URL(req.url ?? '/', 'http://x');
  log.push(`${host} ${u.pathname}`);
  if (host === '127.0.0.1' && u.pathname.startsWith('/lists/')) {
    const body = u.pathname === '/lists/phishing.txt' ? phishing : u.pathname === '/lists/malware.txt' ? MALWARE : null;
    if (body === null) return res.writeHead(404).end();
    const etag = etagOf(body);
    if (req.headers['if-none-match'] === etag) {
      log.push(`304 ${u.pathname}`);
      return res.writeHead(304, { etag }).end();
    }
    res.writeHead(200, { 'content-type': 'text/plain; charset=utf-8', etag });
    return res.end(body);
  }
  if (u.pathname === '/redirect') {
    res.writeHead(302, { location: `http://redir-phish.localhost:${listPort}/landing` });
    return res.end();
  }
  const frame = u.pathname === '/frame.html'
    ? `<iframe id="f" src="http://frame-phish.localhost:${listPort}/inner"></iframe>` : '';
  res.writeHead(200, { 'content-type': 'text/html; charset=utf-8', 'cache-control': 'no-store' });
  res.end(`<!doctype html><meta charset="utf-8"><title>SITE ${host}${u.pathname}</title><body>${host}${u.pathname}${frame}`);
});
await new Promise((r) => server.listen(Number(listPort), '127.0.0.1', r));
const site = (host, path = '/') => `http://${host}:${listPort}${path}`;
const contacted = (host) => log.some((l) => l.startsWith(`${host} `));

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
  const close = () => { try { ws.close(); } catch { /* gone */ } };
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

async function sidebar(exclude = new Set()) {
  let c = null;
  await untilFn(async () => {
    const t = (await targets()).find((x) => x.type === 'page' && x.url.startsWith('veyra://ui/') && !exclude.has(x.id));
    if (!t) return false;
    const s = await connect(t);
    if (await untilFn(() => s.js("typeof window.cefQuery === 'function'"), 5000)) c = s;
    return !!c;
  }, 30000);
  return c;
}
const ui = await sidebar();
if (!ui) {
  check(false, 'sidebar page reachable over the test CDP port');
  process.exit(1);
}

/** A tab: its CDP target id; url() reads the target's current address; js() evaluates in it. */
async function tabWhere(pred, ms = 10000) {
  let t = null;
  await untilFn(async () => {
    t = (await targets()).find((x) => x.type === 'page' && pred(x.url));
    return !!t;
  }, ms);
  if (!t) return null;
  const id = t.id;
  const conn = await connect(t);
  const url = async () => (await targets()).find((x) => x.id === id)?.url ?? '';
  return {
    id,
    url,
    js: conn.js,
    close: async () => {
      await conn.send('Page.close').catch(() => {});
      conn.close();
    },
    /** Waits until the tab's address satisfies |p| and the document is loaded. */
    async until(p, ms2 = 10000) {
      return untilFn(async () => p(await url()) && (await conn.js("document.readyState === 'complete'")), ms2);
    },
  };
}
async function openTab(via, url, pred) {
  await via.call('tabs.new', { url });
  return tabWhere(pred ?? ((u) => u === url));
}
const isWarning = (host) => (u) => u.startsWith('veyra://dangerous/') && decodeURIComponent(u).includes(`://${host}:`);
const status = () => ui.call('safebrowsing.get');
const listOf = (s, id) => (s.lists ?? []).find((l) => l.id === id) ?? {};

// ---------------------------------------------------------------- 1. lists arrive
let s = await status();
check(s.enabled === true, 'on by default');
check(!listOf(s, 'phishing').present && !listOf(s, 'malware').present, 'no list before the first update (no bundled copy)');
await sleep(1500);
check(!log.some((l) => l.includes('/lists/')), 'test mode: no automatic list download at startup');
await ui.call('safebrowsing.update');
await untilFn(async () => {
  s = await status();
  return listOf(s, 'phishing').present && listOf(s, 'malware').present && !s.updating;
}, 15000);
check(listOf(s, 'phishing').entries === 8 && listOf(s, 'malware').entries === 2,
  'both lists downloaded and loaded (shared hosts dropped)', `phishing ${listOf(s, 'phishing').entries}, malware ${listOf(s, 'malware').entries}`);
check(s.lastCheck > 0 && !listOf(s, 'phishing').error, 'last check time set, no error');

// Matching rules, directly.
const chk = (url) => ui.call('safebrowsing.check', { url });
const cases = [
  [site('phish.localhost', '/x?y=1'), true, 'phishing'],
  [site('a.b.phish.localhost'), true, 'phishing'],
  [site('notphish.localhost'), false],
  [site('good.localhost', '/bad.html'), true, 'phishing'],
  [site('good.localhost', '/bad.html?q=1'), true, 'phishing'],
  [site('good.localhost', '/bad.htm'), false],
  ['http://good.localhost/bad.html', false], // another port: another address
  [site('malware.localhost'), true, 'malware'],
  [site('files.localhost', '/payload.zip'), true, 'malware'],
  ['https://someone.github.io/', false],
  ['https://docs.google.com/document/d/1/edit', false],
  ['https://docs.google.com/forms/d/e/BAD/viewform', true, 'phishing'],
  ['https://docs.google.com/forms/d/e/OTHER/viewform', false],
  ['https://x.blogspot.com/', false],
];
const wrong = [];
for (const [url, listed, threat] of cases) {
  const r = await chk(url);
  if (r.listed !== listed || (listed && r.threat !== threat)) wrong.push(`${url} -> ${JSON.stringify(r)}`);
}
check(wrong.length === 0, 'matching: hosts with subdomains, exact addresses, shared hosts never wholesale', wrong.join('; '));

// ---------------------------------------------------------------- 2. warning, Go back
const tab = await openTab(ui, site('good.localhost', '/start'));
check(!!tab && (await tab.until((u) => u === site('good.localhost', '/start'))), 'unlisted site loads');
// On a fresh profile's first page Shields may reload the frame once ("stale Shields data", a known first-start
// race of the test profile): let that happen before the page is sent anywhere, or the reload cancels the navigation.
await sleep(2000);
await tab.until((u) => u === site('good.localhost', '/start'));
await tab.js(`location.href = ${JSON.stringify(site('phish.localhost', '/login'))}`);
check(await tab.until(isWarning('phish.localhost')), 'listed site: the tab shows the warning page', await tab.url());
const text = () => tab.js('document.body.innerText');
await untilFn(async () => (await text()).includes('Dangerous site'), 5000);
const t1 = await text();
check(/Dangerous site/.test(t1) && /phish\.localhost/.test(t1) && /phishing/.test(t1) && /Go back \(recommended\)/.test(t1) && /Continue anyway/.test(t1),
  'warning names the host and the list, offers Go back and Continue anyway', t1.replace(/\s+/g, ' ').slice(0, 200));
check(!contacted('phish.localhost'), 'the listed site was never contacted');
check(await tab.js(`document.activeElement?.id === 'go-back'`), 'Go back has the focus');
await tab.js(`document.getElementById('go-back').click()`);
check(await tab.until((u) => u === site('good.localhost', '/start')), 'Go back returns to the page before', await tab.url());

// ---------------------------------------------------------------- 3. Continue anyway, remembered
await tab.js(`location.href = ${JSON.stringify(site('phish.localhost', '/login'))}`);
check(await tab.until(isWarning('phish.localhost')), 'warning again on the second visit');
await untilFn(() => tab.js(`!!document.getElementById('continue')`), 5000);
await tab.js(`document.getElementById('continue').click()`);
check(await tab.until((u) => u === site('phish.localhost', '/login')), 'Continue anyway loads the site', await tab.url());
check(contacted('phish.localhost'), 'the site was contacted only after Continue');
await tab.js(`location.href = ${JSON.stringify(site('sub.phish.localhost', '/other'))}`);
await tab.until((u) => u === site('sub.phish.localhost', '/other') || u.startsWith('veyra://dangerous/'));
check((await tab.url()).startsWith('veyra://dangerous/'), 'Continue is per host: a subdomain still warns', await tab.url());
await tab.js(`location.href = ${JSON.stringify(site('phish.localhost', '/again'))}`);
check(await tab.until((u) => u === site('phish.localhost', '/again')), 'the host is remembered for the session', await tab.url());

// ---------------------------------------------------------------- 4. new tab straight to a listed site; Go back = leave
const mtab = await openTab(ui, site('malware.localhost', '/'), isWarning('malware.localhost'));
check(!!mtab, 'a new tab opened on a listed site shows the warning');
if (mtab) {
  await mtab.until(isWarning('malware.localhost'));
  await untilFn(async () => /malware/.test(await mtab.js('document.body.innerText')), 5000);
  check(/on a list of malware sites/.test(await mtab.js('document.body.innerText')), 'malware wording');
  check(!contacted('malware.localhost'), 'the listed site was never contacted');
  check((await mtab.js('history.length')) === 1, 'no page to go back to');
  await mtab.js(`document.getElementById('go-back').click()`);
  check(await mtab.until((u) => u.startsWith('veyra://newtab')), 'Go back without history opens a new tab page', await mtab.url());
  await mtab.close();
}

// ---------------------------------------------------------------- 5. address entries, redirects, frames, downloads
await tab.js(`location.href = ${JSON.stringify(site('good.localhost', '/fine.html'))}`);
check(await tab.until((u) => u === site('good.localhost', '/fine.html')), 'other pages of a site with a listed address load');
await tab.js(`location.href = ${JSON.stringify(site('good.localhost', '/bad.html'))}`);
check(await tab.until((u) => u.startsWith('veyra://dangerous/') && u.includes('match=url')), 'a listed address warns (address match)', await tab.url());
check(/This page on good\.localhost/.test(await tab.js('document.body.innerText')), 'address match wording');
check(!log.includes('good.localhost /bad.html'), 'the listed address was never requested');

await tab.js(`location.href = ${JSON.stringify(site('good.localhost', '/redirect'))}`);
check(await tab.until(isWarning('redir-phish.localhost')), 'a redirect to a listed site warns', await tab.url());
check(!contacted('redir-phish.localhost'), 'the redirect target was never contacted');

await tab.js(`location.href = ${JSON.stringify(site('good.localhost', '/frame.html'))}`);
check(await tab.until((u) => u === site('good.localhost', '/frame.html')), 'a page with a listed frame loads (no full-page warning)');
await sleep(800);
check(!contacted('frame-phish.localhost'), 'the listed frame is blocked quietly (never contacted)');

// ---------------------------------------------------------------- 6. private window: own memory of Continue
const before = new Set((await targets()).map((t) => t.id));
await ui.call('window.newPrivate');
const priv = await sidebar(before);
if (check(!!priv, 'private window opened')) {
  const ptab = await openTab(priv, site('phish.localhost', '/p'), (u) => isWarning('phish.localhost')(u) || u === site('phish.localhost', '/p'));
  check(!!ptab && (await ptab.until(isWarning('phish.localhost'))), 'private window warns too, even for a host continued to in a normal window', ptab ? await ptab.url() : '');
  const ptab2 = await openTab(priv, site('private-phish.localhost', '/p'), isWarning('private-phish.localhost'));
  if (check(!!ptab2, 'private window: warning for a listed site')) {
    await untilFn(() => ptab2.js(`!!document.getElementById('continue')`), 5000);
    await ptab2.js(`document.getElementById('continue').click()`);
    check(await ptab2.until((u) => u === site('private-phish.localhost', '/p')), 'private window: Continue anyway loads the site');
  }
  await tab.js(`location.href = ${JSON.stringify(site('private-phish.localhost', '/n'))}`);
  check(await tab.until(isWarning('private-phish.localhost')), 'a host continued to in a private window still warns in a normal window', await tab.url());
  await priv.call('window.close').catch(() => {});
  priv.close();
}

// ---------------------------------------------------------------- 7. setting off
s = await ui.call('safebrowsing.set', { enabled: false });
check(s.enabled === false, 'setting turned off');
await tab.js(`location.href = ${JSON.stringify(site('off-phish.localhost', '/'))}`);
check(await tab.until((u) => u === site('off-phish.localhost', '/')), 'with the setting off a listed site loads', await tab.url());
s = await ui.call('safebrowsing.set', { enabled: true });
check(s.enabled === true, 'setting turned on again');

// ---------------------------------------------------------------- 7b. HTTPS-only on: the dangerous-site warning wins
// *.example maps to 127.0.0.1 (--host-resolver-rules); HTTPS-only handles public http:// hosts such as these.
const httpsOnly = async (on) => (await ui.call('settings.set', { key: 'security.httpsOnly', value: on }))?.value === on;
if (check(await httpsOnly(true), 'HTTPS-only turned on')) {
  await tab.js(`location.href = ${JSON.stringify(site('plain.example', '/'))}`);
  check(await tab.until((u) => u.startsWith('veyra://insecure-site/') || u.startsWith('https://plain.example'), 15000),
    'control: an unlisted http:// site goes to HTTPS-only', await tab.url());
  await tab.js(`location.href = ${JSON.stringify(site('http-phish.example', '/login'))}`);
  await tab.until((u) => u.startsWith('veyra://') && !u.startsWith('veyra://insecure-site/') || u.startsWith('https://'), 15000);
  check(isWarning('http-phish.example')(await tab.url()), 'a listed http:// site shows the dangerous-site warning, not HTTPS-only', await tab.url());
  check(!contacted('http-phish.example'), 'the listed http:// site was never contacted');
  await httpsOnly(false);
}

// ---------------------------------------------------------------- 8. a list update is picked up
await tab.js(`location.href = ${JSON.stringify(site('newphish.localhost', '/'))}`);
check(await tab.until((u) => u === site('newphish.localhost', '/')), 'a site not yet on the list loads');
phishing = PHISHING_V2;
const logBefore = log.length;
await ui.call('safebrowsing.update');
await untilFn(async () => {
  s = await status();
  return !s.updating && listOf(s, 'phishing').entries === 9;
}, 15000);
check(listOf(s, 'phishing').entries === 9, 'updated phishing list loaded', `${listOf(s, 'phishing').entries}`);
check(log.slice(logBefore).includes('304 /lists/malware.txt'), 'unchanged list: conditional request answered 304');
check(listOf(s, 'malware').present && listOf(s, 'malware').entries === 2, 'the unchanged list stays loaded');
await tab.js(`location.href = ${JSON.stringify(site('good.localhost', '/start'))}`);
await tab.until((u) => u === site('good.localhost', '/start'));
await tab.js(`location.href = ${JSON.stringify(site('newphish.localhost', '/again'))}`);
check(await tab.until(isWarning('newphish.localhost')), 'a site added by the update now warns', await tab.url());

// ---------------------------------------------------------------- 9. a bad download keeps the last good copy
phishing = '<!doctype html><html><body>Sign in to continue</body></html>\n'.repeat(5);
await ui.call('safebrowsing.update');
await sleep(500);
await untilFn(async () => !(s = await status()).updating, 10000);
check(listOf(s, 'phishing').entries === 9 && !!listOf(s, 'phishing').error, 'an HTML page instead of a list is refused; the last good copy stays',
  `${listOf(s, 'phishing').entries}, ${listOf(s, 'phishing').error}`);

// ---------------------------------------------------------------- 10. settings row
const settings = await openTab(ui, 'veyra://settings/#safe-browsing', (u) => u.startsWith('veyra://settings/'));
if (check(!!settings, 'settings page opened')) {
  const ok = await untilFn(async () => {
    const t = await settings.js('document.body.innerText');
    return /Warn about dangerous sites/.test(t) && /Phishing sites/.test(t) && /9 entries/.test(t) && /Malware sites/.test(t);
  }, 10000);
  check(ok, 'settings: switch and both lists with their size', ok ? '' : (await settings.js('document.body.innerText')).slice(0, 300));
  check(await settings.js(`document.getElementById('sb-enabled')?.checked === true`), 'settings: switch is on');
  await settings.js(`document.getElementById('sb-enabled').click()`);
  check(await untilFn(async () => (await status()).enabled === false, 5000), 'settings: the switch turns the protection off');
  await settings.js(`document.getElementById('sb-enabled').click()`);
  check(await untilFn(async () => (await status()).enabled === true, 5000), 'settings: and on again');
  await settings.close();
}

// The warning page's commands are refused from elsewhere.
const r = await ui.call('safebrowsing.proceed');
check(!!r?.errorCode, 'safebrowsing.proceed is refused from the sidebar', JSON.stringify(r));

info(`requests: ${log.length}`);
server.close();
process.exit(failed ? 1 : 0);
