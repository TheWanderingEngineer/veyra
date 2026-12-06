// Reading list phase of tests/sync/sync_readinglist_e2e.ps1 (RL-002): two Veyra instances ("devices" A and B,
// separate user data) and a Veyra Sync server. A registers and saves pages (one from a tab, with an offline copy, two
// by URL); B signs in and gets them (without the offline copy); read state and progress written on one device reach
// the other; concurrent edits (a remove on B, read + progress on A) converge to the same list on both; an item
// added again after its removal comes back; switching "Reading list" off for the profile stops it syncing; then the
// account is deleted.
//   node sync_readinglist_cdp.mjs <portA> <portB> <serverUrl> <username> <shotsDir|"">
// Prints "PASS|FAIL <what>" lines and exits 1 on any failure. Drives the pages' own bridge (window.cefQuery) in the
// Settings tab and the sidebar of each window; no desktop input.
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
  const shot = async (file) => {
    if (!shotsDir) return;
    await sleep(400);
    const r = await send('Page.captureScreenshot', { format: 'png' });
    writeFileSync(join(shotsDir, file), Buffer.from(r.data, 'base64'));
    console.log(`      screenshot ${file}`);
  };
  return { js, call, until, shot, name };
}

const device = async (port, name) => ({
  page: await target(port, `${name} page`, (u) => u.startsWith('veyra://settings')),
  side: await target(port, `${name} sidebar`, (u) => u.startsWith('veyra://ui')),
  name,
});
const A = await device(portA, 'A');
const B = await device(portB, 'B');
const pw = 'amber reading 47 lamps';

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
const list = async (X) => (await X.side.call('readinglist.list')).items ?? [];
const summary = (items) =>
  items
    .map((i) => `${i.id.slice(0, 6)}:${i.read ? 'R' : 'U'}:${i.permille}:${i.title}`)
    .sort()
    .join('|');
async function diag(X) {
  const d = await X.page.call('sync.diagnostics');
  console.log(`      ${X.name} collections: ${d.collections?.map((c) => `${c.name}:${c.records}/${c.pending}@${c.lastSeq}`).join(' ')}`);
  console.log(`      ${X.name} log: ${JSON.stringify(d.log?.slice(0, 8))}`);
}
const activeTabId = (X) =>
  X.side.js(`(() => { const r = document.querySelector('[aria-selected="true"][data-key^="t"]'); return r ? Number(r.dataset.key.slice(1)) : 0; })()`);
async function openTab(X, url) {
  const before = await activeTabId(X);
  await X.side.call('tabs.new', { url });
  let id = 0;
  await X.side.until(async () => (id = await activeTabId(X)) && id !== before, 10000);
  return id;
}

// --- A: register, save three pages ---
const reg = await A.page.call('sync.register', { server, username, password: pw, password2: pw });
check(!reg.error, 'A: register accepted', reg.message);
await flowDone(A, 'A: account registered');
check(await idle(A, 90000), 'A: first sync finished');
const aTypes = (await status(A)).profiles?.find((p) => p.current)?.types ?? [];
check(aTypes.includes('readinglist'), 'A: "Reading list" is on for the profile by default', JSON.stringify(aTypes));
const tab = await openTab(A, `${base}/healthz?e2e=rl-tab`);
await A.side.until(async () => (await A.side.call('readinglist.tabState', { tabId: tab })).canSave === true, 10000);
const fromTab = await A.side.call('readinglist.add', { tabId: tab });
check(fromTab.created === true, 'A: page saved from a tab', JSON.stringify(fromTab).slice(0, 200));
const one = await A.side.call('readinglist.add', { url: `${base}/healthz?e2e=rl-one`, title: 'E2E one' });
const two = await A.side.call('readinglist.add', { url: `${base}/healthz?e2e=rl-two`, title: 'E2E two (عربي)' });
check(one.created && two.created, 'A: two links saved');
await A.side.call('readinglist.setProgress', { id: one.id, permille: 250 });
check(await idle(A, 30000), 'A: items uploaded');

// --- B: sign in, the items arrive ---
const sin = await B.page.call('sync.signIn', { server, username, password: pw });
check(!sin.error, 'B: sign-in accepted', sin.message);
await flowDone(B, 'B: signed in');
check(await idle(B, 90000), 'B: first sync finished');
let bItems = [];
const arrived = await B.side.until(async () => (bItems = await list(B)).length === 3, 60000);
if (!check(arrived, 'B: the three items arrive', summary(bItems))) {
  await diag(A);
  await diag(B);
}
const bOne = bItems.find((i) => i.id === one.id);
check(bOne?.title === 'E2E one' && bOne?.permille === 250, 'B: title and progress came along', JSON.stringify(bOne).slice(0, 200));
check(bItems.find((i) => i.id === two.id)?.title === 'E2E two (عربي)', 'B: non-Latin title intact');
const bTab = bItems.find((i) => i.id === fromTab.id);
check(!!bTab && bTab.offline === false, 'B: the offline copy is not synced', JSON.stringify(bTab).slice(0, 200));
check(summary(bItems).split('|').map((s) => s.split(':')[0]).join() === summary(await list(A)).split('|').map((s) => s.split(':')[0]).join(), 'B: same item IDs as A');

