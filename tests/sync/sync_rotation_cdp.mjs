// Key rotation phase of tests/sync/sync_rotation_e2e.ps1 (SYNC-027, docs/SYNC_PROTOCOL.md 3.6): three Veyra
// instances A, B, C on one account. A removes C with "Also lock the removed device out of future data"; B follows
// the new key on its own (keys event); C is removed; data written before and after the rotation is on A and B; A's
// veyra://sync-internals page shows epoch 2 and its export is redacted; then the account is deleted.
//   node sync_rotation_cdp.mjs <portA> <portB> <portC> <serverUrl> <username>
// Prints "PASS|FAIL <what>" lines and exits 1 on any failure. Drives the pages' own bridge (window.cefQuery) and
// Page.navigate (typed navigations); no desktop input.

const [portA, portB, portC, server, username] = process.argv.slice(2);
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
      t = list.find((x) => x.type === 'page' && x.url.startsWith('veyra://'));
    } catch {
      /* Not up yet. */
    }
    if (!t) await sleep(300);
  }
  if (!t) throw new Error(`${name}: no veyra:// page`);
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
  const js = async (expression) => {
    const r = await send('Runtime.evaluate', { expression, awaitPromise: true, returnByValue: true });
    if (r.exceptionDetails) throw new Error(`${name}: ${JSON.stringify(r.exceptionDetails).slice(0, 300)}`);
    return r.result.value;
  };
  await send('Page.enable');
  const call = (cmd, args = {}) =>
    js(`new Promise((res) => window.cefQuery({ request: JSON.stringify({ v: 1, cmd: ${JSON.stringify(cmd)}, args: ${JSON.stringify(args)} }),
      persistent: false, onSuccess: (r) => res(JSON.parse(r)), onFailure: (c, m) => res({ error: c, message: m }) }))`);
  const go = async (url) => {
    await send('Page.navigate', { url });
    for (let i = 0; i < 100; i++) {
      await sleep(150);
      try {
        if ((await js('location.href')).startsWith(url) && (await js('document.readyState')) === 'complete' && (await js('!!window.cefQuery'))) return;
      } catch {
        /* Navigating. */
      }
    }
  };
  const until = async (fn, ms = 30000) => {
    for (let waited = 0; waited < ms; waited += 500) {
      try {
        if (await fn()) return true;
      } catch {
        /* Navigating. */
      }
      await sleep(500);
    }
    return false;
  };
  return { js, call, go, until, name };
}

const A = await connect(portA, 'A');
const B = await connect(portB, 'B');
const C = await connect(portC, 'C');
const pw = 'copper meadow 73 hums';
const marker = `Veyra rotation e2e ${Date.now()}`;
const status = (X) => X.call('sync.status');

async function flowTo(X, steps, what, ms = 120000) {
  let last = null;
  const ok = await X.until(async () => {
    last = await status(X);
    return steps.includes(last.flow?.step) || last.flow?.step === 'error';
  }, ms);
  check(ok && steps.includes(last?.flow?.step), what, JSON.stringify(last?.flow ?? last).slice(0, 300));
  return last;
}
async function finishFlow(X, what) {
  let s = await flowTo(X, ['recovery_kit', 'done'], what);
  if (s?.flow?.step === 'recovery_kit') {
    await X.call('sync.confirmKit');
    s = await status(X);
  }
  await X.call('sync.dismissFlow');
  return s;
}
async function idle(X, ms = 90000) {
  await X.call('sync.syncNow');
  return X.until(async () => {
    const s = await status(X);
    return s.state === 'ok' && s.pendingChanges === 0;
  }, ms);
}
const hasBookmark = async (X, q) => ((await X.call('bookmarks.search', { query: q })).items ?? []).length > 0;

