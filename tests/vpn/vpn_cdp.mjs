// Drives Veyra's VPN (VPN-001..VPN-012) over the test-only CDP port for tests/vpn/vpn_e2e.ps1 and vpn_e2e_mac.sh:
//   node vpn_cdp.mjs <cdp port> <stub|real> <work dir> [shots dir] [testpeer path]
// stub: Veyra runs with --veyra-vpn-engine-test=<stub engine> (tests/vpn/stub_engine.rs: the engine protocol and a
//   plain SOCKS5 that maps *.vpntest to 127.0.0.1 and logs every CONNECT to <work dir>/stub.log; <work dir>/stub.ctl
//   saying "fail" makes every engine start fail).
// real: the bundled veyra-vpn and its test peer (`veyra-vpn-testpeer serve`, a WireGuard server on 127.0.0.1 whose
//   tunnel side forwards other destinations to 127.0.0.1:<same port> and answers *.vpn.test, docs/bridge/vpn_engine.md).
// A local HTTP server on 127.0.0.1:P is the "web". Names that only the proxy side can resolve (site.vpntest / site.example)
// prove that pages and DNS went through the tunnel. Prints PASS/FAIL lines and a LEAK summary; exits 1 on a failure.
import { spawn } from 'node:child_process';
import { createServer } from 'node:http';
import { mkdirSync, readFileSync, writeFileSync, existsSync } from 'node:fs';
import { join } from 'node:path';
import { randomBytes } from 'node:crypto';

const [port, mode, workDir, shotsArg = '', peerPath = ''] = process.argv.slice(2);
const shotsDir = shotsArg === '-' ? '' : shotsArg;
const real = mode === 'real';
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
let failed = 0;
// A crash or hang of Veyra must end the run, not stall it.
setTimeout(() => {
  console.log('FAIL  the whole run took over 8 minutes (Veyra hung or exited)');
  process.exit(1);
}, 8 * 60 * 1000).unref();
const leaks = [];
const check = (ok, what, detail = '') => {
  console.log(`${ok ? 'PASS' : 'FAIL'}  ${what}${detail ? ` (${String(detail).slice(0, 300)})` : ''}`);
  if (!ok) failed++;
  return ok;
};
const leak = (ok, what) => {
  leaks.push(`${ok ? 'PASS' : 'FAIL'}  ${what}`);
  return check(ok, `[leak] ${what}`);
};

// ------------------------------------------------------------------ the local "web"
const hits = [];
const server = createServer((req, res) => {
  hits.push({ host: req.headers.host ?? '', url: req.url, from: req.socket.remoteAddress });
  if (req.url?.startsWith('/webrtc')) {
    res.writeHead(200, { 'content-type': 'text/html' });
    res.end(`<!doctype html><title>webrtc</title><pre id=c></pre><script>
      window.cands = []; window.done = false;
      const pc = new RTCPeerConnection({ iceServers: [{ urls: 'stun:127.0.0.1:3478' }] });
      pc.createDataChannel('x');
      pc.onicecandidate = (e) => { if (e.candidate) cands.push(e.candidate.candidate); else done = true; };
      pc.createOffer().then((o) => pc.setLocalDescription(o));
      setTimeout(() => (done = true), 4000);
    </script>`);
    return;
  }
  res.writeHead(200, { 'content-type': 'text/html' });
  res.end(`<!doctype html><title>vpn-ok</title><p id=ok>VPN-OK host=${req.headers.host}</p>`);
});
await new Promise((r) => server.listen(0, '127.0.0.1', r));
const P = server.address().port;
const hitsFor = (host) => hits.filter((h) => h.host.split(':')[0] === host).length;

