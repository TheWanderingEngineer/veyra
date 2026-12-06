// Driver of tests/sync/sharedgroups_e2e.ps1 (SYNC-018, mirrored tab groups): two Veyra instances ("devices" A and B,
// separate user data) and a Veyra Sync server. A registers, B signs in; A mirrors a group and it appears on B with
// sleeping tabs and without taking B's focus; then tabs are opened, closed, moved and navigated and the group is
// renamed on both sides and both converge; "Stop mirroring" keeps the group on the other device as a normal group
// or closes it there; the account is deleted at the end.
//   node sharedgroups_cdp.mjs <portA> <portB> <serverUrl> <username> <shotsDir|"">
// Prints "PASS|FAIL <what>" lines and exits 1 on any failure. Drives the pages' own bridge (window.cefQuery) in the
// Settings tab and the sidebar of each window, and reads the mirrored groups with the test-only
// sharedgroups.testState (VEYRA_TEST_HOOKS builds); no desktop input.
import { mkdirSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';

const [portA, portB, server, username, shotsDir] = process.argv.slice(2);
const base = server.replace(/\/$/, '');
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
let failed = 0;
const check = (ok, what, detail = '') => {
  console.log(`${ok ? 'PASS' : 'FAIL'}  ${what}${!ok && detail ? ` (${detail})` : ''}`);
  if (!ok) failed++;
  return ok;
};
if (shotsDir) mkdirSync(shotsDir, { recursive: true });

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
  const shot = async (file) => {
    if (!shotsDir) return;
    await sleep(400); // Animations settle.
    const r = await send('Page.captureScreenshot', { format: 'png' });
    writeFileSync(join(shotsDir, file), Buffer.from(r.data, 'base64'));
    console.log(`      screenshot ${file}`);
  };
  return { js, call, shot, name };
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

const device = async (port, name) => ({
  page: await target(port, `${name} page`, (u) => u.startsWith('veyra://settings')),
  side: await target(port, `${name} sidebar`, (u) => u.startsWith('veyra://ui')),
  name,
});
const A = await device(portA, 'A');
const B = await device(portB, 'B');
const pw = 'cedar lantern 58 drifts';

const status = (X) => X.page.call('sync.status');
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
const state = (X) => X.side.call('sharedgroups.testState');
// The mirrored group with this mirror id in X (local windows), or undefined.
const localGroup = async (X, mid) => (await state(X)).local?.find((g) => g.mirrorId === mid);
const urls = (g) => (g?.tabs ?? []).map((t) => t.url.replace(base, ''));
// Waits until fn(X's state) is true, asking both devices to sync now and then (the engine syncs on its own after a
// change; this only shortens the wait for the other side's poll).
async function converge(X, fn, ms = 60000) {
  let n = 0;
  let last = null;
  const ok = await until(async () => {
    if (n++ % 6 === 0) {
      await A.page.call('sync.syncNow');
      await B.page.call('sync.syncNow');
    }
    last = await state(X);
    return fn(last);
  }, ms);
  return { ok, last };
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
const theme = (X, value) => X.page.call('settings.set', { key: 'appearance.theme', value });
const u = (q) => `${base}/healthz?sg=${q}`;
const sameList = (a, b) => JSON.stringify(a) === JSON.stringify(b);
// Prints both devices' state and stops (the later steps build on this one).
async function bail(what) {
  for (const X of [A, B]) {
    const d = await X.page.call('sync.diagnostics');
    console.log(`      ${X.name} collections: ${d.collections?.map((c) => `${c.name}:${c.records}/${c.pending}@${c.lastSeq}`).join(' ')}`);
    console.log(`      ${X.name} log: ${JSON.stringify(d.log?.slice(0, 8))}`);
    console.log(`      ${X.name} mirrored: ${JSON.stringify(await state(X)).slice(0, 800)}`);
  }
  console.log(`FAIL  stopped after: ${what}`);
  process.exit(1);
}

// --- A registers, B signs in ---
const reg = await A.page.call('sync.register', { server, username, password: pw, password2: pw });
check(!reg.error, 'A: register accepted', reg.message);
await flowDone(A, 'A: account registered');
check(await idle(A, 90000), 'A: first sync finished');
const sin = await B.page.call('sync.signIn', { server, username, password: pw });
check(!sin.error, 'B: sign-in accepted', sin.message);
await flowDone(B, 'B: signed in');
check(await idle(B, 90000), 'B: first sync finished');
check((await status(B)).profiles?.find((p) => p.current)?.types?.includes('sharedgroups'), 'B: the "Mirrored tab groups" type is on by default');
check(await until(async () => (await state(A)).syncing && (await state(B)).syncing, 30000), 'A and B: mirroring is available (syncing)');
const bStatus = await B.side.call('sharedgroups.status');
check(bStatus.available === true && bStatus.syncing === true && bStatus.max === 10, 'B: sharedgroups.status', JSON.stringify(bStatus));

// --- A: a normal group, then mirrored ---
const a1 = await openTab(A, u('one'));
const a2 = await openTab(A, u('two'));
const grp = await A.side.call('groups.create', { ids: [a1, a2], title: 'Mirror E2E', color: 'cyan' });
check(typeof grp.id === 'number', 'A: tab group created', JSON.stringify(grp));
const gA = grp.id;
const plain = await A.side.call('sharedgroups.mirror', { id: 99999 });
check(plain.error === 404, 'A: mirroring an unknown group is refused', JSON.stringify(plain));
const bActiveBefore = await activeTabId(B);
const mir = await A.side.call('sharedgroups.mirror', { id: gA });
check(mir.ok === true, 'A: "Mirror on all devices"', JSON.stringify(mir));
let mid = '';
if (!check(await until(async () => !!(mid = (await state(A)).local?.find((g) => g.id === gA)?.mirrorId ?? ''), 5000), 'A: the group has a mirror id')) await bail('mirror id');
check(await until(async () => A.side.js(`!!document.querySelector('[data-key="g${gA}"] [data-mirror="on"]')`), 5000), 'A: the group header shows the mirror mark');
const t0 = Date.now();

// --- B: the group appears, tabs asleep, focus kept ---
let r = await converge(B, (s) => sameList(urls(s.local?.find((g) => g.mirrorId === mid)), ['/healthz?sg=one', '/healthz?sg=two']));
if (!check(r.ok, 'B: the mirrored group appears with both tabs in order', JSON.stringify(r.last).slice(0, 500))) await bail('group on B');
console.log(`      group visible on B ${((Date.now() - t0) / 1000).toFixed(1)} s after mirroring on A`);
let gB = r.last.local?.find((g) => g.mirrorId === mid);
check(gB?.title === 'Mirror E2E' && gB?.color === 'cyan', 'B: name and color', JSON.stringify(gB));
check(gB?.tabs.every((t) => t.sleeping && !t.active), 'B: the new tabs are asleep, none active', JSON.stringify(gB?.tabs));
check((await activeTabId(B)) === bActiveBefore, 'B: the focus stayed on B\'s own tab');
check(await until(async () => B.side.js(`!!document.querySelector('[data-key="g${gB?.id}"] [data-mirror="on"]')`), 5000), 'B: the group header shows the mirror mark');
for (const [X, g] of [[A, gA], [B, gB?.id]]) {
  for (const t of ['light', 'dark']) {
    await theme(X, t);
    await sleep(1200);
    await X.side.js(`document.querySelector('[data-key="g${g}"]')?.scrollIntoView()`);
    await X.side.shot(`sharedgroups-${X.name}-${t}.png`);
  }
  await theme(X, 'light');
}

// --- B opens a tab in the group -> A ---
const b3 = await openTab(B, u('three'));
const add = await B.side.call('groups.addTabs', { id: gB.id, ids: [b3] });
check(!add.error, 'B: a tab moved into the mirrored group', add.message);
const aActive = await activeTabId(A);
r = await converge(A, (s) => sameList(urls(s.local?.find((g) => g.mirrorId === mid)), ['/healthz?sg=one', '/healthz?sg=two', '/healthz?sg=three']));
if (!check(r.ok, 'A: B\'s new tab opens in the group', JSON.stringify(r.last?.local).slice(0, 500))) await bail('A: B\'s new tab opens in the group');
check((await activeTabId(A)) === aActive, 'A: the focus stayed where it was');

// --- A closes a tab -> B ---
const cl = await A.side.call('tabs.close', { id: a1 });
check(!cl.error, 'A: tab closed', cl.message);
r = await converge(B, (s) => sameList(urls(s.local?.find((g) => g.mirrorId === mid)), ['/healthz?sg=two', '/healthz?sg=three']));
if (!check(r.ok, 'B: the closed tab closes there too', JSON.stringify(r.last?.local).slice(0, 500))) await bail('B: the closed tab closes there too');

// --- B navigates a tab (it wakes on activate) -> A updates the URL ---
gB = r.last.local.find((g) => g.mirrorId === mid);
const bTwo = gB.tabs.find((t) => t.url.endsWith('sg=two')).id;
await B.side.call('tabs.activate', { id: bTwo });
await until(async () => (await activeTabId(B)) === bTwo, 5000);
await sleep(1500);
// A is on the same tab (closing "one" made "two" A's active tab): the new URL waits until A leaves it.
const aTwo = (await localGroup(A, mid))?.tabs.find((t) => t.url.endsWith('sg=two'));
check(aTwo?.active === true, 'A: is on the tab B navigates', JSON.stringify(aTwo));
const nav = await B.side.call('nav.go', { text: u('two-navigated') });
check(!nav.error, 'B: navigated the tab', nav.message);
r = await converge(A, (s) => s.view?.some((g) => g.tabs.some((t) => t.url.endsWith('sg=two-navigated'))));
check(r.ok, 'A: the new URL is in the account view');
await sleep(4000);
check(urls(await localGroup(A, mid))[0] === '/healthz?sg=two', 'A: the tab A is on was not navigated under it');
await openTab(A, u('elsewhere'));  // A leaves the tab (a tab outside the group)
r = await converge(A,(s) => sameList(urls(s.local?.find((g) => g.mirrorId === mid)), ['/healthz?sg=two-navigated', '/healthz?sg=three']));
if (!check(r.ok, 'A: the URL follows', JSON.stringify(r.last?.local).slice(0, 500))) await bail('A: the URL follows');
const aTabs = r.last.local.find((g) => g.mirrorId === mid).tabs;
check(aTabs.length === 2, 'A: no extra tab from the navigation');

// --- A moves a tab (reorder) -> B ---
const aThree = aTabs.find((t) => t.url.endsWith('sg=three')).id;
const aStart = await A.side.js(`(() => { const rows = [...document.querySelectorAll('[data-key^="t"]')]; return rows.findIndex((r) => r.dataset.key === 't${aTabs[0].id}'); })()`);
const mv = await A.side.call('tabs.move', { id: aThree, index: Math.max(0, aStart), group: gA });
check(!mv.error, 'A: tab moved to the front of the group', mv.message);
r = await converge(B, (s) => sameList(urls(s.local?.find((g) => g.mirrorId === mid)), ['/healthz?sg=three', '/healthz?sg=two-navigated']));
if (!check(r.ok, 'B: the order follows', JSON.stringify(r.last?.local).slice(0, 500))) await bail('B: the order follows');

// --- B renames and recolors -> A ---
const up = await B.side.call('groups.update', { id: gB.id, title: 'Mirror E2E renamed', color: 'pink' });
check(!up.error, 'B: group renamed and recolored', up.message);
r = await converge(A, (s) => {
  const g = s.local?.find((x) => x.mirrorId === mid);
  return g?.title === 'Mirror E2E renamed' && g?.color === 'pink';
});
if (!check(r.ok, 'A: name and color follow', JSON.stringify(r.last?.local).slice(0, 300))) await bail('A: name and color follow');
const [vA, vB] = [await state(A), await state(B)];
check(sameList(vA.view, vB.view), 'A and B: same account view', `${JSON.stringify(vA.view)} vs ${JSON.stringify(vB.view)}`);

// --- Stop mirroring on A, keep it on B ---
const stop1 = await A.side.call('sharedgroups.stop', { id: gA, closeElsewhere: false });
check(stop1.ok === true, 'A: "Stop mirroring" (keep on other devices)', JSON.stringify(stop1));
r = await converge(B, (s) => !s.local?.some((g) => g.mirrorId === mid) && !s.view?.some((g) => g.id === mid));
if (!check(r.ok, 'B: the group is no longer mirrored', JSON.stringify(r.last).slice(0, 300))) await bail('B: the group is no longer mirrored');
check(await B.side.js(`!!document.querySelector('[data-key="g${gB.id}"]') && !document.querySelector('[data-key="g${gB.id}"] [data-mirror]')`), 'B: it stays as a normal group');
check(await A.side.js(`!!document.querySelector('[data-key="g${gA}"]') && !document.querySelector('[data-key="g${gA}"] [data-mirror]')`), 'A: it stays as a normal group');
check((await state(A)).local?.length === 0, 'A: nothing mirrored any more');

// --- A second group, stopped with "close on other devices" ---
const c1 = await openTab(A, u('close-one'));
const grp2 = await A.side.call('groups.create', { ids: [c1], title: 'Close me', color: 'green' });
const mir2 = await A.side.call('sharedgroups.mirror', { id: grp2.id });
check(mir2.ok === true, 'A: second group mirrored', JSON.stringify(mir2));
let mid2 = '';
await until(async () => !!(mid2 = (await state(A)).local?.find((g) => g.id === grp2.id)?.mirrorId ?? ''), 5000);
r = await converge(B, (s) => s.local?.some((g) => g.mirrorId === mid2 && g.tabs.length === 1));
if (!check(r.ok, 'B: the second group arrives', JSON.stringify(r.last?.local).slice(0, 300))) await bail('B: the second group arrives');
const gB2 = r.last.local?.find((g) => g.mirrorId === mid2)?.id;
const stop2 = await A.side.call('sharedgroups.stop', { id: grp2.id, closeElsewhere: true });
check(stop2.ok === true, 'A: "Stop mirroring" (close on other devices)', JSON.stringify(stop2));
r = await converge(B, (s) => !s.local?.some((g) => g.mirrorId === mid2));
check(r.ok, 'B: the group is gone from mirroring');
check(await until(async () => !(await B.side.js(`!!document.querySelector('[data-key="g${gB2}"]')`)), 10000), 'B: its tabs were closed');
check(await A.side.js(`!!document.querySelector('[data-key="g${grp2.id}"]')`), 'A: keeps it as a normal group');

// --- clean up: delete the account (A), B is told ---
const del = await A.page.call('sync.deleteAccount', { password: pw });
check(!del.error, 'A: delete accepted', del.message);
await flowDone(A, 'A: account deleted');
check(await until(async () => (await status(B)).state === 'removed', 60000), 'B: removed after the account was deleted');
process.exit(failed ? 1 : 0);
