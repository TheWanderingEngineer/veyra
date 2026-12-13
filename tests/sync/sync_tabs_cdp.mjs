// Tabs phase of tests/sync/sync_tabs_e2e.ps1 (SYNC-011, SYNC-012): two Veyra instances ("devices" A and B, separate
// user data) and a Veyra Sync server. A registers and opens tabs (one pinned, one renamed, two in a named group); B
// signs in and finds them under "Tabs from other devices" (synctabs.list, the section under its own tabs and the
// sheet in its sidebar); B sends a
// page to A ("Send to device"); A shows the received-tab card in its sidebar, opening it removes it and deletes the
// message on the server (the sender sees the collection move on); then the account is deleted.
//   node sync_tabs_cdp.mjs <portA> <portB> <serverUrl> <username> <shotsDir|"">
// Prints "PASS|FAIL <what>" lines and exits 1 on any failure. Drives the pages' own bridge (window.cefQuery) in the
// Settings tab and in the sidebar of each window; no desktop input. Screenshots (sidebar only, light and dark) go to
// <shotsDir> when given.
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
    await sleep(400); // Animations settle.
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
const pw = 'cedar lantern 58 drifts';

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
// The id of the window's selected tab row (sidebar DOM: data-key="t<id>").
const activeTabId = (X) =>
  X.side.js(`(() => { const r = document.querySelector('[aria-selected="true"][data-key^="t"]'); return r ? Number(r.dataset.key.slice(1)) : 0; })()`);
async function openTab(X, url) {
  const before = await activeTabId(X);
  const r = await X.side.call('tabs.new', { url });
  check(!r.error, `${X.name}: tab opened`, r.message);
  let id = 0;
  await X.side.until(async () => (id = await activeTabId(X)) && id !== before, 10000);
  return id;
}
const theme = (X, value) => X.page.call('settings.set', { key: 'appearance.theme', value });

// --- A: register, then open tabs (pinned, renamed, grouped) ---
const reg = await A.page.call('sync.register', { server, username, password: pw, password2: pw });
check(!reg.error, 'A: register accepted', reg.message);
await flowDone(A, 'A: account registered');
check(await idle(A, 90000), 'A: first sync finished');
const aDevice = (await status(A)).deviceId;
const pinned = await openTab(A, `${base}/healthz?e2e=pinned`);
const renamed = await openTab(A, `${base}/healthz?e2e=renamed`);
const g1 = await openTab(A, `${base}/v1/info?e2e=group1`);
const g2 = await openTab(A, `${base}/v1/info?e2e=group2`);
check(pinned && renamed && g1 && g2, 'A: four tabs open', JSON.stringify([pinned, renamed, g1, g2]));
const pin = await A.side.call('tabs.pin', { id: pinned, pinned: true });
check(!pin.error, 'A: tab pinned', pin.message);
const ren = await A.side.call('tabs.rename', { id: renamed, name: 'E2E renamed tab' });
check(!ren.error, 'A: tab renamed', ren.message);
const grp = await A.side.call('groups.create', { ids: [g1, g2], title: 'E2E group', color: 'cyan' });
check(typeof grp.id === 'number', 'A: tab group created', JSON.stringify(grp));
// A private window's tabs never reach the record (INC-001): nothing to open here, the session model never sees them.
const t0 = Date.now();