// ------------------------------------------------------------------ CDP
async function targets() {
  return (await fetch(`http://127.0.0.1:${port}/json/list`)).json();
}
async function connect(wsUrl) {
  const ws = new WebSocket(wsUrl);
  await new Promise((res, rej) => ((ws.onopen = res), (ws.onerror = rej)));
  let seq = 0;
  const pending = new Map();
  ws.onclose = () => {
    for (const p of pending.values()) p.rej(new Error('CDP connection closed (Veyra exited?)'));
    pending.clear();
  };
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
      if (ws.readyState !== WebSocket.OPEN) return rej(new Error('CDP connection closed (Veyra exited?)'));
      const timer = setTimeout(() => {
        pending.delete(id);
        rej(new Error(`${method}: no answer in 30 s`));
      }, 30000);
      pending.set(id, { res: (v) => (clearTimeout(timer), res(v)), rej: (e) => (clearTimeout(timer), rej(e)) });
      ws.send(JSON.stringify({ id, method, params }));
    });
  const js = async (expression) => {
    const r = await send('Runtime.evaluate', { expression, awaitPromise: true, returnByValue: true });
    if (r.exceptionDetails) throw new Error(JSON.stringify(r.exceptionDetails).slice(0, 300));
    return r.result.value;
  };
  return { ws, send, js, close: () => ws.close() };
}
async function waitTarget(pred, ms = 20000) {
  for (let waited = 0; waited < ms; waited += 250) {
    try {
      const t = (await targets()).find(pred);
      if (t) return t;
    } catch {
      /* not up */
    }
    await sleep(250);
  }
  return null;
}
const bridgeExpr = (cmd, args) =>
  `new Promise((res) => window.cefQuery({ request: JSON.stringify({ v: 1, cmd: ${JSON.stringify(cmd)}, args: ${JSON.stringify(args)} }),
    persistent: false, onSuccess: (r) => res({ ok: true, r }), onFailure: (c, m) => res({ ok: false, c, m }) }))`;

const sidebarT = await waitTarget((x) => x.type === 'page' && x.url.startsWith('veyra://ui/'), 45000);
if (!sidebarT) {
  console.log('FAIL  sidebar target');
  process.exit(1);
}
const sidebar = await connect(sidebarT.webSocketDebuggerUrl);
// The bridge appears once the sidebar's page has loaded.
for (let i = 0; i < 100 && !(await sidebar.js(`typeof window.cefQuery === 'function'`).catch(() => false)); i++) await sleep(200);
async function call(cmd, args = {}, via = sidebar) {
  const r = await via.js(bridgeExpr(cmd, args));
  if (!r.ok) throw new Error(`${cmd}: ${r.c} ${r.m}`);
  try {
    return JSON.parse(r.r);
  } catch {
    return r.r;
  }
}
const status = () => call('vpn.status');
async function until(fn, ms = 15000, step = 200) {
  for (let waited = 0; waited < ms; waited += step) {
    try {
      const v = await fn();
      if (v) return v;
    } catch {
      /* retry */
    }
    await sleep(step);
  }
  return null;
}

