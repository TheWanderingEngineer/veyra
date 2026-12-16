// Spaces sync phase of tests/spaces/spaces_sync_e2e.ps1 (WS-002): two Veyra instances ("devices" A and B, separate
// user data) and a Veyra Sync server. A adds two spaces and registers; B (one space, never edited) signs in and gets
// A's list without uploading its own default over it; a rename, emoji and colour on B reach A; a reorder on A
// reaches B; a space deleted on A goes on B and B's tabs in it move to B's first space; which tab is in which space
// never syncs; then the account is deleted.
//   node spaces_sync_cdp.mjs <portA> <portB> <serverUrl> <username>
// Prints "PASS|FAIL <what>" lines and exits 1 on any failure. Drives the pages' own bridge (window.cefQuery) in the
// Settings tab and the sidebar of each window; no desktop input.
const [portA, portB, server, username] = process.argv.slice(2);
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
let failed = 0;
const check = (ok, what, detail = '') => {
  console.log(`${ok ? 'PASS' : 'FAIL'}  ${what}${!ok && detail ? ` (${String(detail).slice(0, 400)})` : ''}`);
  if (!ok) failed++;
  return ok;
};

async function target(port, name, pick) {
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
  const call = (cmd, args = {}) =>
    js(`new Promise((res) => window.cefQuery({ request: JSON.stringify({ v: 1, cmd: ${JSON.stringify(cmd)}, args: ${JSON.stringify(args)} }),
      persistent: false, onSuccess: (r) => res(JSON.parse(r)), onFailure: (c, m) => res({ error: c, message: m }) }))`);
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
  return { js, call, until, name };
}

const device = async (port, name) => ({
  page: await target(port, `${name} page`, (u) => u.startsWith('veyra://settings')),
  side: await target(port, `${name} sidebar`, (u) => u.startsWith('veyra://ui')),
  name,
});
const A = await device(portA, 'A');
const B = await device(portB, 'B');
const pw = 'spruce window 58 lanterns';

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
async function diag(X) {
  const d = await X.page.call('sync.diagnostics');
  console.log(`      ${X.name} collections: ${d.collections?.map((c) => `${c.name}:${c.records}/${c.pending}@${c.lastSeq}`).join(' ')}`);
}
const spaces = async (X) => (await X.side.call('spaces.list'))?.spaces ?? [];
const names = async (X) => (await spaces(X)).map((s) => `${s.name}${s.icon ? '/' + s.icon : ''}:${s.color}`).join(', ');

// --- A: two more spaces, then register ---
const work = (await A.side.call('spaces.create', { name: 'Work', color: 'green', switch: false }))?.id;
const study = (await A.side.call('spaces.create', { name: 'Study', icon: '📚', color: 'purple', switch: false }))?.id;
check(typeof work === 'string' && typeof study === 'string', 'A: two spaces added', `${work} ${study}`);
await A.side.call('spaces.update', { id: 'default', name: 'Personal' });
const reg = await A.page.call('sync.register', { server, username, password: pw, password2: pw });
check(!reg.error, 'A: register accepted', reg.message);
await flowDone(A, 'A: account registered');
check(await idle(A, 90000), 'A: first sync finished');
const aTypes = (await status(A)).profiles?.find((p) => p.current)?.types ?? [];
check(aTypes.includes('spaces'), 'A: "Spaces" is on for the profile by default', JSON.stringify(aTypes));

// --- B: one untouched space and a tab; sign in; A's list arrives, B's default does not overwrite it ---
await B.side.call('tabs.new', { url: `${server.replace(/\/$/, '')}/healthz?e2e=spaces-b` });
const sin = await B.page.call('sync.signIn', { server, username, password: pw });
check(!sin.error, 'B: sign-in accepted', sin.message);
await flowDone(B, 'B: signed in');
check(await idle(B, 90000), 'B: first sync finished');
if (!check(await B.side.until(async () => (await spaces(B)).length === 3, 60000), 'B: A\'s three spaces arrive', await names(B))) {
  await diag(A);
  await diag(B);
}
const bList = await spaces(B);
check(bList[0]?.id === 'default' && bList[0]?.name === 'Personal', 'B: the first space has A\'s name (B\'s untouched default did not win)', await names(B));
check(bList.find((s) => s.id === study)?.icon === '📚' && bList.find((s) => s.id === work)?.color === 'green', 'B: emoji and colour came along', await names(B));
check((await B.side.call('spaces.list'))?.active === 'default', 'B: B still shows its own space (the shown space is not synced)');

// --- B edits, A gets them ---
await B.side.call('spaces.update', { id: work, name: 'العمل', icon: '💼', color: 'orange' });
check(await idle(B, 30000), 'B: edit uploaded');
await A.page.call('sync.syncNow');
check(await A.side.until(async () => (await spaces(A)).find((s) => s.id === work)?.name === 'العمل', 60000), 'A: B\'s rename (Arabic), emoji and colour arrive', await names(A));
check((await spaces(A)).find((s) => s.id === work)?.color === 'orange', 'A: …the colour too', await names(A));

// --- A reorders, B follows ---
await A.side.call('spaces.reorder', { id: study, index: 0 });
check(await idle(A, 30000), 'A: reorder uploaded');
await B.page.call('sync.syncNow');
check(await B.side.until(async () => (await spaces(B))[0]?.id === study, 60000), 'B: the new order arrives', await names(B));

// --- B moves its tab into "work"; A deletes "work": B's tab goes to B's first space; tab placement never syncs ---
const bTab = (await B.side.call('spaces.testState'))?.order?.find((t) => t.url.includes('spaces-b'))?.id;
await B.side.call('spaces.moveTabs', { space: work, ids: [bTab] });
check((await B.side.call('spaces.testState'))?.tabs?.[work]?.includes(bTab), 'B: a tab in the space A will delete');
check(await idle(B, 30000), 'B: in sync');
const aState = await A.side.call('spaces.testState');
check(!JSON.stringify(aState.order).includes('spaces-b'), 'A: B\'s tabs are not synced through spaces');
await A.side.call('spaces.delete', { id: work, moveTo: 'default' });
check(await idle(A, 30000), 'A: delete uploaded');
await B.page.call('sync.syncNow');
check(await B.side.until(async () => !(await spaces(B)).some((s) => s.id === work), 60000), 'B: the deleted space goes', await names(B));
const bAfter = await B.side.call('spaces.testState');
const first = (await spaces(B))[0]?.id;
check(Object.entries(bAfter.tabs ?? {}).some(([sp, ids]) => sp === first && ids.includes(bTab)), 'B: its tab moved to B\'s first space (not closed)', JSON.stringify(bAfter.tabs));

// --- Concurrent: both rename the same space; both end with one name ---
await A.side.call('spaces.update', { id: study, name: 'Study A' });
await B.side.call('spaces.update', { id: study, name: 'Study B' });
await idle(A, 30000);
await idle(B, 30000);
await A.page.call('sync.syncNow');
await sleep(3000);
await B.page.call('sync.syncNow');
const same = await A.side.until(async () => {
  const a = (await spaces(A)).find((s) => s.id === study)?.name;
  const b = (await spaces(B)).find((s) => s.id === study)?.name;
  return a && a === b;
}, 60000);
check(same, 'concurrent renames converge to one name on both', `${await names(A)} / ${await names(B)}`);

// --- the account goes ---
const del = await A.page.call('sync.deleteAccount', { password: pw });
check(!del.error, 'A: test account deleted', del.message);
process.exit(failed ? 1 : 0);