// --- A: a bookmark and a saved password, then register ---
await A.go('veyra://bookmarks/');
check(!(await A.call('bookmarks.add', { title: `${marker} before`, url: 'https://example.org/rotation-before' })).error, 'A: bookmark added');
await A.go('veyra://settings/');
const saved = await A.call('passwords.add', { url: 'https://example.org/login', username: 'rot-user', password: 'rotation-e2e-pass-1' });
check(!saved.error, 'A: password saved', saved.message);
check(!(await A.call('sync.register', { server, username, password: pw, password2: pw })).error, 'A: register accepted');
await finishFlow(A, 'A: account registered');
check(await idle(A), 'A: uploaded');

// --- B and C sign in ---
for (const X of [B, C]) {
  await X.go('veyra://settings/');
  check(!(await X.call('sync.signIn', { server, username, password: pw })).error, `${X.name}: sign-in accepted`);
  await finishFlow(X, `${X.name}: signed in`);
  check(await idle(X), `${X.name}: first sync finished`);
  await X.go('veyra://bookmarks/');
  check(await X.until(() => hasBookmark(X, `${marker} before`), 30000), `${X.name}: bookmark arrived`);
  await X.go('veyra://settings/');
}
const cId = (await status(C)).deviceId;
const before = await status(A);
check(before.epoch === 1, 'A: epoch 1 before the rotation', String(before.epoch));

// --- Settings -> Sync on A: Remove opens the confirmation with the lock-out choice (then Cancel) ---
await A.go('veyra://settings/#sync');
const removeButtons = `[...document.querySelectorAll('button')].filter((b) => b.textContent.trim() === 'Remove')`;
const opened = await A.until(async () => (await A.js(`${removeButtons}.length`)) === 2, 20000);
check(opened, 'A: two other devices listed with Remove');
await A.js(`${removeButtons}.at(-1).click()`);
const dialogOk = await A.until(async () => /Also lock the removed device out of future data/.test(await A.js(`document.querySelector('dialog.sync-dialog')?.innerText ?? ''`)), 10000);
check(dialogOk, 'A: Remove asks first, with "Also lock the removed device out of future data"');
await A.js(`[...document.querySelectorAll('dialog.sync-dialog label')].find((l) => /lock the removed/.test(l.textContent))?.querySelector('input')?.click()`);
const pwField = await A.until(async () => await A.js(`!!document.querySelector('dialog.sync-dialog input[type=password]')`), 5000);
const rotateLabel = await A.js(`[...document.querySelectorAll('dialog.sync-dialog button')].some((b) => b.textContent.trim() === 'Remove and rotate keys')`);
check(pwField && rotateLabel, 'A: checked: asks for the password, button "Remove and rotate keys"');
await A.js(`[...document.querySelectorAll('dialog.sync-dialog button')].find((b) => b.textContent.trim() === 'Cancel')?.click()`);
check(await A.until(async () => !(await A.js(`document.querySelector('dialog.sync-dialog')?.open ?? false`)), 5000), 'A: Cancel closes it');
await A.go('veyra://settings/');

// --- A removes C and rotates (wrong password first: refused, nothing changes) ---
const bad = await A.call('sync.rotateKeys', { password: 'not the password 12', removeDeviceId: cId });
check(!bad.error, 'A: rotation with a wrong password starts');
const badEnd = await flowTo(A, ['error'], 'A: wrong password refused');
check(/password is wrong/.test(badEnd?.flow?.error ?? '') && (await status(A)).epoch === 1, 'A: nothing changed', badEnd?.flow?.error);
await A.call('sync.dismissFlow');
const rot = await A.call('sync.rotateKeys', { password: pw, removeDeviceId: cId });
check(!rot.error, 'A: rotate + remove accepted', rot.message);
const kit = await flowTo(A, ['recovery_kit'], 'A: new recovery kit shown', 180000);
check(/[0-9A-Z]{4}(-[0-9A-Z]{4}){7}/.test(kit?.flow?.recoveryKey ?? '') && (kit?.flow?.kitText ?? '').includes(kit?.flow?.recoveryKey ?? '?'), 'A: kit has the new key');
await A.call('sync.confirmKit');
await A.call('sync.dismissFlow');
const after = await status(A);
check(after.epoch === 2 && !after.rotationPending, 'A: epoch 2, rotation finished', JSON.stringify({ e: after.epoch, p: after.rotationPending }));
check(await idle(A), 'A: re-uploaded under the new key');