// The test tab: one tab reused for every navigation; its target is found again after each (error pages may swap it).
let tabId = 0;
async function tabTarget() {
  const list = await targets();
  const tabs = list.filter((x) => x.type === 'page' && !x.url.startsWith('veyra://ui/') && !x.url.startsWith('devtools://'));
  return tabs;
}
async function openTab(url) {
  const before = new Set((await tabTarget()).map((t) => t.id));
  await call('tabs.new', { url });
  // Match the address too: Veyra creates some pages of its own lazily (veyra://wheel/).
  const want = url.split('#')[0];
  const t = await until(async () => (await tabTarget()).find((x) => !before.has(x.id) && x.url.startsWith(want)), 15000);
  return t?.id ?? null;
}
async function inTab(id, expr) {
  const t = (await targets()).find((x) => x.id === id);
  if (!t) throw new Error('tab gone');
  const c = await connect(t.webSocketDebuggerUrl);
  try {
    return await c.js(expr);
  } finally {
    c.close();
  }
}
async function navigate(id, url) {
  const t = (await targets()).find((x) => x.id === id);
  const c = await connect(t.webSocketDebuggerUrl);
  try {
    await c.send('Page.navigate', { url });
  } finally {
    c.close();
  }
}
const tabUrl = async (id) => (await targets()).find((x) => x.id === id)?.url ?? '';
async function loaded(id, text, ms = 15000) {
  return until(async () => {
    const t = await inTab(id, `document.readyState === 'complete' && (document.getElementById('ok')?.textContent ?? '')`);
    return t && t.includes(text) ? t : null;
  }, ms);
}
async function shot(c, name, clip) {
  if (!shotsDir) return;
  mkdirSync(shotsDir, { recursive: true });
  const r = await c.send('Page.captureScreenshot', clip ? { format: 'png', clip: { ...clip, scale: 1 } } : { format: 'png' });
  writeFileSync(join(shotsDir, `${name}.png`), Buffer.from(r.data, 'base64'));
  console.log(`shot  ${join(shotsDir, name)}.png`);
}

// ------------------------------------------------------------------ the location
let peer = null;
let confText;
let siteHost;
if (real) {
  peer = spawn(peerPath, ['serve', '--listen', '127.0.0.1:0', '--forward', 'loopback'], { stdio: ['pipe', 'pipe', 'inherit'] });
  const lines = [];
  let buf = '';
  peer.stdout.on('data', (d) => {
    buf += d;
    let i;
    while ((i = buf.indexOf('\n')) >= 0) {
      lines.push(buf.slice(0, i));
      buf = buf.slice(i + 1);
    }
  });
  const hello = await until(async () => lines.map((l) => JSON.parse(l)).find((e) => e.ev === 'listening'), 15000);
  if (!check(!!hello, 'test peer listening', peerPath)) process.exit(1);
  confText = hello.conf;
  siteHost = 'site.example';
  process.on('exit', () => peer.kill());
} else {
  const key = () => randomBytes(32).toString('base64');
  confText = `[Interface]\nPrivateKey = ${key()}\nAddress = 10.64.1.2/32\nDNS = 10.64.0.1\n\n[Peer]\nPublicKey = ${key()}\nAllowedIPs = 0.0.0.0/0, ::/0\nEndpoint = 127.0.0.1:51820\n`;
  siteHost = 'site.vpntest';
}
const stubLog = join(workDir, 'stub.log');
const stubCtl = join(workDir, 'stub.ctl');
const connects = (host) =>
  existsSync(stubLog) ? readFileSync(stubLog, 'utf8').split('\n').filter((l) => l.startsWith(`CONNECT ${host}:`)).length : 0;

let s = await status();
check(s.available === true, 'engine available', JSON.stringify(s).slice(0, 200));
check(s.count === 0 && s.enabled === false, 'fresh profile: no locations, off');
const webrtcBefore = s.debug?.normalWebrtc ?? '';

// Import: a provider-named file, a broken one, then the same file again.
let imp = await call('vpn.import', { files: [{ name: 'se-sto-wg-001.conf', text: confText }, { name: 'broken.conf', text: '[Interface]\nPrivateKey = nope\n' }] });
check(imp.added === 1, 'import adds the good file', JSON.stringify(imp).slice(0, 300));
const loc = imp.results?.[0]?.location;
check(loc?.country === 'SE' && loc?.city === 'Stockholm' && loc?.name === 'Stockholm 001', 'country and city from the file name', JSON.stringify(loc));
check(imp.results?.[1]?.ok === false && /key/i.test(imp.results?.[1]?.error ?? ''), 'broken file refused with a reason', imp.results?.[1]?.error);
check(!JSON.stringify(imp).includes(confText.match(/PrivateKey = (\S+)/)[1]), 'the private key is never sent back');
const dup = await call('vpn.import', { files: [{ name: 'again.conf', text: confText }] });
check(dup.added === 0 && /Already/.test(dup.results?.[0]?.error ?? ''), 'duplicate refused');
const list = await call('vpn.list');
check(!JSON.stringify(list).includes(confText.match(/PrivateKey = (\S+)/)[1]), 'vpn.list has no key');

