// Driver of tests/sync/syncpin_e2e.ps1 / sync_pair_e2e_mac.sh syncpin (SYNC-050 pinned tabs, AMB-011 ambient mixes): two Veyra
// instances ("devices" A and B, separate user data) and a Veyra Sync server.
//   node syncpin_cdp.mjs main    <portA> <portB> <serverUrl> <username> [youtube]
//   node syncpin_cdp.mjs restart <portA> <portB> <serverUrl> <username>
// main: A registers, B signs in; a mix saved, renamed and deleted on one device follows on the other, and so does the
// default mix (and, with "youtube", a YouTube source and a mix that uses it: needs the network to reach YouTube); a
// tab pinned, reordered, navigated, unpinned and closed on A follows on B (new pinned tabs asleep, B's focus kept);
// with the switches off on B nothing arrives there, switched on again it does. Leaves the account for "restart".
// restart (after the wrapper restarted B on the same profile, without a start URL so session restore runs): B's
// pinned tabs come back once, without duplicates, and match A; the mixes too; then the account is deleted.
// Prints "PASS|FAIL <what>" lines and exits 1 on any failure. Drives the pages' own bridge (window.cefQuery) in the
// Settings tab and the sidebar of each window; reads the pinned tabs with the test-only pinsync.testState
// (VEYRA_TEST_HOOKS builds); no desktop input.

const [phase, portA, portB, server, username, extra] = process.argv.slice(2);
const base = server.replace(/\/$/, '');
const withYoutube = extra === 'youtube';
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
let failed = 0;
const check = (ok, what, detail = '') => {
  console.log(`${ok ? 'PASS' : 'FAIL'}  ${what}${!ok && detail ? ` (${detail})` : ''}`);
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
  await send('Page.enable');
  const call = (cmd, args = {}) =>
    js(`new Promise((res) => window.cefQuery({ request: JSON.stringify({ v: 1, cmd: ${JSON.stringify(cmd)}, args: ${JSON.stringify(args)} }),
      persistent: false, onSuccess: (r) => res(JSON.parse(r)), onFailure: (c, m) => res({ error: c, message: m }) }))`);
  return { js, call, name };
}

async function until(fn, ms = 30000) {
  for (let waited = 0; waited < ms; waited += 500) {
    try {
      if (await fn()) return true;
    } catch {
      /* Navigating. */
    }
    await sleep(500);
  }
  return false;
}

const pw = 'cedar lantern 58 drifts';
const u = (q) => `${base}/healthz?pt=${q}`;
const short = (url) => url.replace(base, '');
const sameList = (a, b) => JSON.stringify(a) === JSON.stringify(b);

const side = async (port, name) => target(port, `${name} sidebar`, (x) => x.startsWith('veyra://ui'));
const page = async (port, name) => target(port, `${name} page`, (x) => x.startsWith('veyra://settings'));

let A, B;
const status = (X) => X.page.call('sync.status');
const state = (X) => X.side.call('pinsync.testState');
const pinned = async (X) => ((await state(X)).local ?? []).map((t) => short(t.url));
const library = (X) => X.side.call('ambient.getLibrary');
const mixNames = async (X) => ((await library(X)).mixes ?? []).map((m) => m.name).sort();

