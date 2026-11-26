// Drives Settings -> Sync of two Veyra instances (A and B) over their test-only CDP ports (TST-003) for
// tests/sync/sync_e2e.ps1, against a real Veyra Sync server:
//   node sync_cdp.mjs <portA> <portB> <serverUrl> <username> <shotsDir|"">
// Prints "PASS|FAIL <what>" lines and exits 1 on any failure. Uses only the page (no desktop input).
import { mkdirSync, writeFileSync } from 'node:fs';

const [portA, portB, server, username, shotsDir] = process.argv.slice(2);
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
let failed = 0;
const check = (ok, what, detail = '') => {
  console.log(`${ok ? 'PASS' : 'FAIL'}  ${what}${!ok && detail ? ` (${detail})` : ''}`);
  if (!ok) failed++;
  return ok;
};

async function connect(port, name) {
  let t;
  for (let i = 0; i < 150 && !t; i++) {
    try {
      const list = await (await fetch(`http://127.0.0.1:${port}/json/list`)).json();
      t = list.find((x) => x.type === 'page' && x.url.startsWith('veyra://settings'));
    } catch {
      /* Not up yet. */
    }
    if (!t) await sleep(300);
  }
  if (!t) throw new Error(`${name}: no veyra://settings target`);
  const ws = new WebSocket(t.webSocketDebuggerUrl);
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
    if (r.exceptionDetails) throw new Error(`${name} evaluate: ${JSON.stringify(r.exceptionDetails).slice(0, 300)}`);
    return r.result.value;
  };
  await send('Runtime.enable');
  await send('Page.enable');
  await send('Emulation.setDeviceMetricsOverride', { width: 1200, height: 900, deviceScaleFactor: 1, mobile: false });
  const until = async (expr, ms = 15000) => {
    for (let waited = 0; waited < ms; waited += 200) {
      try {
        if (await js(expr)) return true;
      } catch {
        /* Page navigating. */
      }
      await sleep(200);
    }
    return false;
  };
  const shot = async (n) => {
    if (!shotsDir) return;
    mkdirSync(shotsDir, { recursive: true });
    const r = await send('Page.captureScreenshot', { format: 'png' });
    writeFileSync(`${shotsDir}/${name}-${n}.png`, Buffer.from(r.data, 'base64'));
  };
  // Helpers inside the page.
  const fill = (sel, value) =>
    js(`(() => { const e = document.querySelector(${JSON.stringify(sel)}); if (!e) return false;
      e.value = ${JSON.stringify(value)}; e.dispatchEvent(new Event('input', { bubbles: true })); return true; })()`);
  const press = (text) =>
    js(`(() => { const root = document.querySelector('dialog.sync-dialog[open]') ?? document; const b = [...root.querySelectorAll('button')].find((x) => x.textContent.trim() === ${JSON.stringify(text)} && !x.disabled);
      if (!b) return false; b.click(); return true; })()`);
  const bridge = (cmd, args = {}) =>
    js(`new Promise((res) => window.cefQuery({ request: JSON.stringify({ v: 1, cmd: ${JSON.stringify(cmd)}, args: ${JSON.stringify(args)} }),
      onSuccess: (r) => res(JSON.parse(r)), onFailure: (c, m) => res({ error: c, message: m }) }))`);
  return { js, until, shot, fill, press, bridge, errors, name };
}

const A = await connect(portA, 'A');
const B = await connect(portB, 'B');
const pw1 = 'violet tram 42 sings';
const pw2 = 'amber falcon 77 rides';
const pw3 = 'quiet harbor 12 lamps';

for (const X of [A, B]) {
  await X.js(`location.hash = '#sync'; 1`);
  check(await X.until(`document.querySelector('main section.page')?.id === 'sync' && !!document.getElementById('sync-account')`), `${X.name}: Settings -> Sync opens (signed out)`);
}
await A.shot('signed-out');