// Before: direct.
const tab = await openTab(`http://127.0.0.1:${P}/`);
check(!!tab && !!(await loaded(tab, 'VPN-OK')), 'baseline page loads directly');

// On.
s = await call('vpn.set', { enabled: true });
s = await until(async () => ((s = await status()).normal.state === 'connected' ? s : null), real ? 20000 : 10000);
check(!!s, 'connected', JSON.stringify(s?.normal ?? (await status()).normal));
s = await status();
const enginePort = s.debug?.[`port_${loc.id}`];
check(s.debug?.normalProxy === `socks5://127.0.0.1:${enginePort}`, 'profile proxy points at the engine', JSON.stringify(s.debug));
leak(s.debug?.normalWebrtc === 'disable_non_proxied_udp', 'WebRTC: non-proxied UDP disabled while on');

// Pages and DNS through the tunnel.
await navigate(tab, `http://${siteHost}:${P}/`);
leak(!!(await loaded(tab, `VPN-OK host=${siteHost}`)), `a name only the tunnel side can resolve loads (${siteHost}): page + DNS through the tunnel`);
if (!real) leak(connects(siteHost) > 0, 'the proxy got the host name (remote DNS)');
if (real) {
  await navigate(tab, 'http://peer.vpn.test/ip');
  const ip = await until(async () => inTab(tab, `document.body?.innerText ?? ''`).then((t) => (t.includes('10.77.0.2') ? t : null)), 15000);
  leak(!!ip, 'the site sees the tunnel address (10.77.0.2)');
  await navigate(tab, 'http://peer.vpn.test/dns-log');
  const dns = await until(async () => inTab(tab, `document.body?.innerText ?? ''`).then((t) => (t.includes(siteHost) ? t : null)), 15000);
  leak(!!dns, 'DNS questions were asked inside the tunnel (test peer dns-log)');
}

// The engine accepts only Veyra (its parent and the parent's same-exe / same-.app children). Pages above went through
// Chromium's network service process, so it was accepted; the engine never reported a refused local program.
if (real) {
  s = await status();
  leak(s.debug?.[`rejected_${loc.id}`] === 0, 'the engine accepted Chromium\'s network service (no client_rejected)');
}

// Bypass: loopback stays direct.
const beforeLoop = connects('127.0.0.1');
const loopHits = hits.length;
await navigate(tab, `http://127.0.0.1:${P}/?bypass=1`);
check(!!(await loaded(tab, 'VPN-OK')), 'loopback page loads');
if (!real) check(connects('127.0.0.1') === beforeLoop, 'loopback went direct (not through the proxy)');
check(hits.slice(loopHits).some((h) => h.url.includes('bypass=1') && h.from === '127.0.0.1'), 'loopback hit seen');

// WebRTC: no local candidates.
await navigate(tab, `http://${siteHost}:${P}/webrtc`);
const cands = await until(async () => inTab(tab, `window.done ? JSON.stringify(window.cands) : ''`), 15000);
const parsed = cands ? JSON.parse(cands) : null;
leak(Array.isArray(parsed) && !parsed.some((c) => / typ (host|srflx) /.test(c) && / udp /i.test(c)), `WebRTC gathers no UDP host/srflx candidates (${cands})`);