// --- B: sign in, A's tabs arrive ---
const sin = await B.page.call('sync.signIn', { server, username, password: pw });
check(!sin.error, 'B: sign-in accepted', sin.message);
await flowDone(B, 'B: signed in');
check(await idle(B, 90000), 'B: first sync finished');
const bDevice = (await status(B)).deviceId;
let list = null;
const arrived = await B.side.until(async () => {
  list = await B.side.call('synctabs.list');
  const d = list.devices?.find((x) => x.id === aDevice);
  const tabs = d?.windows?.flatMap((w) => w.tabs) ?? [];
  return tabs.some((t) => t.title === 'E2E renamed tab') && tabs.some((t) => t.group) && tabs.some((t) => t.pinned);
}, 60000);
if (!check(arrived, 'B: A\'s tabs arrive (pinned, renamed, grouped)', JSON.stringify(list).slice(0, 400))) {
  for (const X of [A, B]) {
    const d = await X.page.call('sync.diagnostics');
    console.log(`      ${X.name} collections: ${d.collections?.map((c) => `${c.name}:${c.records}/${c.pending}@${c.lastSeq}`).join(' ')}`);
    console.log(`      ${X.name} log: ${JSON.stringify(d.log?.slice(0, 8))}`);
    console.log(`      ${X.name} status: ${JSON.stringify(await status(X)).slice(0, 600)}`);
  }
}
console.log(`      A's tabs reached B ${Math.round((Date.now() - t0) / 1000)} s after the last change (incl. B's sign-in)`);
if (arrived) {
  const d = list.devices.find((x) => x.id === aDevice);
  const w = d.windows[0];
  check(list.state === 'ok' && !d.stale && d.updated > 0 && typeof d.name === 'string' && d.name.length > 0, 'B: device name and update time', JSON.stringify({ name: d.name, updated: d.updated }));
  check(w.groups.some((g) => g.title === 'E2E group' && g.color === 'cyan'), 'B: group name and color', JSON.stringify(w.groups));
  check(!w.tabs.some((t) => t.url.startsWith('veyra:')), 'B: internal pages are not synced');
  check(!list.devices.some((x) => x.id === bDevice), 'B: its own tabs are not listed');
}
// A tab change on A reaches B after the debounce.
const late = await openTab(A, `${base}/healthz?e2e=late`);
const tLate = Date.now();
const lateOk = await B.side.until(async () => {
  const l = await B.side.call('synctabs.list');
  return l.devices?.find((x) => x.id === aDevice)?.windows?.some((w) => w.tabs.some((t) => t.url.endsWith('e2e=late')));
}, 30000);
check(lateOk, 'B: a new tab on A arrives after the debounce');
console.log(`      new tab on A visible on B after ${((Date.now() - tLate) / 1000).toFixed(1)} s`);
void late;

// The section in B's sidebar under its own tabs (SidebarSynced.svelte): A's device, its tabs and group, folding
// remembered (synctabs.list folded), Hide from sidebar / back, hidden in the collapsed rail, a click opens a copy.
const sec = (expr) => B.side.js(`(() => { const s = document.querySelector('[data-synctabs-slot] .synced'); ${expr} })()`);
const head = `s?.querySelector('[data-sk="d:${aDevice}"]')`;
check(await B.side.until(async () => sec(`return !!s && !!${head} && s.innerText.includes('E2E renamed tab');`), 15000), 'B: the sidebar section lists A\'s tabs under B\'s own');
check(await sec(`return [...s.querySelectorAll('.glabel')].some((g) => g.innerText.includes('E2E group'));`), 'B: the section shows A\'s group');
check(await sec(`return s.querySelector('[role=tree]')?.getAttribute('aria-labelledby') === 'synced-caption' && ${head}.getAttribute('aria-expanded') === 'true';`), 'B: the section is a labelled tree, A expanded');
await theme(B, 'light');
await sleep(1200);
await B.side.js(`document.querySelector('[data-synctabs-slot] .synced')?.scrollIntoView()`);
await B.side.shot('synctabs-sidebar-light.png');
await theme(B, 'dark');
await sleep(1200);
await B.side.shot('synctabs-sidebar-dark.png');
await sec(`${head}.click();`);
const foldedOk = await B.side.until(async () => (await sec(`return ${head}?.getAttribute('aria-expanded');`)) === 'false' && (await B.side.call('synctabs.list')).folded?.[aDevice] === true, 5000);
check(foldedOk, 'B: folding A is shown and remembered (synctabs.list folded)');
await sec(`${head}.click();`);
check(await B.side.until(async () => (await B.side.call('synctabs.list')).folded?.[aDevice] === false, 5000), 'B: unfolding A is remembered');
await B.side.call('synctabs.setSidebar', { show: false });
check(await B.side.until(async () => !(await sec(`return !!s;`)), 5000), 'B: "Hide from sidebar" hides the section');
await B.side.call('synctabs.setSidebar', { show: true });
check(await B.side.until(async () => sec(`return !!s && !!${head};`), 5000), 'B: switched on again, the section is back');
await B.side.call('sidebar.setCollapsed', { collapsed: true });
check(await B.side.until(async () => sec(`return !!s && getComputedStyle(s).display === 'none';`), 5000), 'B: hidden in the collapsed rail');
await B.side.call('sidebar.setCollapsed', { collapsed: false });
check(await B.side.until(async () => sec(`return !!s && getComputedStyle(s).display !== 'none';`), 5000), 'B: back when the panel expands');
const beforeOpen = await activeTabId(B);
await sec(`[...s.querySelectorAll('.tab')].find((r) => r.dataset.url?.endsWith('e2e=late'))?.click();`);
const openedCopy = await B.side.until(async () => {
  const id = await activeTabId(B);
  return id && id !== beforeOpen && (await B.side.js(`document.querySelector('[aria-selected="true"][data-key^="t"]')?.title ?? ''`)).length > 0;
}, 10000);
check(openedCopy, 'B: a click on A\'s tab opens a copy in B');
await theme(B, 'light');