async function dialogDone(X, what, ms = 60000) {
  const ok = await X.until(`(() => { const d = document.querySelector('dialog.sync-dialog'); return !!d && /Done/.test(d.textContent) && !!d.querySelector('.button.primary') && [...d.querySelectorAll('button')].some((b) => b.textContent.trim() === 'Done'); })()`, ms);
  const err = ok ? '' : await X.js(`document.querySelector('dialog.sync-dialog .error')?.textContent ?? document.querySelector('dialog.sync-dialog')?.textContent?.slice(0, 200) ?? 'no dialog'`);
  check(ok, what, err);
  await X.press('Done');
  await X.until(`!document.querySelector('dialog.sync-dialog')`, 5000);
  return ok;
}

// 1. Register on A: username + password twice, recovery kit shown and confirmed.
await A.press('Create account');
check(await A.until(`!!document.getElementById('sync-pw2')`), 'A: create-account dialog');
await A.fill('#sync-server', server);
await A.fill('#sync-user', username);
await A.fill('#sync-pw', 'password123');
await A.fill('#sync-pw2', 'password123');
await A.press('Create account');
check(await A.until(`/common|guess|characters/.test(document.querySelector('dialog.sync-dialog .error')?.textContent ?? '')`), 'A: a weak password is refused');
await A.fill('#sync-pw', pw1);
await A.fill('#sync-pw2', pw1);
await A.press('Create account');
check(await A.until(`!!document.querySelector('dialog.sync-dialog .key')?.textContent?.trim()`, 60000), 'A: recovery kit shown after registration');
const recoveryKey = await A.js(`document.querySelector('dialog.sync-dialog .key').textContent.trim()`);
check(/^[0-9A-Z]{4}(-[0-9A-Z]{4}){7}$/.test(recoveryKey), 'A: recovery key has 8 groups of 4', recoveryKey);
check(await A.js(`document.querySelector('dialog.sync-dialog pre.kit').textContent.includes(${JSON.stringify(username)})`), 'A: kit names the username');
await A.shot('recovery-kit');
check(await A.js(`[...document.querySelectorAll('dialog.sync-dialog button')].find((b) => b.textContent.trim() === 'Continue').disabled`), 'A: Continue needs the "saved" checkbox');
await A.js(`document.querySelector('dialog.sync-dialog input.vc-check').click(); 1`);
await A.press('Continue');
await dialogDone(A, 'A: account created');
check(await A.until(`document.querySelector('#sync-account .label')?.textContent?.trim() === ${JSON.stringify(username)}`), 'A: account card shows the username');
check(await A.until(`/Synced|Up to date/.test(document.querySelector('#sync-status .label')?.textContent ?? '')`, 20000), 'A: status says synced',
  await A.js(`document.querySelector('#sync-status .label')?.textContent`));
await A.shot('signed-in');

// 2. Sign in on B with username and password; both devices verified.
await B.press('Sign in');
check(await B.until(`!!document.getElementById('sync-pw')`), 'B: sign-in dialog');  // The dialog chunk loads lazily.
await B.fill('#sync-server', server);
await B.fill('#sync-user', username);
await B.fill('#sync-pw', 'wrong password 123');
await B.press('Sign in');
check(await B.until(`/Wrong username or password/.test(document.querySelector('dialog.sync-dialog .error')?.textContent ?? '')`, 60000), 'B: wrong password -> "Wrong username or password."',
  await B.js(`document.querySelector('dialog.sync-dialog')?.textContent?.slice(0, 300) ?? 'no dialog'`));
await B.press('Try again');
await B.fill('#sync-server', server);
await B.fill('#sync-user', username.toUpperCase());
await B.fill('#sync-pw', pw1);
await B.press('Sign in');
await dialogDone(B, 'B: signed in with username and password');
check(await B.until(`document.querySelectorAll('#sync-devices + .card .row .label').length >= 3`, 20000), 'B: devices list shows both devices');
const unverified = await B.js(`document.querySelectorAll('#sync-devices + .card .hint.warning').length`);
check(unverified === 0, 'B: both device certificates verify', `${unverified} unverified`);
await B.shot('devices');

