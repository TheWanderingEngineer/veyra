// Re-authentication before a saved password is shown or changed (OSM-004), for reauth_e2e.ps1 and reauth_e2e_mac.sh:
//   node reauth_cdp.mjs <port> <win|mac>
// Runs against a test build started with --veyra-reauth-test: the OS prompt (Windows Hello / Touch ID) is replaced by a
// stand-in whose answer the test sets (passwords.testReauth); everything around it is the real code: which commands
// ask, the reason text, the grace period and its setting, a screen lock ending the grace. The real prompts are not
// shown by any automated test. Prints "PASS|FAIL <what>"; exits 1 on any failure.
const [port, platform] = process.argv.slice(2);
const mac = platform === 'mac';
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
let failed = 0;
const check = (ok, what, detail = '') => {
  console.log(`${ok ? 'PASS' : 'FAIL'}  ${what}${detail ? ` (${detail})` : ''}`);
  if (!ok) failed++;
  return ok;
};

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
  return { js, close: () => ws.close() };
}
const until = async (fn, ms = 6000, step = 100) => {
  for (let waited = 0; waited < ms; waited += step) {
    try {
      const v = await fn();
      if (v) return v;
    } catch {
      /* Loading. */
    }
    await sleep(step);
  }
  return false;
};
const queryJs = (cmd, args) => `new Promise((res) => window.cefQuery({ request: JSON.stringify({ v: 1, cmd: ${JSON.stringify(cmd)}, args: ${JSON.stringify(args)} }),
    persistent: false, onSuccess: (r) => { try { res(JSON.parse(r)); } catch { res(r); } }, onFailure: (c, m) => res({ error: c, message: m }) }))`;

let sidebarTarget;
for (let i = 0; i < 150 && !sidebarTarget; i++) {
  sidebarTarget = (await targets()).find((x) => x.type === 'page' && x.url.startsWith('veyra://ui/'));
  if (!sidebarTarget) await sleep(300);
}
if (!check(!!sidebarTarget, 'sidebar target')) process.exit(1);
const sb = await connect(sidebarTarget);
const call = (cmd, args = {}) => sb.js(queryJs(cmd, args));

const status = await until(async () => {
  const s = await call('passwords.status');
  return s?.state === 'ok' ? s : null;
}, 15000, 200);
if (!check(!!status, 'the vault is open', JSON.stringify(status))) process.exit(1);
check(status.reauth === (mac ? 'mac' : 'windows'), 'the OS prompt is used on this platform', status.reauth);
check(status.reauthGraceMinutes === 5, 'the grace period defaults to 5 minutes', String(status.reauthGraceMinutes));
const hook = (args = {}) => call('passwords.testReauth', args);
const h0 = await hook();
if (!check(typeof h0?.prompts === 'number', 'the stand-in prompt is on (--veyra-reauth-test)', JSON.stringify(h0))) process.exit(1);

const entry = await call('passwords.add', { url: 'https://reauth.test/', username: 'tester', password: 'S3cret-pass-for-test' });
check(!!entry?.id, 'a test login was saved');

// A cancelled prompt: nothing shown.
await hook({ answer: 'cancel' });
let r = await call('passwords.reveal', { id: entry.id });
let h = await hook();
check(r?.error === 401 && h.prompts === 1, 'a cancelled prompt shows nothing (401)', JSON.stringify(r));
check(mac ? h.lastReason === 'show a saved password' : /confirm it's you to show/.test(h.lastReason), 'the prompt says why: showing a password', h.lastReason);
// A failed one: the same.
await hook({ answer: 'fail' });
r = await call('passwords.reveal', { id: entry.id });
check(r?.error === 401, 'a failed prompt shows nothing (401)');

// Confirmed: shown; then the grace period: no second prompt.
await hook({ answer: 'ok' });
r = await call('passwords.reveal', { id: entry.id });
h = await hook();
check(r?.password === 'S3cret-pass-for-test', 'after the prompt the password is shown');
const asked = h.prompts;
const grace = h.untilMs - h.nowMs;
check(grace > 4.5 * 60000 && grace <= 5 * 60000 + 1000, 'the grace lasts 5 minutes', `${Math.round(grace / 1000)} s`);
r = await call('passwords.reveal', { id: entry.id });
check(r?.password && (await hook()).prompts === asked, 'within the grace: no second prompt');
r = await call('passwords.update', { id: entry.id, notes: 'changed' });
check(r?.id === entry.id && (await hook()).prompts === asked, 'editing within the grace: no prompt');

// A screen lock (or sleep, or a user switch) ends the grace.
await hook({ lock: true });
r = await call('passwords.update', { id: entry.id, password: 'N3w-pass-for-test' });
h = await hook();
check(r?.id === entry.id && h.prompts === asked + 1, 'after a screen lock the next change asks again', `${h.prompts - asked} prompts`);
check(mac ? h.lastReason === 'change a saved password' : /confirm it's you to change/.test(h.lastReason), 'the prompt says why: changing a password', h.lastReason);

// The setting: 1, 5 or 15 minutes; a shorter one shortens a running grace at once.
r = await call('passwords.setSettings', { reauthGraceMinutes: 7 });
check(r?.error === 400, 'only 1, 5 or 15 minutes are accepted', JSON.stringify(r));
r = await call('passwords.setSettings', { reauthGraceMinutes: 1 });
h = await hook();
check(r?.reauthGraceMinutes === 1 && h.untilMs - h.nowMs <= 60000 + 500, 'choosing 1 minute shortens the running grace', `${Math.round((h.untilMs - h.nowMs) / 1000)} s`);
r = await call('passwords.setSettings', { reauthGraceMinutes: 15 });
check(r?.reauthGraceMinutes === 15 && (await call('passwords.status')).reauthGraceMinutes === 15, '15 minutes is kept');
await hook({ expire: true });
r = await call('passwords.reveal', { id: entry.id });
h = await hook();
check(r?.password === 'N3w-pass-for-test' && h.prompts === asked + 2, 'after the grace ran out the prompt comes back');
check((h.untilMs - h.nowMs) > 14 * 60000, 'the new grace uses the 15-minute setting', `${Math.round((h.untilMs - h.nowMs) / 60000)} min`);

// Plain reads never ask.
const before = (await hook()).prompts;
await hook({ expire: true });
await call('passwords.list');
await call('passwords.status');
check((await hook()).prompts === before, 'listing logins never asks');

await call('passwords.delete', { id: entry.id });
sb.close();
console.log(failed ? `RESULT FAIL (${failed})` : 'RESULT PASS');
process.exit(failed ? 1 : 0);