// The sheet in B's sidebar, light and dark. The theme is set first: a settings change syncs to A, and a window
// activation change there closes B's open menus and sheets (lib/dismiss.ts), like a click elsewhere would.
const openSheet = async () => {
  await B.side.js(`document.dispatchEvent(new Event('veyra:synced-tabs'))`);
  return B.side.until(async () => B.side.js(`!!document.querySelector('.sheet') && document.querySelectorAll('.sheet .row').length >= 4`), 10000);
};
const closeSheet = async () => {
  await B.side.js(`document.querySelector('.sheet .icon-btn')?.click()`);
  return B.side.until(async () => !(await B.side.js(`!!document.querySelector('.sheet')`)), 5000);
};
await theme(B, 'light');
await sleep(1500);
check(await openSheet(), 'B: the "Tabs from other devices" sheet lists A\'s tabs');
await B.side.shot('synctabs-panel-light.png');
check(await closeSheet(), 'B: the sheet closes');
await theme(B, 'dark');
await sleep(1500);
check(await openSheet(), 'B: the sheet opens again (dark)');
await B.side.shot('synctabs-panel-dark.png');
// Search filter.
await B.side.js(`(() => { const i = document.querySelector('.sheet input[type=search]'); if (!i) return; i.value = 'renamed'; i.dispatchEvent(new Event('input', { bubbles: true })); })()`);
check(await B.side.until(async () => (await B.side.js(`document.querySelectorAll('.sheet .row').length`)) === 1, 5000), 'B: the search keeps one tab');
await B.side.shot('synctabs-panel-search-dark.png');
await closeSheet();
await theme(B, 'light');

// The tab menu's "Send to device…" list (B's own settings tab: internal pages can't be sent, so it is disabled;
// a web tab gets the device list).
const bWeb = await openTab(B, `${base}/healthz?e2e=menu`);
await B.side.js(`document.querySelector('[data-key="t${bWeb}"]').dispatchEvent(new MouseEvent('contextmenu', { bubbles: true, clientX: 60, clientY: 200 }))`);
const sendItem = await B.side.until(async () => B.side.js(`[...document.querySelectorAll('[role=menuitem]')].some((b) => b.textContent.trim() === 'Send to device…')`), 8000);
check(sendItem, 'B: the tab menu offers "Send to device…"');
if (sendItem) {
  await B.side.js(`[...document.querySelectorAll('[role=menuitem]')].find((b) => b.textContent.trim() === 'Send to device…').click()`);
  // A submenu (UI-052): the devices in a flyout next to (or, in a narrow sidebar, under) the item.
  const listed = await B.side.until(async () => B.side.js(`document.querySelectorAll('.tab-flyout [role=menuitem]').length > 0`), 5000);
  check(listed, 'B: "Send to device…" lists the devices (its flyout)');
  await B.side.shot('synctabs-send-menu-light.png');
  await B.side.js(`document.querySelector('.tab-flyout')?.dispatchEvent(new KeyboardEvent('keydown', { key: 'Escape', bubbles: true }))`);
  await B.side.js(`document.querySelector('[role=menu]')?.dispatchEvent(new KeyboardEvent('keydown', { key: 'Escape', bubbles: true }))`);
  await B.side.js(`document.querySelector('[role=menu]')?.dispatchEvent(new KeyboardEvent('keydown', { key: 'Escape', bubbles: true }))`);
}

