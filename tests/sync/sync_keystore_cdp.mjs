// One phase of tests/sync/sync_keystore_e2e.ps1 (KNOWN_GAPS #16), driven over Veyra's test-only CDP port:
//   node sync_keystore_cdp.mjs <port> <phase> <serverUrl> <username> <password> [deviceId]
// Phases: register | locked | unlock | missing | cleanup. Prints "PASS|FAIL <what>" lines, "DEVICE <id>" after
// register / missing, and exits 1 on any failure. Uses only the page and the bridge (no desktop input).

const [port, phase, server, username, password, expectId = ''] = process.argv.slice(2);
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
let failed = 0;
const check = (ok, what, detail = '') => {
  console.log(`${ok ? 'PASS' : 'FAIL'}  ${what}${!ok && detail ? ` (${detail})` : ''}`);
  if (!ok) failed++;
  return ok;
};

async function connect(prefix = 'veyra://settings') {
  let t;
  for (let i = 0; i < 150 && !t; i++) {
    try {
      const list = await (await fetch(`http://127.0.0.1:${port}/json/list`)).json();
      t = list.find((x) => x.type === 'page' && x.url.startsWith(prefix));
    } catch {
      /* Not up yet. */
    }
    if (!t) await sleep(300);
  }
  if (!t) throw new Error(`no ${prefix} target`);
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
    if (r.exceptionDetails) throw new Error(`evaluate: ${JSON.stringify(r.exceptionDetails).slice(0, 300)}`);
    return r.result.value;
  };
  const until = async (fn, ms = 20000) => {
    for (let waited = 0; waited < ms; waited += 300) {
      try {
        const v = await fn();
        if (v) return v;
      } catch {
        /* Page navigating. */
      }
      await sleep(300);
    }
    return null;
  };
  const bridge = (cmd, args = {}) =>
    js(`new Promise((res) => window.cefQuery({ request: JSON.stringify({ v: 1, cmd: ${JSON.stringify(cmd)}, args: ${JSON.stringify(args)} }),
      onSuccess: (r) => res(JSON.parse(r)), onFailure: (c, m) => res({ error: c, message: m }) }))`);
  await send('Runtime.enable');
  return { js, until, bridge, ws };
}

const P = await connect();
const status = () => P.bridge('sync.status');
await P.js(`location.hash = '#sync'; 1`);

async function waitFlowDone(what, ms = 90000) {
  const s = await P.until(async () => {
    const st = await status();
    if (st.flow?.step === 'recovery_kit') await P.bridge('sync.confirmKit');
    return st.flow?.step === 'done' || st.flow?.step === 'error' ? st : null;
  }, ms);
  check(s?.flow?.step === 'done', what, s ? s.flow.error : 'timeout');
  await P.bridge('sync.dismissFlow');
  return s;
}

