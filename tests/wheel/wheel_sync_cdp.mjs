// Quick Wheel settings sync (UI-060) between two browsers, for tests/wheel/wheel_sync_e2e.ps1:
//   node wheel_sync_cdp.mjs <main|cleanup> <portA> <portB> <server> <username>
// Both windows start on veyra://settings/; everything goes through the settings page's own bridge (sync.*, wheel.*).
// main: A registers, B signs in; wheel settings changed on A reach B; with B's "Sync Quick Wheel settings" off, A's
// next change does not reach B and B's own change does not reach A; on again, B takes the account's values; the
// account is deleted. Prints "PASS|FAIL <what>"; exits 1 on any failure.
const [phase, portA, portB, server, username] = process.argv.slice(2);
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
let failed = 0;
const check = (ok, what, detail = '') => {
  console.log(`${ok ? 'PASS' : 'FAIL'}  ${what}${detail ? ` (${detail})` : ''}`);
  if (!ok) failed++;
  return ok;
};

async function page(port, name) {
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
  if (!t) throw new Error(`${name}: no settings page`);
  const ws = new WebSocket(t.webSocketDebuggerUrl);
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
  const call = async (cmd, args = {}) => {
    const r = await send('Runtime.evaluate', {
      expression: `new Promise((res) => window.cefQuery({ request: JSON.stringify({ v: 1, cmd: ${JSON.stringify(cmd)}, args: ${JSON.stringify(args)} }),
        persistent: false, onSuccess: (r) => res(JSON.parse(r)), onFailure: (c, m) => res({ error: c, message: m }) }))`,
      awaitPromise: true,
      returnByValue: true,
    });
    return r.result.value;
  };
  return { call, name };
}
async function until(fn, ms = 30000, step = 500) {
  for (let waited = 0; waited < ms; waited += step) {
    try {
      if (await fn()) return true;
    } catch {
      /* Navigating. */
    }
    await sleep(step);
  }
  return false;
}
const pw = 'copper meadow 41 hums';
const status = (X) => X.call('sync.status');
async function flowDone(X, what, ms = 90000) {
  let last = null;
  const ok = await until(async () => {
    last = await status(X);
    return ['recovery_kit', 'done', 'error'].includes(last.flow?.step);
  }, ms);
  if (last?.flow?.step === 'recovery_kit') {
    await X.call('sync.confirmKit');
    last = await status(X);
  }
  check(ok && last?.flow?.step === 'done', what, ok ? '' : JSON.stringify(last?.flow ?? last).slice(0, 300));
  await X.call('sync.dismissFlow');
}
async function idle(X, ms = 60000) {
  await X.call('sync.syncNow');
  return until(async () => {
    const s = await status(X);
    return s.state === 'ok' && s.pendingChanges === 0;
  }, ms);
}
// Waits for |fn| on |X|, asking X to sync now and then (the settings collection also arrives by itself).
async function arrives(X, fn, ms = 45000) {
  const t0 = Date.now();
  const ok = await until(async () => {
    if ((Date.now() - t0) % 5000 < 500) await X.call('sync.syncNow');
    return fn(await X.call('wheel.get'));
  }, ms);
  return { ok, ms: Date.now() - t0 };
}
const ring = (w, ctx = 'page') => w.contexts[ctx].actions.filter((a) => a.on).map((a) => a.id);

const A = await page(portA, 'A');

if (phase === 'cleanup') {
  if (!(await status(A)).username) {
    await A.call('sync.signIn', { server, username, password: pw });
    await flowDone(A, 'A: signed in to clean up');
  }
  const del = await A.call('sync.deleteAccount', { password: pw });
  check(!del.error, 'A: delete accepted', del.message);
  await flowDone(A, 'A: account deleted');
  process.exit(failed ? 1 : 0);
}

const B = await page(portB, 'B');
const reg = await A.call('sync.register', { server, username, password: pw, password2: pw });
check(!reg.error, 'A: register accepted', reg.message);
await flowDone(A, 'A: account registered');
check(await idle(A, 90000), 'A: first sync finished');
const sin = await B.call('sync.signIn', { server, username, password: pw });
check(!sin.error, 'B: sign-in accepted', sin.message);
await flowDone(B, 'B: signed in');
check(await idle(B, 90000), 'B: first sync finished');
const types = (await status(B)).profiles?.find((p) => p.current)?.types ?? [];
check(types.includes('settings'), 'B: settings sync is on', JSON.stringify(types));
check((await B.call('wheel.get')).sync === true, 'B: "Sync Quick Wheel settings" is on by default');

// 1. A's wheel settings reach B.
const w0 = await A.call('wheel.get');
const list = w0.contexts.page.actions;
const order = ['reload', ...list.filter((a) => a.on && a.id !== 'reload').map((a) => a.id)].slice(0, 8);
const actions = [...order.map((id) => ({ id, on: true })), ...list.filter((a) => !order.includes(a.id)).map((a) => ({ id: a.id, on: false }))];
const setA = await A.call('wheel.setActions', { context: 'page', actions });
check(!setA.error, 'A: page ring reordered', setA.message);
const setB1 = await A.call('wheel.set', { holdMs: 700, labels: false, activation: 'click' });
check(!setB1.error, 'A: hold 700 ms, no labels, click mode', setB1.message);
check(await idle(A), 'A: uploaded');
const got = await arrives(B, (w) => w.holdMs === 700 && w.labels === false && w.activation === 'click' && ring(w)[0] === 'reload');
check(got.ok, 'B: hold time, labels, activation and the page ring arrive from A', `${got.ms} ms`);

// 2. B switches its wheel sync off: nothing crosses either way.
const off = await B.call('wheel.set', { sync: false });
check(off.sync === false, 'B: wheel sync off');
check((await A.call('wheel.get')).sync === true, 'A: its own wheel sync switch is unchanged (the switch never syncs)');
await A.call('wheel.set', { holdMs: 1000 });
await B.call('wheel.set', { size: 'compact' });
check(await idle(A), 'A: uploaded the 1 s hold');
check(await idle(B), 'B: synced with the wheel left out');
await sleep(6000);
await idle(B);
await idle(A);
check((await B.call('wheel.get')).holdMs === 700, 'B (wheel sync off): A\'s new hold time does not arrive');
check((await A.call('wheel.get')).size === 'comfortable', 'A: B\'s local size change does not arrive');

// 3. On again: B takes the account's values.
await B.call('wheel.set', { sync: true });
const back = await arrives(B, (w) => w.holdMs === 1000, 60000);
check(back.ok, 'B (wheel sync on again): the account\'s hold time arrives', `${back.ms} ms`);
check(await idle(B), 'B: synced after re-enabling');
const aSize = await arrives(A, (w) => w.size === 'compact', 45000);
check(aSize.ok, 'A: B\'s size (changed while off, nobody else changed it) arrives once B is on again', `${aSize.ms} ms`);

// Clean up: delete the account (the wrapper runs phase "cleanup" only if this line did not pass).
const del = await A.call('sync.deleteAccount', { password: pw });
check(!del.error, 'A: delete accepted', del.message);
await flowDone(A, 'A: account deleted');
if (!del.error) console.log('ACCOUNT_DELETED');
console.log(failed ? `FAILED ${failed}` : 'ALL PASSED');
process.exit(failed ? 1 : 0);
