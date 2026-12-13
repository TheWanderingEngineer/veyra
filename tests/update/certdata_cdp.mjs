// Driver of tests/update/certdata_e2e.ps1 and certdata_e2e_mac.sh (PRIV-004, ADR-0017).
//   node certdata_cdp.mjs <cdpPort> <pagePort> <phase> <statusJsonOut> [holdSeconds]
// Over the test-only CDP port (no desktop input): loads a loopback page in the first tab (browsing works),
// opens veyra://settings and polls the certdata.status bridge command until the phase's expectation holds:
//   unreachable  the check ran and failed on the index (feed down); nothing installed; browsing unaffected
//   off          no update server: the fetcher is off and never checked
//   install      CRLSet 10990 and PKI Metadata 1863 downloaded, verified and installed on disk (Chromium
//                still runs without them: "active" is 0.0.0.0 until the next start)
//   current      after a restart Chromium's component updater reports the installed versions as loaded and
//                the fetcher finds them current (no download)
//   tampered     both files refused by the signature check; nothing on disk
// Then keeps the browser open for [holdSeconds] (Chromium's own component check runs 60 s after start).
// Prints PASS/FAIL/INFO lines; writes the last status to <statusJsonOut>; exit 1 on any failure.
import { createServer } from 'node:http';
import { writeFileSync } from 'node:fs';

const [cdpPort, pagePort, phase, statusOut, hold = '0'] = process.argv.slice(2);
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
let failed = 0;
const check = (ok, what, detail = '') => {
  console.log(`${ok ? 'PASS' : 'FAIL'}  ${phase}: ${what}${!ok && detail ? ` (${detail})` : ''}`);
  if (!ok) failed++;
  return ok;
};
setTimeout(() => {
  console.log(`FAIL  ${phase}: driver watchdog`);
  process.exit(1);
}, 240000).unref();

const PAGE = `http://127.0.0.1:${pagePort}/page.html`;
const server = createServer((req, res) => {
  res.writeHead(200, { 'Content-Type': 'text/html' });
  res.end('<!doctype html><title>certdata page</title><p>loopback page</p>');
});
await new Promise((r) => server.listen(Number(pagePort), '127.0.0.1', r));

let target = null;
for (let waited = 0; waited < 60000 && !target; waited += 300) {
  try {
    const list = await (await fetch(`http://127.0.0.1:${cdpPort}/json/list`)).json();
    // The tab (about:blank); not the window's UI, DevTools or the Quick Wheel's hidden windowless page.
    target = list.find((x) => x.type === 'page' && !/^(veyra:\/\/(ui|wheel)|devtools:)/.test(x.url));
  } catch {
    /* Not up yet. */
  }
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
const until = async (fn, wait) => {
  for (let waited = 0; waited < wait; waited += 500) {
    try {
      if (await fn()) return true;
    } catch {
      /* Navigating. */
    }
    await sleep(500);
  }
  return false;
};
const navigate = async (url, title = '') => {
  await send('Page.navigate', { url });
  await sleep(300);
  return until(async () => (await js('document.readyState')) === 'complete' &&
    (!title || (await js('document.title')) === title), 20000);
};
const status = () =>
  js(`new Promise((res) => window.cefQuery({ request: JSON.stringify({ v: 1, cmd: 'certdata.status', args: {} }),
    persistent: false, onSuccess: (r) => res(JSON.parse(r)), onFailure: (c, m) => res({ error: c, message: m }) }))`);

await send('Page.enable');
await send('Runtime.enable');
check(await navigate(PAGE, 'certdata page'), 'a loopback page loads (browsing unaffected)');
check(await navigate('veyra://settings/'), 'settings page opens');

const comp = (s, id) => (s.components || []).find((c) => c.id === id) || {};
const CRL = 'hfnkpimlhhgieaddgfemjhofmfblmnib';
const PKI = 'efniojlnjndmcbiieegkicadnoecjjef';
const expectations = {
  unreachable: (s) => s.enabled && s.lastCheck > 0 && /^index: /.test(s.lastError),
  off: (s) => s.enabled === false,
  install: (s) => comp(s, CRL).state === 'installed' && comp(s, PKI).state === 'installed',
  current: (s) => comp(s, CRL).state === 'current' && comp(s, PKI).state === 'current',
  tampered: (s) => comp(s, CRL).state === 'failed' && comp(s, PKI).state === 'failed',
};
let last = {};
const ok = await until(async () => {
  last = await status();
  return expectations[phase](last);
}, phase === 'off' ? 5000 : 60000);
writeFileSync(statusOut, JSON.stringify(last, null, 1));
console.log(`INFO  ${phase}: status ${JSON.stringify(last)}`);
check(!last.error, 'certdata.status answers from veyra://settings', last.message);
check(ok, `status reaches "${phase}"`);
const crl = comp(last, CRL);
const pki = comp(last, PKI);
if (phase === 'unreachable' || phase === 'off' || phase === 'tampered') {
  check(crl.installed === '' && pki.installed === '', 'nothing installed');
  check(['', '0.0.0.0'].includes(crl.active) && ['', '0.0.0.0'].includes(pki.active), 'Chromium has no version loaded');
}
if (phase === 'off') check(last.lastCheck === 0, 'no check without an update server');
if (phase === 'tampered') {
  check(/not signed by the component's key \(bad signature\)/.test(crl.error), 'changed CRLSet byte: refused by the signature check', crl.error);
  check(/not signed by the component's key \(signed for another component\)/.test(pki.error),
    'another component\'s file under the PKI Metadata ID: refused', pki.error);
}
if (phase === 'install') {
  check(crl.installed === '10990' && pki.installed === '1863', 'installed versions on disk: CRLSet 10990, PKI Metadata 1863',
    `${crl.installed} / ${pki.installed}`);
  check(crl.active === '0.0.0.0' && pki.active === '0.0.0.0',
    'Chromium registered both components (nothing loaded yet in this run)', `${crl.active} / ${pki.active}`);
  check(last.lastError === '', 'check without errors', last.lastError);
}
if (phase === 'current') {
  check(crl.active === '10990' && pki.active === '1863',
    'Chromium loaded CRLSet 10990 and PKI Metadata 1863 at start (CefComponentUpdater)', `${crl.active} / ${pki.active}`);
}
// Browsing still works after the check.
check(await navigate(PAGE, 'certdata page'), 'a loopback page still loads');
if (Number(hold) > 0) await sleep(Number(hold) * 1000);
ws.close();
server.close();
process.exit(failed ? 1 : 0);