if (phase === 'register') {
  const r = await P.bridge('sync.register', { server, username, password, password2: password });
  check(!r.error, 'register started', r.message);
  await waitFlowDone('account created');
  const s = await P.until(async () => {
    const st = await status();
    return st.state === 'ok' ? st : null;
  });
  check(!!s, 'synced after registering');
  if (s) console.log(`DEVICE ${s.deviceId}`);
} else if (phase === 'locked') {
  // Started with --veyra-keystore-locked-test and the lock file: every keystore read is refused.
  const s = await P.until(async () => {
    const st = await status();
    return st.state !== 'loading' ? st : null;
  });
  check(s?.state === 'error' && s.keysLocked === true, 'refused keys: state error, keysLocked', JSON.stringify(s && { state: s.state, keysLocked: s.keysLocked }));
  check(s?.deviceId === expectId, 'refused keys: the enrollment is kept (same device id)', `${s?.deviceId} vs ${expectId}`);
  check(/couldn't unlock its sync keys/.test(s?.message ?? ''), 'refused keys: clear message', s?.message);
  check(s?.username === username, 'refused keys: account still shown');
  const ui = await P.until(() =>
    P.js(`(() => { const b = [...document.querySelectorAll('#sync-status button')].find((x) => x.textContent.trim() === 'Try again'); return !!b && /couldn't unlock/.test(document.querySelector('#sync-status .label')?.textContent ?? ''); })()`),
  );
  check(!!ui, 'Settings -> Sync shows the message and "Try again"');
  const d = await P.bridge('sync.devices');
  check(!!d.error && /couldn't unlock/.test(d.message ?? ''), 'device list explains the locked keys', JSON.stringify(d).slice(0, 200));
  const pw = await P.bridge('passwords.status');
  check(pw.state === 'keystore', 'passwords: "keystore" state (not locked or reset)', pw.state);
  // The sidebar says so too, with its own Try again (SyncPaused.svelte).
  const S = await connect('veyra://ui/');
  const card = await S.until(() => S.js(`(() => { const c = document.querySelector('.paused'); return !!c && /Sync is paused/.test(c.textContent) && [...c.querySelectorAll('button')].some((b) => b.textContent.trim() === 'Try again'); })()`));
  check(!!card, 'sidebar shows "Sync is paused" with "Try again"');
  S.ws.close();
  const again = await P.bridge('sync.syncNow');
  check(again.keysLocked === true && again.deviceId === expectId, 'Try again while still refused: unchanged');
} else if (phase === 'unlock') {
  // Same run, the lock file is gone now: the sidebar card's "Try again" reads the keys again.
  const S = await connect('veyra://ui/');
  const clicked = await S.js(`(() => { const b = [...document.querySelectorAll('.paused button')].find((x) => x.textContent.trim() === 'Try again'); if (!b) return false; b.click(); return true; })()`);
  check(clicked, 'clicked "Try again" on the sidebar card');
  const s = await P.until(async () => {
    const st = await status();
    return st.state === 'ok' && !st.keysLocked ? st : null;
  });
  check(!!s, 'Try again: signed in and synced');
  check(s?.deviceId === expectId, 'Try again: the same enrollment', `${s?.deviceId} vs ${expectId}`);
  const gone = await S.until(() => S.js(`!document.querySelector('.paused')`));
  check(!!gone, 'the sidebar card goes away once sync runs again');
  S.ws.close();
  const d = await P.until(async () => {
    const r = await P.bridge('sync.devices');
    return Array.isArray(r.devices) ? r : null;
  });
  check(!!d && d.devices.some((x) => x.id === expectId && x.current && !x.revoked), 'device list loads again, this device current');
} else if (phase === 'missing') {
  // The keys are really gone (deleted item files): signed out as before, and the old enrollment is remembered.
  const s = await P.until(async () => {
    const st = await status();
    return st.state !== 'loading' ? st : null;
  });
  check(s?.state === 'signed_out' && !s.deviceId, 'missing keys: signed out', JSON.stringify(s && { state: s.state, id: s.deviceId }));
  check(/missing/.test(s?.message ?? ''), 'missing keys: says so', s?.message);
  const r = await P.bridge('sync.signIn', { server, username, password });
  check(!r.error, 'sign in started', r.message);
  await waitFlowDone('signed in again');
  const st = await P.until(async () => {
    const x = await status();
    return x.state === 'ok' ? x : null;
  });
  check(!!st && st.deviceId !== expectId, 'a new enrollment', st?.deviceId);
  if (st) console.log(`DEVICE ${st.deviceId}`);
  const gone = await P.until(async () => {
    const d = await P.bridge('sync.devices');
    if (!Array.isArray(d.devices)) return null;
    const old = d.devices.find((x) => x.id === expectId);
    return !old || old.revoked ? d : null;
  }, 30000);
  check(!!gone, 'the old enrollment of this device was removed from the account automatically');
  if (gone) check(gone.devices.filter((x) => !x.revoked).length === 1, 'only this device is left', JSON.stringify(gone.devices.map((x) => [x.id, x.revoked])));
} else if (phase === 'cleanup') {
  const r = await P.bridge('sync.deleteAccount', { password });
  check(!r.error, 'delete account started', r.message);
  await waitFlowDone('test account deleted');
  const s = await P.until(async () => {
    const st = await status();
    return st.state === 'signed_out' ? st : null;
  });
  check(!!s, 'signed out after deleting');
} else {
  check(false, `unknown phase ${phase}`);
}
P.ws.close();
process.exit(failed ? 1 : 0);
