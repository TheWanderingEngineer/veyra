// Data phase of tests/sync/sync_e2e.ps1: two Veyra instances ("devices" A and B, separate user data) sync real
// data through a Veyra Sync server: register on A, add bookmarks, a history visit, a synced setting and a second
// profile, sign in on B, check that everything arrives, edit on B, check it on A, then delete the account.
//   node sync_data_cdp.mjs <portA> <portB> <serverUrl> <username>
// Prints "PASS|FAIL <what>" lines and exits 1 on any failure. Drives the pages' own bridge (window.cefQuery)
// and Page.navigate (typed navigations, the only way to reach veyra:// pages); no desktop input.

const [portA, portB, server, username] = process.argv.slice(2);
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
  // The page's bridge: {error, message} on failure.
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
const pw = 'cedar lantern 58 drifts';
const marker = `Veyra sync e2e ${Date.now()}`;

const status = (X) => X.call('sync.status');
async function flowDone(X, what, ms = 90000) {
  let last = null;
  const ok = await X.until(async () => {
    last = await status(X);
    return last.flow?.step === 'recovery_kit' || last.flow?.step === 'done' || last.flow?.step === 'error';
  }, ms);
  if (last?.flow?.step === 'recovery_kit') {
    await X.call('sync.confirmKit');
    last = await status(X);
  }
  check(ok && last?.flow?.step === 'done', what, JSON.stringify(last?.flow ?? last).slice(0, 300));
  await X.call('sync.dismissFlow');
}
async function idle(X, ms = 60000) {
  // Synced and nothing waiting.
  await X.call('sync.syncNow');
  return X.until(async () => {
    const s = await status(X);
    return s.state === 'ok' && s.pendingChanges === 0;
  }, ms);
}

// --- A: data first, then register (the first sync uploads it) ---
await A.go('veyra://bookmarks/');
const bm1 = await A.call('bookmarks.add', { title: `${marker} one`, url: 'https://example.org/sync-one' });
const folder = await A.call('bookmarks.add', { type: 'folder', title: `${marker} folder` });
const bm2 = await A.call('bookmarks.add', { title: `${marker} two`, url: 'https://example.org/sync-two', parentId: folder.id });
check(typeof bm1.id === 'number' && typeof bm2.id === 'number', 'A: bookmarks added', JSON.stringify([bm1, folder, bm2]));
// A history visit: the sync server's own health page (reachable, http).
await A.go(`${server.replace(/\/$/, '')}/healthz`);
await sleep(1500);
await A.go('veyra://settings/');
const before = await A.call('settings.getAll');
const bar = before.items?.find((p) => p.key === 'bookmarks.showBar');
const barValue = !(bar?.value === true);
check(!!bar, 'A: bookmarks.showBar setting exists');
await A.call('settings.set', { key: 'bookmarks.showBar', value: barValue });
const saved = await A.call('passwords.add', { url: 'https://example.org/login', username: 'e2e-user', password: 'hunter2-e2e-sync-pass' });
check(!saved.error, 'A: password saved', saved.message);
const prof = await A.call('profiles.create', { name: 'Sync Work', color: 'teal' });
// profiles.create does not report the directory: Settings -> Sync's status lists every profile with it.
const workDir = (await A.call('sync.status')).profiles?.find((p) => p.name === 'Sync Work')?.dir ?? '';
check(!!prof.profile?.id && !!workDir, 'A: second profile created', JSON.stringify(prof).slice(0, 200));

const reg = await A.call('sync.register', { server, username, password: pw, password2: pw });
check(!reg.error, 'A: register accepted', reg.message);
await flowDone(A, 'A: account registered');
const link = await A.call('sync.setProfileSync', { dir: workDir, enabled: true, types: ['bookmarks', 'history', 'tabs', 'settings', 'passwords'] });
check(!link.error, 'A: "Sync this profile" on for the second profile', link.message);
check(await idle(A, 90000), 'A: everything uploaded', JSON.stringify(await status(A)).slice(0, 300));
const aStatus = await status(A);
check(aStatus.collections.includes('profiles') && aStatus.collections.some((c) => c.startsWith('bookmarks_')), 'A: profiles and per-profile collections active', aStatus.collections.join(','));
const diag = await A.call('sync.diagnostics');
console.log(`      A collections: ${diag.collections.map((c) => `${c.name}:${c.records}`).join(' ')}`);

// --- B: sign in, everything arrives ---
await B.go('veyra://settings/');
const sin = await B.call('sync.signIn', { server, username, password: pw });
check(!sin.error, 'B: sign-in accepted', sin.message);
await flowDone(B, 'B: signed in');
check(await idle(B, 90000), 'B: first sync finished', JSON.stringify(await status(B)).slice(0, 300));
const bProfiles = await B.call('profiles.list');
check(bProfiles.profiles?.some((p) => p.name === 'Sync Work'), 'B: the second profile was created from the account', JSON.stringify(bProfiles.profiles?.map((p) => p.name)));
const bSettings = await B.call('settings.getAll');
check(bSettings.items?.find((p) => p.key === 'bookmarks.showBar')?.value === barValue, 'B: synced setting arrived (bookmarks.showBar)');
await B.go('veyra://bookmarks/');
const found = await B.until(async () => (await B.call('bookmarks.search', { query: marker })).items?.length >= 3, 30000);
const items = (await B.call('bookmarks.search', { query: marker })).items ?? [];
check(found, 'B: bookmarks arrived (two URLs and the folder)', JSON.stringify(items.map((i) => i.title)));
await B.go('veyra://history/');
const hist = await B.until(async () => (await B.call('history.search', { query: 'healthz' })).items?.some((v) => v.url.includes('/healthz')), 30000);
check(hist, 'B: history visit arrived');
await B.go('veyra://settings/');
const pwOk = await B.until(async () => (await B.call('passwords.list')).entries?.some((e) => e.username === 'e2e-user' && /example.org/.test(JSON.stringify(e))), 30000);
check(pwOk, 'B: saved password arrived (passwords_<sync id>, vault key)', JSON.stringify((await B.call('passwords.list')).entries ?? []).slice(0, 200));

// --- B edits, A receives ---
await B.go('veyra://bookmarks/');
const two = items.find((i) => i.title === `${marker} two`);
const ren = two ? await B.call('bookmarks.update', { id: two.id, title: `${marker} renamed on B` }) : { error: 'missing' };
check(!ren.error, 'B: bookmark renamed', ren.message);
await B.go('veyra://settings/');
await B.call('settings.set', { key: 'bookmarks.showBar', value: !barValue });
check(await idle(B, 60000), 'B: edits uploaded');
await A.go('veyra://settings/');
check(await A.until(async () => {
  await A.call('sync.syncNow');
  return (await A.call('settings.getAll')).items?.find((p) => p.key === 'bookmarks.showBar')?.value === !barValue;
}, 60000), 'A: setting changed on B arrives');
await A.go('veyra://bookmarks/');
check(await A.until(async () => (await A.call('bookmarks.search', { query: 'renamed on B' })).items?.length === 1, 60000), 'A: bookmark renamed on B arrives');

// --- clean up: delete the account (A), B is told ---
await A.go('veyra://settings/');
const del = await A.call('sync.deleteAccount', { password: pw });
check(!del.error, 'A: delete accepted', del.message);
await flowDone(A, 'A: account deleted');
await B.go('veyra://settings/');
check(await B.until(async () => (await status(B)).state === 'removed', 60000), 'B: removed after the account was deleted');
process.exit(failed ? 1 : 0);