// --- read state and progress from B reach A ---
await B.side.call('readinglist.setRead', { id: two.id, read: true });
await B.side.call('readinglist.setProgress', { id: one.id, permille: 640 });
check(await idle(B, 30000), 'B: changes uploaded');
let aItems = [];
const got = await A.side.until(async () => {
  await A.page.call('sync.syncNow');
  aItems = await list(A);
  return aItems.find((i) => i.id === two.id)?.read === true && aItems.find((i) => i.id === one.id)?.permille === 640;
}, 60000);
check(got, 'A: read state and progress from B arrive', summary(aItems));

// --- concurrent edits: B removes "one" while A marks it read and moves on "fromTab" ---
await A.side.call('readinglist.setRead', { id: one.id, read: true });
await A.side.call('readinglist.setProgress', { id: fromTab.id, permille: 900 });
await sleep(50);
await B.side.call('readinglist.remove', { id: one.id });
await B.side.call('readinglist.setRead', { id: fromTab.id, read: true });
await Promise.all([idle(A, 30000), idle(B, 30000)]);
let sa = '';
let sb = '';
const converged = await A.side.until(async () => {
  await Promise.all([A.page.call('sync.syncNow'), B.page.call('sync.syncNow')]);
  sa = summary(await list(A));
  sb = summary(await list(B));
  return sa === sb && !sa.includes(one.id.slice(0, 6));
}, 60000);
check(converged, 'A and B converge after concurrent edits (the later remove wins)', `A=${sa} B=${sb}`);
const ft = (await list(A)).find((i) => i.id === fromTab.id);
check(ft?.read === true && ft?.permille === 900, 'both edits of the other item are kept (read from B, progress from A)', JSON.stringify(ft).slice(0, 200));

// --- added again after the remove: it comes back everywhere ---
const back = await A.side.call('readinglist.add', { url: `${base}/healthz?e2e=rl-one`, title: 'E2E one again' });
check(back.created === true && back.id === one.id, 'A: the removed page is added again (same ID)', JSON.stringify(back).slice(0, 200));
check(await idle(A, 30000), 'A: re-add uploaded');
check(await B.side.until(async () => {
  await B.page.call('sync.syncNow');
  const i = (await list(B)).find((x) => x.id === one.id);
  return i && i.title === 'E2E one again' && !i.read;
}, 60000), 'B: the item is back, unread, with its new title');

// The sheet on B shows the synced items (screenshot).
await B.side.js(`document.dispatchEvent(new Event('veyra:reading-list'))`);
await B.side.until(async () => (await B.side.js(`document.querySelectorAll('.sheet .item').length`)) === 3, 8000);
await B.side.shot('sync-readinglist-sheet-b.png');
await B.side.js(`document.querySelector('.sheet .icon-btn[aria-label=Close]')?.click()`);

// --- the per-type switch: B turns "Reading list" off; a new item on A no longer reaches B ---
const bProfile = (await status(B)).profiles?.find((p) => p.current);
const off = await B.page.call('sync.setProfileSync', { dir: bProfile.dir, enabled: true, types: bProfile.types.filter((t) => t !== 'readinglist') });
check(!off.error && !(off.profiles?.find((p) => p.current)?.types ?? []).includes('readinglist'), 'B: "Reading list" switched off', JSON.stringify(off).slice(0, 200));
const late = await A.side.call('readinglist.add', { url: `${base}/healthz?e2e=rl-late`, title: 'E2E late' });
check(await idle(A, 30000), 'A: late item uploaded');
await idle(B, 30000);
await sleep(4000);
check(!(await list(B)).some((i) => i.id === late.id), 'B: with the switch off the new item does not arrive');
const on = await B.page.call('sync.setProfileSync', { dir: bProfile.dir, enabled: true, types: bProfile.types });
check(!on.error, 'B: "Reading list" switched on again');
check(await B.side.until(async () => {
  await B.page.call('sync.syncNow');
  return (await list(B)).some((i) => i.id === late.id);
}, 60000), 'B: switched on again, the item arrives');

// --- clean up: delete the account (A), B is told ---
const del = await A.page.call('sync.deleteAccount', { password: pw });
check(!del.error, 'A: delete accepted', del.message);
await flowDone(A, 'A: account deleted');
check(await B.page.until(async () => (await status(B)).state === 'removed', 60000), 'B: removed after the account was deleted');
check((await list(B)).length === 4, 'B: the local reading list stays after sign-out');
process.exit(failed ? 1 : 0);
