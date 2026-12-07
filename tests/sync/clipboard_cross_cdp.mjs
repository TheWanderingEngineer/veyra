// Cross-machine phase of tests/sync/clipboard_cross_e2e.ps1 (SYNC-019): Veyra on this PC (device P) and on the Mac
// (device M, its test-only CDP port reached through an ssh tunnel), both on their real system clipboards. P registers
// a throwaway account, M signs in; text and links copied in a web page of one (document.execCommand('copy') with a
// CDP user gesture: a copy made in Veyra, no desktop input) land on the other's system clipboard; an image copied with
// the async clipboard API (a loopback page, a secure context) goes both ways; latency is printed as LATENCY lines.
//   node clipboard_cross_cdp.mjs <portP> <portM> <serverUrl> <username> <macSsh> <macPagePort> <macApp>
// On the Mac, Veyra is made the active app first (open -a; a launch from ssh may leave it in the background), as it is
// when the user copies in it.
// Reads the PC clipboard with PowerShell and the Mac clipboard with pbpaste / osascript over ssh (read only).
import { createServer } from 'node:http';
import { execFileSync } from 'node:child_process';
import { randomBytes } from 'node:crypto';

const [portP, portM, server, username, macSsh, macPagePort, macApp] = process.argv.slice(2);
const base = server.replace(/\/$/, '');
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
let failed = 0;
const check = (ok, what, detail = '') => {
  console.log(`${ok ? 'PASS' : 'FAIL'}  ${what}${!ok && detail ? ` (${detail})` : ''}`);
  if (!ok) failed++;
  return ok;
};

// A loopback page on this PC (secure context: the async clipboard API works there).
const page = `<!doctype html><title>clip</title><canvas id=c width=320 height=200></canvas><script>
const g = document.getElementById('c').getContext('2d');
for (let i = 0; i < 20; i++) { g.fillStyle = 'hsl(' + i * 18 + ' 70% 55%)'; g.fillRect(i * 16, 0, 16, 200); }
</script>`;
const local = createServer((req, res) => {
  res.writeHead(200, { 'content-type': 'text/html' });
  res.end(page);
});
await new Promise((r) => local.listen(0, '127.0.0.1', r));
const localUrl = `http://127.0.0.1:${local.address().port}/`;
const macUrl = `http://127.0.0.1:${macPagePort}/`;

async function connect(port, name, pick) {
  let t;
  for (let i = 0; i < 150 && !t; i++) {
    try {
      const list = await (await fetch(`http://127.0.0.1:${port}/json/list`)).json();
      t = list.find((x) => x.type === 'page' && pick(x.url));
    } catch {
      /* Not up yet. */
    }
    if (!t) await sleep(300);
  }
  if (!t) throw new Error(`${name}: no matching page`);
  const ws = new WebSocket(t.webSocketDebuggerUrl.replace(/127\.0\.0\.1:\d+/, `127.0.0.1:${port}`));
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
  // A call that never answers (e.g. its tab was put to sleep) fails after 45 s instead of hanging the run.
  const send = (method, params = {}) =>
    new Promise((res, rej) => {
      const id = ++seq;
      const timer = setTimeout(() => pending.delete(id) && rej(new Error(`${name}: ${method} timed out`)), 45000);
      pending.set(id, { res: (v) => (clearTimeout(timer), res(v)), rej: (e) => (clearTimeout(timer), rej(e)) });
      ws.send(JSON.stringify({ id, method, params }));
    });
  const js = async (expression, userGesture = false) => {
    const r = await send('Runtime.evaluate', { expression, awaitPromise: true, returnByValue: true, userGesture });
    if (r.exceptionDetails) throw new Error(`${name}: ${JSON.stringify(r.exceptionDetails).slice(0, 300)}`);
    return r.result.value;
  };
  const call = (cmd, args = {}) =>
    js(`new Promise((res) => window.cefQuery({ request: JSON.stringify({ v: 1, cmd: ${JSON.stringify(cmd)}, args: ${JSON.stringify(args)} }),
      persistent: false, onSuccess: (r) => res(JSON.parse(r)), onFailure: (c, m) => res({ error: c, message: m }) }))`);
  const until = async (fn, ms = 30000, step = 500) => {
    for (let waited = 0; waited < ms; waited += step) {
      try {
        if (await fn()) return true;
      } catch {
        /* Navigating. */
      }
      await sleep(step);
    }
    return false;
  };
  return { send, js, call, until, name };
}
const device = async (port, name) => ({
  port,
  page: await connect(port, `${name} settings`, (u) => u.startsWith('veyra://settings')),
  side: await connect(port, `${name} sidebar`, (u) => u.startsWith('veyra://ui')),
  name,
});
const P = await device(portP, 'P');
const M = await device(portM, 'M');
const pw = 'linen harbor 64 owls';
// Tab sleeping off in both test profiles: under memory pressure the Settings tab used for bridge calls is a candidate.
for (const X of [P, M]) check(!(await X.page.call('memory.setSettings', { sleepAfter: 'off' })).error, `${X.name}: tab sleeping off`);