// Own bypass entry: goes direct (its name does not resolve outside the tunnel side, so it fails as a DNS error).
const bp = await call('vpn.setBypass', { entries: ['direct.vpntest', 'https://bad/'] });
check(bp.entries?.length === 1 && bp.rejected?.length === 1, 'bypass entry kept, bad one rejected', JSON.stringify(bp));
s = await status();
await navigate(tab, `http://direct.vpntest:${P}/`);
const directErr = await until(async () => ((await tabUrl(tab)).startsWith('veyra://error/') ? tabUrl(tab) : null), 15000);
check(!!directErr && /kind=dns/.test(directErr), 'own bypass entry went direct (DNS error, not the VPN)', directErr);
if (!real) check(connects('direct.vpntest') === 0, 'the bypassed name never reached the proxy');
await call('vpn.setBypass', { entries: [] });

// Kill switch.
if (real) {
  peer.stdin.write('{"cmd":"pause"}\n');
  // The engine calls the tunnel down once a handshake has been outstanding for 10 s. Without a reason to handshake
  // that can take up to a rekey interval (~2 min); a network change makes it handshake at once. This runs the path
  // net_watch takes on a Wi-Fi switch or wake (network_changed to every engine).
  await sleep(1000); // the peer reads its stdin on its own schedule: make sure it drops packets first
  await call('vpn.testNetworkChanged');
  const down = await until(async () => ((await status()).normal.state === 'reconnecting' ? true : null), 30000, 500);
  check(!!down, 'network_changed sent: the dead tunnel is noticed within 30 s (reconnecting)', down ? '' : JSON.stringify((await status()).normal));
} else {
  writeFileSync(stubCtl, 'fail');
  const pid = (await status()).debug?.[`pid_${loc.id}`];
  check(pid > 0, 'engine pid known', pid);
  try {
    process.kill(pid);
  } catch (e) {
    check(false, 'kill the engine', e.message);
  }
  const down = await until(async () => ((await status()).normal.state === 'reconnecting' ? true : null), 10000);
  check(!!down, 'engine death noticed (reconnecting)');
  s = await status();
  leak(s.debug?.normalProxy === `socks5://127.0.0.1:${s.debug?.refuserPort}`, 'with no engine the proxy is the refuser port (never direct)');
}
const killHits = hits.length;
await navigate(tab, `http://203.0.113.7:${P}/?kill=2`);
const vpnPage2 = await until(async () => ((await tabUrl(tab)).includes('kind=vpn') && (await tabUrl(tab)).includes('203.0.113.7') ? true : null), 20000);
leak(!!vpnPage2, 'kill switch: an IP address is held back', await tabUrl(tab));
await navigate(tab, `http://${siteHost}:${P}/?kill=1`);
const vpnPage = await until(async () => ((await tabUrl(tab)).includes('kind=vpn') && decodeURIComponent(await tabUrl(tab)).includes('kill=1') ? tabUrl(tab) : null), 20000);
leak(!!vpnPage, 'kill switch: a name is held back (the tab shows the VPN page)', await tabUrl(tab));
leak(!hits.slice(killHits).some((h) => h.url.includes('kill=')), 'nothing reached the site while the tunnel was down');
const heading = await until(async () => inTab(tab, `document.querySelector('h1')?.textContent ?? ''`), 5000);
check(/VPN/.test(heading ?? ''), 'VPN page heading', heading);
if (shotsDir) {
  const t = (await targets()).find((x) => x.id === tab);
  const c = await connect(t.webSocketDebuggerUrl);
  await shot(c, `${mode}-killswitch-page`);
  c.close();
}

// Recovery: the page reloads by itself.
if (real) peer.stdin.write('{"cmd":"resume"}\n');
else writeFileSync(stubCtl, '');
await call('vpn.reconnect');
const back = await until(async () => ((await status()).normal.state === 'connected' ? true : null), 40000, 500);
check(!!back, 'connected again');
const reloaded = await loaded(tab, `VPN-OK host=${siteHost}`, 20000);
check(!!reloaded, 'the VPN page loaded the address again by itself', await tabUrl(tab));