// --- B sends a page to A ---
const targets = await B.side.call('synctabs.devices');
check(targets.signedIn === true && targets.devices?.some((d) => d.id === aDevice) && !targets.devices.some((d) => d.id === bDevice), 'B: A is a send target, B is not', JSON.stringify(targets).slice(0, 300));
const bad = await B.side.call('synctabs.send', { deviceId: aDevice, url: 'file:///C:/Windows/win.ini' });
check(bad.error === 409, 'B: a file: URL is refused', JSON.stringify(bad));
const self = await B.side.call('synctabs.send', { deviceId: bDevice, url: `${base}/healthz` });
check(!!self.error, 'B: sending to itself is refused', JSON.stringify(self));
const bTab = await openTab(B, `${base}/healthz?e2e=sent-from-b`);
const sent = await B.side.call('synctabs.send', { deviceId: aDevice, tabId: bTab });
check(sent.ok === true, 'B: tab sent to A', JSON.stringify(sent));
const tSent = Date.now();
check(await idle(B, 30000), 'B: the message is uploaded');
const bDiag = async () => (await B.page.call('sync.diagnostics')).collections?.find((c) => c.name === 'send_tab');
const seqAfterSend = (await bDiag())?.lastSeq ?? 0;

// --- A: the card appears in A's sidebar; opening it deletes the message ---
let recv = null;
const got = await A.side.until(async () => {
  recv = await A.side.call('synctabs.received');
  return recv.items?.some((t) => t.url.endsWith('e2e=sent-from-b'));
}, 60000);
check(got, 'A: the sent tab arrives', JSON.stringify(recv).slice(0, 300));
console.log(`      sent tab on A after ${((Date.now() - tSent) / 1000).toFixed(1)} s`);
check(await A.side.until(async () => A.side.js(`!!document.querySelector('.incoming')`), 10000), 'A: the received-tab card is shown in the active window');
const cardText = await A.side.js(`document.querySelector('.incoming')?.innerText ?? ''`);
check(/Tab from/.test(cardText) && /Open/.test(cardText) && /Dismiss/.test(cardText), 'A: card says where it is from, with Open and Dismiss', cardText.replace(/\s+/g, ' '));
await theme(A, 'light');
await A.side.shot('synctabs-received-light.png');
await theme(A, 'dark');
await A.side.shot('synctabs-received-dark.png');
await theme(A, 'light');
const item = recv?.items?.find((t) => t.url.endsWith('e2e=sent-from-b'));
const before = await activeTabId(A);
await A.side.js(`document.querySelector('.incoming .btn.primary').click()`);
check(await A.side.until(async () => (await activeTabId(A)) !== before, 10000), 'A: Open opens it in a new tab');
check(await A.side.until(async () => !(await A.side.js(`!!document.querySelector('.incoming')`)), 10000), 'A: the card goes away');
check(await A.side.until(async () => !(await A.side.call('synctabs.received')).items?.length, 10000), 'A: nothing left to show');
const again = await A.side.call('synctabs.openReceived', { id: item?.id ?? 'x' });
check(again.error === 404, 'A: it can be opened only once', JSON.stringify(again));
check(await idle(A, 30000), 'A: the delete is uploaded');
// The sender sees the collection move on: the target's delete is a second write of the message.
const moved = await B.page.until(async () => {
  await B.page.call('sync.syncNow');
  return ((await bDiag())?.lastSeq ?? 0) > seqAfterSend;
}, 30000);
check(moved, 'the message was deleted on the server (send_tab seq moved on after A opened it)', `${seqAfterSend} -> ${(await bDiag())?.lastSeq}`);

// Dismiss: a second message, dismissed without opening.
const sent2 = await B.side.call('synctabs.send', { deviceId: aDevice, url: `${base}/healthz?e2e=dismiss`, title: 'Dismiss me' });
check(sent2.ok === true, 'B: second tab sent');
check(await A.side.until(async () => A.side.js(`!!document.querySelector('.incoming')`), 60000), 'A: second card shown');
await A.side.js(`[...document.querySelectorAll('.incoming .btn')].find((b) => b.textContent.trim() === 'Dismiss').click()`);
check(await A.side.until(async () => !(await A.side.call('synctabs.received')).items?.length, 10000), 'A: dismissed');

// --- clean up: delete the account (A), B is told ---
const del = await A.page.call('sync.deleteAccount', { password: pw });
check(!del.error, 'A: delete accepted', del.message);
await flowDone(A, 'A: account deleted');
check(await B.page.until(async () => (await status(B)).state === 'removed', 60000), 'B: removed after the account was deleted');
const off = await B.side.call('synctabs.list');
check(off.state === 'signed_out' && !off.devices?.length, 'B: signed out shows no tabs', JSON.stringify(off).slice(0, 200));
check(await B.side.until(async () => !(await sec(`return !!s;`)), 10000), 'B: the sidebar section is gone once signed out');
process.exit(failed ? 1 : 0);