const status = (X) => X.page.call('sync.status');
async function flowDone(X, what, ms = 90000) {
  let last = null;
  const ok = await X.page.until(async () => {
    last = await status(X);
    return last.flow?.step === 'recovery_kit' || last.flow?.step === 'done' || last.flow?.step === 'error';
  }, ms);
  if (last?.flow?.step === 'recovery_kit') {
    await X.page.call('sync.confirmKit');
    last = await status(X);
  }
  check(ok && last?.flow?.step === 'done', what, JSON.stringify(last?.flow ?? last).slice(0, 300));
  await X.page.call('sync.dismissFlow');
}
async function idle(X, ms = 60000) {
  await X.page.call('sync.syncNow');
  return X.page.until(async () => {
    const s = await status(X);
    return s.state === 'ok' && s.pendingChanges === 0;
  }, ms);
}
const clip = (X) => X.page.call('clipshare.status');
const tag = () => randomBytes(4).toString('hex');
const median = (xs) => [...xs].sort((a, b) => a - b)[Math.floor(xs.length / 2)];

const pcText = () => execFileSync('powershell', ['-NoProfile', '-Command', '[Console]::OutputEncoding = [Text.Encoding]::UTF8; Get-Clipboard -Raw'], { encoding: 'utf8' }).replace(/\r?\n$/, '');
const pcImage = () =>
  execFileSync('powershell', ['-NoProfile', '-STA', '-Command', 'Add-Type -AssemblyName System.Windows.Forms; $i = [Windows.Forms.Clipboard]::GetImage(); if ($i) { "$($i.Width)x$($i.Height)" } else { "none" }'], { encoding: 'utf8' }).trim();
const macText = () => execFileSync('ssh', ['-o', 'BatchMode=yes', macSsh, 'LANG=en_US.UTF-8 pbpaste'], { encoding: 'utf8' });
const macActivate = async () => {
  execFileSync('ssh', ['-o', 'BatchMode=yes', macSsh, `open -a '${macApp}'`]);
  await sleep(1500);
};
// The Mac's front app (lsappinfo, read only): loginwindow while its screen is locked, when no app is active and a
// copy in Veyra cannot be told from another app's; the run then turns on "Also share copies from other apps" there.
const macFront = () => execFileSync('ssh', ['-o', 'BatchMode=yes', macSsh, 'lsappinfo info -only name $(lsappinfo front)'], { encoding: 'utf8' }).trim();
const macInfo = () => execFileSync('ssh', ['-o', 'BatchMode=yes', macSsh, "osascript -e 'clipboard info'"], { encoding: 'utf8' }).trim();

// Each device gets a web tab to copy from (the Settings tab stays for the bridge calls).
async function webTab(X, url) {
  await X.side.call('tabs.new', { url });
  const t = await connect(X.port, `${X.name} web`, (u) => u.startsWith(url));
  await t.until(() => t.js(`document.readyState === 'complete'`), 15000, 200);
  await t.send('Emulation.setFocusEmulationEnabled', { enabled: true });
  return t;
}
const copyText = (t, text) =>
  t.js(`(() => { const a = document.createElement('textarea'); a.value = ${JSON.stringify(text)}; document.body.append(a); a.select();
    const ok = document.execCommand('copy'); a.remove(); return ok; })()`, true);
const copyImage = (t) =>
  t.js(`new Promise((res) => document.getElementById('c').toBlob((b) => navigator.clipboard.write([new ClipboardItem({ 'image/png': b })]).then(() => res(true), (e) => res(String(e)))))`, true);

/** Copies on |from| and waits for |to| to apply it; ms or -1. */
async function timed(from, to, doCopy, ms = 20000) {
  const before = (await clip(to)).applied;
  const t0 = performance.now();
  const ok = await doCopy();
  if (ok !== true) return { ms: -1, why: `copy: ${ok}` };
  const got = await to.page.until(async () => (await clip(to)).applied > before, ms, 50);
  return { ms: got ? Math.round(performance.now() - t0) : -1, why: got ? '' : JSON.stringify([await clip(from), await clip(to)]) };
}