// --- C is out; B follows on its own (keys event) ---
check(await C.until(async () => (await status(C)).state === 'removed', 60000), 'C: removed from sync');
check(await B.until(async () => (await status(B)).epoch === 2, 90000), 'B: got the new key (epoch 2)');
check(await idle(B), 'B: synced after the rotation');
await B.go('veyra://bookmarks/');
check(await hasBookmark(B, `${marker} before`), 'B: old data still there');
check(!(await B.call('bookmarks.add', { title: `${marker} after`, url: 'https://example.org/rotation-after' })).error, 'B: bookmark added after the rotation');
await B.go('veyra://settings/');
check(await idle(B), 'B: uploaded');
const devs = (await B.call('sync.devices')).devices ?? [];
check(devs.filter((d) => !d.revoked).length === 2 && devs.filter((d) => !d.revoked).every((d) => d.verified), 'B: two active devices, both verified', JSON.stringify(devs.map((d) => [d.revoked, d.verified])));
await A.go('veyra://bookmarks/');
check(await A.until(async () => {
  await A.call('sync.syncNow');
  return hasBookmark(A, `${marker} after`);
}, 60000), 'A: bookmark from B after the rotation arrives');
await A.go('veyra://settings/');
check(await A.until(async () => (await A.call('passwords.list')).entries?.some((e) => e.username === 'rot-user'), 30000), 'A: password still there (vault key rotated)');
await B.go('veyra://settings/');
check(await B.until(async () => (await B.call('passwords.list')).entries?.some((e) => e.username === 'rot-user'), 60000), 'B: password re-synced under the new vault key');

// --- veyra://sync-internals on A ---
await A.go('veyra://sync-internals/');
const internals = await A.call('sync.internals');
const pageOk = await A.until(async () => {
  const text = await A.js('document.body.innerText');
  return /Sync internals/.test(text) && /Key epoch\s*2/.test(text) && text.includes(internals.collections?.[0]?.name ?? '?');
}, 15000);
check(pageOk, 'A: the sync-internals page renders account, epoch and collections', (await A.js('document.body.innerText')).slice(0, 300));
check(internals.account?.epoch === 2 && (internals.collections ?? []).length >= 3, 'A: sync-internals shows epoch 2 and the collections', JSON.stringify(internals.account).slice(0, 200));
check((internals.log ?? []).some((l) => /Key rotation finished/.test(l.message)), 'A: rotation in the log');
const exp = await A.call('sync.exportDiagnostics');
const json = exp.json ?? '';
const host = new URL(server).host;
check(json.length > 100 && !json.includes(username) && !json.includes(host) && !json.includes(marker) && !json.includes('example.org'), 'A: exported diagnostics are redacted', json.slice(0, 200));
const refused = await A.call('sync.rotateKeys', { password: pw });
check(!!refused.error, 'A: sync-internals cannot start account flows', JSON.stringify(refused).slice(0, 100));
const meter = await (async () => {
  await A.go('veyra://settings/');
  const r = await A.call('sync.setMeteredMode', { mode: 'all' });
  const back = await A.call('sync.setMeteredMode', { mode: 'except_history' });
  return r.meteredMode === 'all' && back.meteredMode === 'except_history';
})();
check(meter, 'A: metered mode setting round-trips');

// --- clean up ---
const del = await A.call('sync.deleteAccount', { password: pw });
check(!del.error, 'A: delete accepted', del.message);
await finishFlow(A, 'A: account deleted');
process.exit(failed ? 1 : 0);