// Private windows.
await call('window.newPrivate');
const privSidebarT = await waitTarget(
  (x) => x.type === 'page' && x.url.startsWith('veyra://ui/') && x.id !== sidebarT.id,
  20000,
);
check(!!privSidebarT, 'private window opened');
await sleep(1500);
s = await status();
check(s.debug?.privateMode === 'direct' && s.debug?.privateProxy === '', 'scope "normal windows": private windows go direct (explicit)', JSON.stringify(s.debug));
s = await call('vpn.set', { scope: 'private' });
await until(async () => (await status()).private.state === 'connected', 15000);
s = await status();
leak(s.debug?.privateProxy?.startsWith('socks5://127.0.0.1:') && s.debug?.normalProxy === '' && s.debug?.globalProxy === '', 'scope "private windows": only the private context has the proxy (no write-through to the profile)', JSON.stringify(s.debug));
if (privSidebarT) {
  const priv = await connect(privSidebarT.webSocketDebuggerUrl);
  const ps = await call('vpn.status', {}, priv);
  check(ps.here === 'private' && ps.private.on === true, 'private window sees its own target', JSON.stringify(ps.private));
  const before = new Set((await tabTarget()).map((t) => t.id));
  await call('tabs.new', { url: `http://${siteHost}:${P}/?private=1` }, priv);
  const pt = await until(async () => (await tabTarget()).find((x) => !before.has(x.id) && x.url.includes('private=1')), 15000);
  leak(!!pt && !!(await loaded(pt.id, `VPN-OK host=${siteHost}`)), 'a private tab goes through the tunnel');
  priv.close();
}
s = await call('vpn.set', { scope: 'all' });
s = await status();
check(s.debug?.normalProxy?.startsWith('socks5://') && s.debug?.privateProxy?.startsWith('socks5://'), 'scope "both": both contexts', JSON.stringify(s.debug));
await call('vpn.set', { scope: 'normal' });

// Screenshots: Settings and the sidebar popover, light and dark.
if (shotsDir) {
  const st = await openTab('veyra://settings/#vpn');
  await sleep(1500);
  const t = (await targets()).find((x) => x.id === st);
  const c = await connect(t.webSocketDebuggerUrl);
  await c.send('Emulation.setDeviceMetricsOverride', { width: 1100, height: 1400, deviceScaleFactor: 1, mobile: false });
  for (const theme of ['light', 'dark']) {
    await c.js(bridgeExpr('settings.set', { key: 'appearance.theme', value: theme }));
    await sleep(900);
    await shot(c, `${mode}-settings-${theme}`);
    await sidebar.js(`document.querySelector('.vpn-badge')?.click()`);
    await sleep(700);
    await shot(sidebar, `${mode}-sidebar-popover-${theme}`);
    await sidebar.js(`document.querySelector('.vpn-badge')?.click()`);
    await sleep(300);
  }
  await c.js(bridgeExpr('settings.set', { key: 'appearance.theme', value: 'system' }));
  c.close();
}

// Off: everything back.
await call('vpn.set', { enabled: false });
s = await until(async () => ((s = await status()).debug?.normalProxy === '' ? s : null), 5000);
check(!!s, 'off: the proxy is gone', JSON.stringify((await status()).debug));
s = await status();
leak(s.debug?.normalWebrtc === webrtcBefore, `off: the Privacy WebRTC choice is back (${webrtcBefore})`);
await navigate(tab, `http://127.0.0.1:${P}/?off=1`);
check(!!(await loaded(tab, 'VPN-OK')), 'off: pages load directly');

// Remove: keys gone.
const rem = await call('vpn.remove', { id: loc.id });
check(rem.locations?.length === 0, 'location removed');

console.log('--- leak checks ---');
for (const l of leaks) console.log(l);
console.log(failed ? `VPN e2e (${mode}): FAIL (${failed})` : `VPN e2e (${mode}): PASS`);
sidebar.close();
server.close();
if (peer) peer.kill();
process.exit(failed ? 1 : 0);