// ---------------------------------------------------------------------------------------------------- accounts
const reg = await P.page.call('sync.register', { server, username, password: pw, password2: pw });
check(!reg.error, 'P: register accepted', reg.message);
await flowDone(P, 'P: account registered');
check(await idle(P, 90000), 'P: first sync finished');
const sin = await M.page.call('sync.signIn', { server, username, password: pw });
check(!sin.error, 'M: sign-in accepted', sin.message);
await flowDone(M, 'M: signed in');
check(await idle(M, 90000), 'M: first sync finished');
check((await clip(P)).watching && (await clip(M)).watching, 'both watch their system clipboard');

const pt = await webTab(P, `${base}/healthz`);
const mt = await webTab(M, `${base}/healthz`);
await macActivate();
const front = macFront();
if (!/Veyra/.test(front)) {
  console.log(`NOTE  the Mac's front app is ${front} (screen locked?): Mac copies are shared with "other apps" on`);
  await M.page.call('clipshare.setOtherApps', { on: true });
  check((await clip(M)).otherApps === true, 'M: "Also share copies from other apps" on');
} else check(true, `the Mac's front app is Veyra (${front})`);

// ---------------------------------------------------------------------------------------------------- text
const t1 = `from the PC ${tag()} — مرحبا`;
let r = await timed(P, M, () => copyText(pt, t1));
check(r.ms >= 0, 'PC → Mac: a copy in a PC web page is applied on the Mac', r.why);
check(macText() === t1, 'the Mac\'s system clipboard holds the text (pbpaste)', macText().slice(0, 80));
check((await clip(M)).lastFrom === 'PC', 'the Mac: from "PC"');
const t2 = `from the Mac ${tag()} — 日本語`;
r = await timed(M, P, () => copyText(mt, t2));
if (r.ms < 0) console.log(`      Mac share: ${JSON.stringify(await clip(M))}`);
check(r.ms >= 0, 'Mac → PC: a copy in a Mac web page is applied on the PC', r.why);
check(pcText() === t2, 'the PC\'s system clipboard holds the text (Get-Clipboard)', pcText().slice(0, 80));
check((await clip(P)).lastFrom === 'Mac', 'the PC: from "Mac"');
const link = `https://example.org/a?b=${tag()}`;
r = await timed(P, M, () => copyText(pt, link));
check(r.ms >= 0 && macText() === link, 'PC → Mac: a link', r.why);

const pm = [];
const mp = [];
for (let i = 0; i < 5; i++) {
  pm.push((await timed(P, M, () => copyText(pt, `P${i} ${tag()}`))).ms);
  await sleep(500);
  mp.push((await timed(M, P, () => copyText(mt, `M${i} ${tag()}`))).ms);
  await sleep(500);
}
console.log(`LATENCY PC->Mac ms: ${pm.join(' ')} (median ${median(pm)})`);
console.log(`LATENCY Mac->PC ms: ${mp.join(' ')} (median ${median(mp)})`);
check(pm.every((x) => x >= 0) && mp.every((x) => x >= 0), 'all ten copies arrived');

// ---------------------------------------------------------------------------------------------------- images
const pl = await webTab(P, localUrl);
r = await timed(P, M, () => copyImage(pl), 30000);
check(r.ms >= 0, 'PC → Mac: an image', r.why);
const info = macInfo();
check(/PNGf|TIFF/.test(info), 'the Mac\'s clipboard holds an image', info.slice(0, 200));
console.log(`LATENCY image PC->Mac ms: ${r.ms}`);
const ml = await webTab(M, macUrl);
await macActivate();
r = await timed(M, P, () => copyImage(ml), 30000);
check(r.ms >= 0, 'Mac → PC: an image', r.why);
check(pcImage() === '240x160', 'the PC\'s clipboard holds the Mac\'s 240 x 160 image', pcImage());
console.log(`LATENCY image Mac->PC ms: ${r.ms}`);

// ---------------------------------------------------------------------------------------------------- clean up
const del = await P.page.call('sync.deleteAccount', { password: pw });
check(!del.error, 'P: delete accepted', del.message);
await flowDone(P, 'P: account deleted');
check(await M.page.until(async () => (await status(M)).state === 'removed', 60000), 'M: removed after the account was deleted');
local.close();
process.exit(failed ? 1 : 0);