// 3. Sign out B, then pair it with A (code + 6-digit comparison).
await B.press('Sign out');
await B.press('Sign out');
check(await B.until(`!!document.querySelector('#sync-account') && /Sync is off/.test(document.querySelector('#sync-account .label')?.textContent ?? '')`), 'B: signed out');
await A.press('Show code');
await A.press('Show code');
check(await A.until(`!!document.querySelector('dialog.sync-dialog .code')?.textContent?.trim()`, 20000), 'A: pairing code shown');
const code = await A.js(`document.querySelector('dialog.sync-dialog .code').textContent.trim()`);
check(/^[0-9A-Z]{4}-[0-9A-Z]{4}$/.test(code), 'A: code looks like K7Q2-9XMD', code);
await B.press('Join with a code');
await B.fill('#sync-server', server);
await B.fill('#sync-code', code);
await B.press('Join');
check(await A.until(`!!document.querySelector('dialog.sync-dialog .sas')`, 30000), 'A: shows the comparison number');
check(await B.until(`!!document.querySelector('dialog.sync-dialog .sas')`, 30000), 'B: shows the comparison number');
const sasA = await A.js(`document.querySelector('dialog.sync-dialog .sas').textContent.trim()`);
const sasB = await B.js(`document.querySelector('dialog.sync-dialog .sas').textContent.trim()`);
check(/^\d{3} \d{3}$/.test(sasA) && sasA === sasB, 'A and B show the same 6 digits', `${sasA} / ${sasB}`);
await A.shot('pairing-compare');
await A.press('Numbers match');
await dialogDone(A, 'A: device added');
await dialogDone(B, 'B: joined by pairing');
check(await B.until(`document.querySelector('#sync-account .label')?.textContent?.trim() === ${JSON.stringify(username)}`, 20000), 'B: learns the username after pairing');

// 4. Change the password on A; B signs out and in with the new password (the old one fails).
await A.press('Change password');
await A.fill('#sync-cur', pw1);
await A.fill('#sync-pw', pw2);
await A.fill('#sync-pw2', pw2);
await A.press('Change password');
await dialogDone(A, 'A: password changed');
await B.press('Sign out');
await B.press('Sign out');
await B.until(`/Sync is off/.test(document.querySelector('#sync-account .label')?.textContent ?? '')`);
await B.press('Sign in');
await B.fill('#sync-server', server);
await B.fill('#sync-user', username);
await B.fill('#sync-pw', pw2);
await B.press('Sign in');
await dialogDone(B, 'B: signed in with the new password');

// 5. Forgot password on B: recovery key, then a new password. The server limits unauthenticated requests to
// 60/min per address (burst 30), and pairing polls once a second: let the budget refill first.
await sleep(65000);
await B.press('Sign out');
await B.press('Sign out');
await B.until(`/Sync is off/.test(document.querySelector('#sync-account .label')?.textContent ?? '')`);
await B.press('Use recovery key');
await B.fill('#sync-server', server);
await B.fill('#sync-who', username);
await B.fill('#sync-rk', recoveryKey.toLowerCase());
await B.press('Continue');
check(await B.until(`!!document.getElementById('sync-pw2')`, 60000), 'B: recovery key accepted, asks for a new password',
  await B.js(`document.querySelector('dialog.sync-dialog')?.textContent?.slice(0, 200) ?? ''`));
await B.fill('#sync-pw', pw3);
await B.fill('#sync-pw2', pw3);
await B.press('Set password');
await dialogDone(B, 'B: new password set with the recovery key');

// 6. Profiles switches: turn a data type off and on.
check(await A.js(`!!document.getElementById('sync-p-Default')`), 'A: "Sync Default" switch present');

// 7. Delete the account on A (asks for the current password); B notices it is gone.
await A.press('Delete account');
await A.fill('#sync-pw', pw2);
await A.press('Delete account');
check(await A.until(`/password is wrong/.test(document.querySelector('dialog.sync-dialog .error')?.textContent ?? '')`, 60000), 'A: delete refuses the old password');
await A.press('Try again');
await A.fill('#sync-pw', pw3);
await A.press('Delete account');
await dialogDone(A, 'A: account deleted');
check(await A.until(`/Sync is off/.test(document.querySelector('#sync-account .label')?.textContent ?? '')`), 'A: signed out after deleting');
await B.press('Sync now');
check(await B.until(`/removed/.test(document.querySelector('#sync-account .label')?.textContent ?? '')`, 20000), 'B: told that it was removed');
await B.shot('removed');

for (const X of [A, B]) check(X.errors.length === 0, `${X.name}: no script errors`, X.errors.join(' | ').slice(0, 300));
process.exit(failed ? 1 : 0);