async function flowDone(X, what, ms = 90000) {
  let last = null;
  const ok = await until(async () => {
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
  return until(async () => {
    const s = await status(X);
    return s.state === 'ok' && s.pendingChanges === 0;
  }, ms);
}
// Waits until fn() is true. No "sync now" here: the change has to arrive by itself (the server's change stream), as
// fast as the other live collections; |ms| is generous for a slow network.
async function arrives(fn, ms = 30000) {
  const t0 = Date.now();
  let last = null;
  const ok = await until(async () => (last = await fn()), ms);
  return { ok, ms: Date.now() - t0, last };
}
const activeTabId = (X) =>
  X.side.js(`(() => { const r = document.querySelector('[aria-selected="true"][data-key^="t"]'); return r ? Number(r.dataset.key.slice(1)) : 0; })()`);
async function openTab(X, url) {
  const before = await activeTabId(X);
  const r = await X.side.call('tabs.new', { url });
  check(!r.error, `${X.name}: tab opened`, r.message);
  let id = 0;
  await until(async () => (id = await activeTabId(X)) && id !== before, 10000);
  return id;
}
async function bail(what) {
  for (const X of [A, B]) {
    try {
      const d = await X.page.call('sync.diagnostics');
      console.log(`      ${X.name} collections: ${d.collections?.map((c) => `${c.name}:${c.records}/${c.pending}@${c.lastSeq}`).join(' ')}`);
      console.log(`      ${X.name} log: ${JSON.stringify(d.log?.slice(0, 8))}`);
      console.log(`      ${X.name} pinned: ${JSON.stringify(await state(X)).slice(0, 800)}`);
    } catch (e) {
      console.log(`      ${X.name}: ${e.message}`);
    }
  }
  console.log(`FAIL  stopped after: ${what}`);
  process.exit(1);
}

if (phase === 'main') {
  A = { side: await side(portA, 'A'), page: await page(portA, 'A'), name: 'A' };
  B = { side: await side(portB, 'B'), page: await page(portB, 'B'), name: 'B' };

  // --- A registers, B signs in ---
  const reg = await A.page.call('sync.register', { server, username, password: pw, password2: pw });
  check(!reg.error, 'A: register accepted', reg.message);
  await flowDone(A, 'A: account registered');
  check(await idle(A, 90000), 'A: first sync finished');
  const sin = await B.page.call('sync.signIn', { server, username, password: pw });
  check(!sin.error, 'B: sign-in accepted', sin.message);
  await flowDone(B, 'B: signed in');
  check(await idle(B, 90000), 'B: first sync finished');
  const types = (await status(B)).profiles?.find((p) => p.current)?.types ?? [];
  check(types.includes('pinnedtabs'), 'B: the "Pinned tabs" type is on by default', JSON.stringify(types));
  check(types.includes('ambient'), 'B: the "Ambient mixes" type is on by default', JSON.stringify(types));
  check(await until(async () => (await state(A)).syncing && (await state(B)).syncing, 30000), 'A and B: pinned tabs sync (model attached)');

  // ---------------------------------------------------------------- ambient mixes (AMB-011)
  const setMix = await A.side.call('ambient.setMix', { master: 0.7, layers: [{ sound: 'rain', volume: 0.6 }, { sound: 'wind', volume: 0.3 }] });
  check(!setMix.error && setMix.playing !== true, 'A: a mix set up (not playing)', JSON.stringify(setMix).slice(0, 200));
  const saved = await A.side.call('ambient.saveMix', { name: 'E2E rain' });
  check(typeof saved.id === 'number', 'A: mix saved', JSON.stringify(saved));
  let r = await arrives(async () => (await mixNames(B)).includes('E2E rain'));
  if (!check(r.ok, 'B: the new mix arrives', JSON.stringify(await mixNames(B)))) await bail('mix on B');
  console.log(`      mix visible on B ${r.ms} ms after saving on A`);
  const bMix = (await library(B)).mixes.find((m) => m.name === 'E2E rain');
  check(bMix?.mix?.master === 0.7 && sameList(bMix?.mix?.layers?.map((l) => [l.sound, l.volume]), [['rain', 0.6], ['wind', 0.3]]),
    'B: same sounds and volumes', JSON.stringify(bMix));
  const ren = await B.side.call('ambient.renameMix', { id: bMix.id, name: 'E2E storm' });
  check(!ren.error, 'B: mix renamed', ren.message);
  r = await arrives(async () => sameList(await mixNames(A), ['E2E storm']));
  check(r.ok, 'A: the new name follows', JSON.stringify(await mixNames(A)));
  console.log(`      rename visible on A after ${r.ms} ms`);
  // The default mix (account-wide): A picks the saved mix, B gets its own id for it.
  const aId = (await library(A)).mixes.find((m) => m.name === 'E2E storm')?.id;
  const def = await A.side.call('ambient.setSettings', { defaultMix: `mix:${aId}` });
  check(!def.error, 'A: the mix is the default', def.message);
  r = await arrives(async () => (await B.side.call('ambient.getSettings')).defaultMix === `mix:${bMix.id}`);
  check(r.ok, 'B: the default mix follows (B\'s own id)', JSON.stringify(await B.side.call('ambient.getSettings')));
  if (withYoutube) {
    const yt = await A.side.call('ambient.addYoutube', { url: 'https://www.youtube.com/watch?v=jNQXAC9IVRw', name: 'E2E lofi' });
    if (check(!yt.error && yt.id, 'A: a YouTube source added', JSON.stringify(yt).slice(0, 200))) {
      await A.side.call('ambient.setMix', { master: 0.8, layers: [{ sound: 'rain', volume: 0.4 }], yt: [{ source: yt.id, volume: 0.5 }] });
      const ytMix = await A.side.call('ambient.saveMix', { name: 'E2E lofi rain' });
      check(typeof ytMix.id === 'number', 'A: a mix with the YouTube source saved', JSON.stringify(ytMix));
      r = await arrives(async () => {
        const lib = await library(B);
        const src = lib.youtube?.find((s) => s.name === 'E2E lofi');
        const m = lib.mixes?.find((x) => x.name === 'E2E lofi rain');
        return src && m?.mix?.yt?.length === 1 && m.mix.yt[0].source === src.id;
      });
      check(r.ok, 'B: the YouTube source and its mix arrive (the layer names B\'s source)', JSON.stringify(await library(B)).slice(0, 400));
    }
  }
  const delA = await A.side.call('ambient.deleteMix', { id: aId });
  check(!delA.error, 'A: mix deleted', delA.message);
  r = await arrives(async () => !(await mixNames(B)).includes('E2E storm'));
  check(r.ok, 'B: the mix is deleted there too', JSON.stringify(await mixNames(B)));
  r = await arrives(async () => (await B.side.call('ambient.getSettings')).defaultMix === 'focus');
  check(r.ok, 'B: its default falls back to the built-in default', JSON.stringify(await B.side.call('ambient.getSettings')));

  // ---------------------------------------------------------------- pinned tabs (SYNC-050)
  const bActive = await activeTabId(B);
  const p1 = await openTab(A, u('one'));
  const pin1 = await A.side.call('tabs.pin', { id: p1, pinned: true });
  check(!pin1.error, 'A: tab pinned', pin1.message);
  r = await arrives(async () => (await pinned(B)).includes('/healthz?pt=one'));
  if (!check(r.ok, 'B: the pinned tab appears', JSON.stringify(await state(B)).slice(0, 400))) await bail('pinned on B');
  console.log(`      pinned tab visible on B ${r.ms} ms after pinning on A`);
  const bOne = (await state(B)).local.find((t) => t.url.endsWith('pt=one'));
  check(bOne?.sleeping === true && bOne?.active === false, 'B: it is asleep and not active', JSON.stringify(bOne));
  check((await activeTabId(B)) === bActive, 'B: the focus stayed on B\'s own tab');

  const p2 = await openTab(A, u('two'));
  await A.side.call('tabs.pin', { id: p2, pinned: true });
  r = await arrives(async () => sameList(await pinned(B), ['/healthz?pt=one', '/healthz?pt=two']));
  check(r.ok, 'B: the second pinned tab, in order', JSON.stringify(await pinned(B)));
  const mv = await A.side.call('tabs.move', { id: p2, index: 0 });
  check(!mv.error, 'A: pinned tab moved to the front', mv.message);
  r = await arrives(async () => sameList(await pinned(B), ['/healthz?pt=two', '/healthz?pt=one']));
  check(r.ok, 'B: the order follows', JSON.stringify(await pinned(B)));
  console.log(`      reorder visible on B after ${r.ms} ms`);

  await A.side.call('tabs.activate', { id: p1 });
  await until(async () => (await activeTabId(A)) === p1, 5000);
  const nav = await A.side.call('nav.go', { text: u('one-navigated') });
  check(!nav.error, 'A: navigated the pinned tab', nav.message);
  r = await arrives(async () => sameList(await pinned(B), ['/healthz?pt=two', '/healthz?pt=one-navigated']), 40000);
  check(r.ok, 'B: the navigation follows (same tab, new address)', JSON.stringify(await pinned(B)));
  const bTabs = (await state(B)).local.length;
  check(bTabs === 2, 'B: no extra tab from the navigation', `${bTabs}`);

  const un = await A.side.call('tabs.pin', { id: p1, pinned: false });
  check(!un.error, 'A: tab unpinned', un.message);
  r = await arrives(async () => {
    const s = await state(B);
    return sameList((s.local ?? []).map((t) => short(t.url)), ['/healthz?pt=two']) && (s.others ?? []).some((x) => x.endsWith('pt=one-navigated'));
  });
  check(r.ok, 'B: unpinned there too, and the tab stays open', JSON.stringify(await state(B)).slice(0, 500));

  const cl = await A.side.call('tabs.close', { id: p2 });
  check(!cl.error, 'A: pinned tab closed', cl.message);
  r = await arrives(async () => {
    const s = await state(B);
    return (s.local ?? []).length === 0 && !(s.others ?? []).some((x) => x.endsWith('pt=two'));
  });
  check(r.ok, 'B: closed there too', JSON.stringify(await state(B)).slice(0, 500));

  // B pins its own tab: it reaches A (both ways).
  const b3 = await openTab(B, u('from-b'));
  await B.side.call('tabs.pin', { id: b3, pinned: true });
  r = await arrives(async () => sameList(await pinned(A), ['/healthz?pt=from-b']));
  check(r.ok, 'A: B\'s pinned tab arrives', JSON.stringify(await pinned(A)));

  // ---------------------------------------------------------------- the switches
  const bProfile = (await status(B)).profiles?.find((p) => p.current);
  const off = await B.page.call('sync.setProfileSync', { dir: bProfile.dir, enabled: true, types: bProfile.types.filter((t) => t !== 'pinnedtabs' && t !== 'ambient') });
  const offTypes = off.profiles?.find((p) => p.current)?.types ?? [];
  check(!off.error && !offTypes.includes('pinnedtabs') && !offTypes.includes('ambient'), 'B: "Pinned tabs" and "Ambient mixes" switched off', JSON.stringify(off).slice(0, 200));
  check(await until(async () => !(await state(B)).syncing, 10000), 'B: pinned tabs no longer syncing');
  const p3 = await openTab(A, u('while-off'));
  await A.side.call('tabs.pin', { id: p3, pinned: true });
  await A.side.call('ambient.setMix', { master: 0.6, layers: [{ sound: 'fire', volume: 0.7 }] });
  await A.side.call('ambient.saveMix', { name: 'E2E while off' });
  check(await idle(A, 30000), 'A: uploaded');
  await B.page.call('sync.syncNow');
  await sleep(6000);
  check(!(await pinned(B)).includes('/healthz?pt=while-off'), 'B: with the switch off the pinned tab does not arrive');
  check(!(await mixNames(B)).includes('E2E while off'), 'B: with the switch off the mix does not arrive');
  const on = await B.page.call('sync.setProfileSync', { dir: bProfile.dir, enabled: true, types: bProfile.types });
  check(!on.error, 'B: switched on again');
  r = await arrives(async () => sameList(await pinned(B), ['/healthz?pt=from-b', '/healthz?pt=while-off']), 60000);
  check(r.ok, 'B: switched on, the pinned tab arrives (no duplicates)', JSON.stringify(await pinned(B)));
  r = await arrives(async () => (await mixNames(B)).includes('E2E while off'), 60000);
  check(r.ok, 'B: switched on, the mix arrives', JSON.stringify(await mixNames(B)));
  check(await idle(B, 30000), 'B: idle before the restart');
  check(await idle(A, 30000), 'A: idle before the restart');
  console.log(`STATE ${JSON.stringify({ pinned: await pinned(A), mixes: await mixNames(A) })}`);
  process.exit(failed ? 1 : 0);
}

if (phase === 'restart') {
  A = { side: await side(portA, 'A'), page: await page(portA, 'A'), name: 'A' };
  const bSide = await side(portB, 'B');
  // B was restarted without a start URL: session restore brought its pinned tabs back. Read them before anything
  // else, then open Settings for the sync bridge.
  const first = await until(async () => ((await bSide.call('pinsync.testState')).local ?? []).length > 0, 20000);
  const restored = ((await bSide.call('pinsync.testState')).local ?? []).map((t) => short(t.url));
  check(first, 'B: pinned tabs restored by the session', JSON.stringify(restored));
  await bSide.call('tabs.new', { url: 'veyra://settings/' });
  B = { side: bSide, page: await page(portB, 'B'), name: 'B' };
  check(await until(async () => (await state(B)).syncing, 60000), 'B: pinned tabs sync again after the restart');
  check(await idle(B, 60000), 'B: synced after the restart');
  await sleep(5000); // a reconcile after the startup settle time
  await B.page.call('sync.syncNow');
  await sleep(3000);
  const aPinned = await pinned(A);
  const bPinned = await pinned(B);
  check(sameList(bPinned, aPinned), 'B: the same pinned tabs as A after the restart', `${JSON.stringify(bPinned)} vs ${JSON.stringify(aPinned)}`);
  check(new Set(bPinned).size === bPinned.length, 'B: no duplicate pinned tabs', JSON.stringify(bPinned));
  check(sameList(await pinned(A), aPinned) && aPinned.length === 2, 'A: still two pinned tabs (nothing doubled by B\'s restart)', JSON.stringify(aPinned));
  check(sameList(await mixNames(B), await mixNames(A)), 'B: the same mixes as A after the restart', `${JSON.stringify(await mixNames(B))} vs ${JSON.stringify(await mixNames(A))}`);
  const st = (await state(B)).local ?? [];
  check(st.every((t) => t.mirrorId), 'B: every restored pinned tab kept its sync id', JSON.stringify(st));

  // --- clean up: delete the account (A), B is told ---
  const del = await A.page.call('sync.deleteAccount', { password: pw });
  check(!del.error, 'A: delete accepted', del.message);
  await flowDone(A, 'A: account deleted');
  check(await until(async () => (await status(B)).state === 'removed', 60000), 'B: removed after the account was deleted');
  process.exit(failed ? 1 : 0);
}

if (phase === 'cleanup') {
  // After a failed run: A deletes the test account (signing in first if it is not signed in any more).
  A = { side: await side(portA, 'A'), page: await page(portA, 'A'), name: 'A' };
  const s = await status(A);
  if (!s.username) {
    const sin = await A.page.call('sync.signIn', { server, username, password: pw });
    check(!sin.error, 'A: signed in to clean up', sin.message);
    await flowDone(A, 'A: signed in');
  }
  const del = await A.page.call('sync.deleteAccount', { password: pw });
  check(!del.error, 'A: delete accepted', del.message);
  await flowDone(A, 'A: account deleted');
  process.exit(failed ? 1 : 0);
}

console.log(`unknown phase ${phase}`);
process.exit(2);
