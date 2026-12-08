// Drives a Veyra test build over its test-only CDP port (TST-003) for tests/session/session_e2e.ps1 (Windows) and
// tests/session/session_e2e_mac.sh:
//   node session_cdp.mjs <port> <win|mac> <phase> <pagesPort> [reportZip]
// Pages come from a loopback server this script starts on <pagesPort> (no network); bridge commands go into the
// sidebar pages of each window (never OS input). Phases, one run of the browser each, on one profile:
//   setup      a profile that never chose a startup mode is on "continue where you left off" (SES-001); two
//              windows: pinned tab, a named + colored + collapsed group, a renamed tab (TAB-014: renamed in the row
//              with a double-click and typing), a muted tab, a ghost tab, the active tab, the window's size, the
//              second window's hidden tab panel; then app.quit (the way Ctrl+Q / Cmd+Q quits).
//   afterquit  all of it came back; then one more change and a browser-process crash (reliability.crashTest,
//              VEYRA_TEST_HOOKS) a few seconds later.
//   aftercrash all of it came back after the crash, the change included (SES-003); "Veyra closed unexpectedly" is
//              shown once with Save report (REL-011), which writes a valid zip (--veyra-crashreport-test=<zip>):
//              report.txt (version, OS, process type, module ids), log.txt (URLs cut), the minidump; the
//              Settings list has the crash. Windows: ends with a change right before the OS session ends
//              (the runner sends WM_ENDSESSION, then kills the process).
//   afterend   (Windows) the last change came back, the end of the OS session was a clean exit, no second
//              crash notice; app.quit.
// Prints "PASS|FAIL <what>" and "INFO <what>" lines; exits 1 on any failure.
import { createServer } from 'node:http';
import { existsSync, readFileSync } from 'node:fs';

const [port, platform, phase, pagesPort = '0', reportZip = ''] = process.argv.slice(2);
const mac = platform === 'mac';
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
let failed = 0;
const check = (ok, what, detail = '') => {
  console.log(`${ok ? 'PASS' : 'FAIL'}  ${what}${detail ? ` (${detail})` : ''}`);
  if (!ok) failed++;
  return ok;
};
const info = (what) => console.log(`INFO  ${what}`);

// ---------------------------------------------------------------- pages
const server = createServer((req, res) => {
  const path = (req.url ?? '/').slice(1);
  res.writeHead(200, { 'content-type': 'text/html; charset=utf-8', 'cache-control': 'no-store' });
  res.end(`<!doctype html><title>SES ${path.toUpperCase()}</title><body style="font:40px system-ui">${path}</body>`);
});
await new Promise((r) => server.listen(Number(pagesPort), '127.0.0.1', r));
const origin = `http://127.0.0.1:${server.address().port}`;
const url = (n) => `${origin}/${n}`;

// ---------------------------------------------------------------- CDP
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
  ws.onclose = () => {
    for (const p of pending.values()) p.rej(new Error('closed'));
    pending.clear();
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
  const call = (cmd, args = {}) =>
    js(`new Promise((res) => window.cefQuery({ request: JSON.stringify({ v: 1, cmd: ${JSON.stringify(cmd)}, args: ${JSON.stringify(args)} }),
      persistent: false, onSuccess: (r) => { try { res(JSON.parse(r)); } catch { res(r); } }, onFailure: (c, m) => res(c + ' ' + m) }))`);
  return { ws, send, js, call, target };
}
const untilFn = async (fn, ms = 10000) => {
  for (let waited = 0; waited < ms; waited += 150) {
    try {
      if (await fn()) return true;
    } catch {
      /* Not yet. */
    }
    await sleep(150);
  }
  return false;
};

/** One connection per window's sidebar (veyra://ui/), ready for bridge calls. */
const connected = new Map();
async function windows(count, ms = 20000) {
  await untilFn(async () => {
    const t = (await targets()).filter((x) => x.type === 'page' && x.url.startsWith('veyra://ui/'));
    for (const x of t) {
      if (!connected.has(x.id)) {
        const c = await connect(x);
        if (await untilFn(() => c.js("typeof window.cefQuery === 'function'"), 5000)) connected.set(x.id, c);
      }
    }
    return connected.size >= count;
  }, ms);
  const out = [];
  for (const c of connected.values()) {
    const s = await c.call('window.stateTest');
    if (s && typeof s === 'object') out.push({ c, s });
  }
  return out;
}
/** A window's state: tabs (title, url, pinned, group, muted, renamed, ghost), groups, active, panel, bounds. */
const stateOf = async (c) => c.call('window.stateTest');
const tabsOf = (s) => s.state.tabs;
const titlesOf = (s) => tabsOf(s).map((t) => t.title);
const tabBy = (s, title) => tabsOf(s).find((t) => t.title === title);
const groupOf = (s, t) => s.state.groups.find((g) => g.id === t?.group);
async function openTab(c, n) {
  await c.call('tabs.new', { url: url(n) });
  return untilFn(async () => !!tabBy(await stateOf(c), `SES ${n.toUpperCase()}`), 10000);
}
async function closeNewTabPages(c) {
  for (const t of tabsOf(await stateOf(c))) if (t.url.startsWith('veyra://newtab')) await c.call('tabs.close', { id: t.id });
  await untilFn(async () => !tabsOf(await stateOf(c)).some((t) => t.url.startsWith('veyra://newtab')), 5000);
}
/** The window whose tabs include |title|. */
const windowWith = (all, title) => all.find((w) => !!tabBy(w.s, title));

// TAB-014 in the UI: double-click the row's title, type, Enter (DevTools input into the sidebar page).
async function renameInRow(c, id, name) {
  const at = await c.js(`(() => { const e = document.querySelector('[data-key="t${id}"] .title'); if (!e) return null;
    e.scrollIntoView({ block: 'nearest' }); const r = e.getBoundingClientRect(); return { x: r.left + Math.min(20, r.width / 2), y: r.top + r.height / 2 }; })()`);
  if (!at) return 'no row';
  const m = (type, extra = {}) => c.send('Input.dispatchMouseEvent', { type, x: at.x, y: at.y, ...extra });
  await m('mouseMoved');
  await m('mousePressed', { button: 'left', clickCount: 1, buttons: 1 });
  await m('mouseReleased', { button: 'left', clickCount: 1 });
  await m('mousePressed', { button: 'left', clickCount: 2, buttons: 1 });
  await m('mouseReleased', { button: 'left', clickCount: 2 });
  if (!(await untilFn(() => c.js(`document.activeElement?.dataset?.act === 'edit'`), 3000))) return 'the name field did not get the focus';
  await c.js(`document.activeElement.select()`);
  await c.send('Input.insertText', { text: name });
  for (const type of ['rawKeyDown', 'char', 'keyUp']) {
    await c.send('Input.dispatchKeyEvent', { type, key: 'Enter', code: 'Enter', windowsVirtualKeyCode: 13, ...(type === 'char' ? { text: '\r' } : {}) });
  }
  return '';
}

// ---------------------------------------------------------------- what every restart must bring back
async function checkRestored(label, extra = {}) {
  const all = await windows(2);
  check(all.length === 2, `${label}: two windows came back`, `${all.length}`);
  const w1 = windowWith(all, 'SES A');
  const w2 = windowWith(all, 'SES G');
  if (!check(!!w1 && !!w2, `${label}: both windows have their tabs`, all.map((w) => titlesOf(w.s).join(',')).join(' / '))) return {};
  // Lazy restore: tabs come back asleep; their titles are the saved ones.
  // Tabs added later (extra.w1) may sit anywhere (a new tab opens next to the active one).
  const want1 = ['SES A', 'SES B', 'SES C', 'SES D', 'My E'];
  const got1 = titlesOf(w1.s).filter((t) => !(extra.w1 ?? []).includes(t));
  check(JSON.stringify(got1) === JSON.stringify(want1) && (extra.w1 ?? []).every((t) => titlesOf(w1.s).includes(t)),
    `${label}: window 1 tab order`, titlesOf(w1.s).join(', '));
  check(tabBy(w1.s, 'SES A')?.pinned === true && !tabBy(w1.s, 'SES B')?.pinned, `${label}: the pinned tab is pinned`);
  const g = groupOf(w1.s, tabBy(w1.s, 'SES C'));
  check(!!g && g.title === 'Work' && g.color === 'purple' && g.collapsed === true, `${label}: the group's name, color, collapsed`, JSON.stringify(g ?? null));
  check(tabBy(w1.s, 'SES D')?.group === g?.id && !tabBy(w1.s, 'SES B')?.group, `${label}: the group's tabs`);
  check(tabBy(w1.s, 'SES B')?.muted === true && tabBy(w1.s, 'SES A')?.muted === false, `${label}: the muted tab is muted`);
  const e = tabBy(w1.s, 'My E');
  check(e?.renamed === true && e?.pageTitle === 'SES E', `${label}: the renamed tab keeps its name`, JSON.stringify(e ?? null));
  // A ghost tab's "ghost" is when it closes (wall ms); its own duration was set to 30 days.
  const d = tabBy(w1.s, 'SES D');
  check(typeof d?.ghost === 'number' && d.ghost > Date.now() && d.ghostMinutes === 43200, `${label}: the ghost tab is still a ghost`,
    JSON.stringify({ ghost: d?.ghost, ghostMinutes: d?.ghostMinutes }));
  const active1 = tabsOf(w1.s).find((t) => t.id === w1.s.state.activeId);
  check(active1?.title === (extra.active1 ?? 'SES B'), `${label}: window 1's active tab`, active1?.title);
  check(Math.abs(w1.s.bounds[2] - 1111) <= 2, `${label}: window 1's width`, JSON.stringify(w1.s.bounds));
  const want2 = ['SES G', extra.h ?? 'SES H'];
  check(JSON.stringify(titlesOf(w2.s)) === JSON.stringify(want2), `${label}: window 2 tab order`, titlesOf(w2.s).join(', '));
  const active2 = tabsOf(w2.s).find((t) => t.id === w2.s.state.activeId);
  check(active2?.title === 'SES G', `${label}: window 2's active tab`, active2?.title);
  check(w2.s.sidebarHidden === true && w1.s.sidebarHidden === false, `${label}: window 2's tab panel stays hidden`,
    `w1 ${w1.s.sidebarHidden}, w2 ${w2.s.sidebarHidden}`);
  return { w1, w2 };
}

// ---------------------------------------------------------------- zip (stored entries, as Veyra writes them)
function crc32(buf) {
  let c = ~0;
  for (const b of buf) {
    c ^= b;
    for (let k = 0; k < 8; k++) c = c & 1 ? 0xedb88320 ^ (c >>> 1) : c >>> 1;
  }
  return ~c >>> 0;
}
function readZip(buf) {
  const eocd = buf.length - 22;
  if (eocd < 0 || buf.readUInt32LE(eocd) !== 0x06054b50) return null;
  const count = buf.readUInt16LE(eocd + 10);
  let at = buf.readUInt32LE(eocd + 16);
  const out = [];
  for (let i = 0; i < count; i++) {
    if (buf.readUInt32LE(at) !== 0x02014b50) return null;
    const crc = buf.readUInt32LE(at + 16);
    const size = buf.readUInt32LE(at + 24);
    const nameLen = buf.readUInt16LE(at + 28);
    const local = buf.readUInt32LE(at + 42);
    const name = buf.toString('utf8', at + 46, at + 46 + nameLen);
    const data = local + 30 + buf.readUInt16LE(local + 26) + buf.readUInt16LE(local + 28);
    const body = buf.subarray(data, data + size);
    out.push({ name, body, crcOk: crc32(body) === crc });
    at += 46 + nameLen + buf.readUInt16LE(at + 30) + buf.readUInt16LE(at + 32);
  }
  return out;
}

// ---------------------------------------------------------------- phases
if (phase === 'setup') {
  const [first] = await windows(1);
  if (!check(!!first, 'the first window and its sidebar')) process.exit(1);
  const c1 = first.c;
  const startup = await c1.call('session.getStartup');
  check(startup?.mode === 'restore', 'a profile that never chose: "continue where you left off" (SES-001)', JSON.stringify(startup));
  for (const n of ['a', 'b', 'c', 'd', 'e']) check(await openTab(c1, n), `window 1: page ${n} opened`);
  await closeNewTabPages(c1);
  let s = await stateOf(c1);
  const id = (t) => tabBy(s, t)?.id;
  await c1.call('tabs.pin', { id: id('SES A'), pinned: true });
  const group = await c1.call('groups.create', { ids: [id('SES C'), id('SES D')], title: 'Work', color: 'purple' });
  check(group?.ok === true, 'window 1: group created', JSON.stringify(group));
  check((await c1.call('tabs.mute', { id: id('SES B'), muted: true }))?.ok === true, 'window 1: tab B muted');
  check((await c1.call('tabs.setGhost', { id: id('SES D'), ghost: true, minutes: 43200 }))?.ok === true, 'window 1: tab D is a ghost tab');
  // TAB-014 through the row (the real UI path), then the name must survive a navigation and a reload.
  await c1.call('tabs.activate', { id: id('SES E') });
  await sleep(400);
  const renamed = await renameInRow(c1, id('SES E'), 'My E');
  check(renamed === '' && (await untilFn(async () => !!tabBy(await stateOf(c1), 'My E'), 3000)), 'window 1: tab E renamed in its row (double-click, type, Enter)', renamed);
  await c1.call('tabs.reload', { id: id('SES E') });
  await sleep(1500);
  check(!!tabBy(await stateOf(c1), 'My E'), 'the tab name survives a reload');
  await c1.call('groups.update', { id: group?.id, collapsed: true });
  await c1.call('tabs.activate', { id: id('SES B') });
  await c1.call('sidebar.layoutTest', { width: 1111 });
  // Window 2: two pages, the tab panel hidden (Ctrl+Shift+E / the sidebar.toggle command).
  await c1.call('window.new');
  const all = await windows(2);
  const second = all.find((w) => w.s.windowId !== first.s.windowId);
  if (!check(!!second, 'a second window')) process.exit(1);
  const c2 = second.c;
  check((await openTab(c2, 'g')) && (await openTab(c2, 'h')), 'window 2: pages g and h');
  await closeNewTabPages(c2);
  s = await stateOf(c2);
  await c2.call('tabs.activate', { id: tabBy(s, 'SES G')?.id });
  await c2.call('commands.run', { id: 'sidebar.toggle' });
  check(await untilFn(async () => (await stateOf(c2)).sidebarHidden === true, 3000), 'window 2: tab panel hidden');
  s = await stateOf(c1);
  info(`window 1: ${titlesOf(s).join(', ')}; window 2: ${titlesOf(await stateOf(c2)).join(', ')}`);
  await sleep(6500); // The session writes at most every 5 s.
  info('quitting (app.quit, as Ctrl+Q / Cmd+Q)');
  void c1.call('app.quit').catch(() => {});
  await sleep(500);
} else if (phase === 'afterquit') {
  const { w2 } = await checkRestored('after a normal quit');
  if (w2) {
    // A change, saved within seconds, then Veyra itself crashes.
    const h = tabBy(await stateOf(w2.c), 'SES H');
    check((await w2.c.call('tabs.rename', { id: h?.id, name: 'Before crash' }))?.ok === true, 'a change before the crash');
    await sleep(6500);
    info('crashing the browser process (reliability.crashTest)');
    void w2.c.call('reliability.crashTest').catch(() => {});
    await sleep(1500);
  }
} else if (phase === 'aftercrash') {
  const { w1, w2 } = await checkRestored('after a crash', { h: 'Before crash' });
  if (w1 && w2) {
    // REL-011: the notice, once, in one window.
    let notice = null;
    await untilFn(async () => {
      for (const w of [w1, w2]) {
        const n = await w.c.call('window.noticeTest');
        if (n?.id === 'reliability.crashed') notice = { w, n };
      }
      return !!notice;
    }, 10000);
    check(!!notice, '"Veyra closed unexpectedly" is shown', JSON.stringify(notice?.n ?? null));
    check(/closed unexpectedly/.test(notice?.n.text ?? '') && notice?.n.actions?.[0]?.startsWith('Save report'), 'the notice offers Save report', JSON.stringify(notice?.n ?? null));
    const list = await w1.c.call('reliability.crashes');
    const newest = list?.items?.[0];
    check(newest?.browser === true && newest?.isNew === true && newest?.process === 'browser', 'Settings list: the crash, newest first, marked new', JSON.stringify(newest ?? list));
    if (notice) await notice.w.c.call('window.noticeTest', { click: 0 });
    check(await untilFn(() => existsSync(reportZip), 10000), 'Save report wrote the zip', reportZip);
    await sleep(500);
    const zip = existsSync(reportZip) ? readZip(readFileSync(reportZip)) : null;
    check(!!zip && zip.every((e) => e.crcOk), 'the zip is valid (every CRC matches)', zip ? zip.map((e) => `${e.name}:${e.body.length}`).join(', ') : 'unreadable');
    const entry = (n) => zip?.find((e) => e.name === n || (n === '.dmp' && e.name.endsWith('.dmp')));
    const report = entry('report.txt')?.body.toString('utf8') ?? '';
    check(/Veyra version: \d+\.\d+\.\d+/.test(report) && /Process: +Veyra itself \[browser\]/.test(report), 'report.txt: version and process', report.split('\n').slice(4, 12).join(' | '));
    check(/OS \(crash\): +(Windows|macOS) \d/.test(report), 'report.txt: the OS at crash time');
    check(/^0x[0-9A-F]+ 0x[0-9A-F]+ \S+ [0-9A-F]{33,} /m.test(report), 'report.txt: module build ids for symbolizing');
    const log = entry('log.txt')?.body.toString('utf8') ?? '';
    check(log.length > 0 && !log.includes('127.0.0.1:') && !/https?:\/\/[^\s…]/.test(log), 'log.txt: the log tail without URLs', `${log.split('\n').length} lines`);
    // The log of the run that crashed (rotated away at this start), not this run's.
    check(/^\(veyra_debug\.1\.log, the run that crashed/.test(log) && log.includes('crashing the browser process on purpose'),
      'log.txt: the crashed run\'s log', log.split('\n').slice(0, 2).join(' | '));
    const dmp = entry('.dmp');
    check(!!dmp && dmp.body.subarray(0, 4).toString('latin1') === 'MDMP', 'the minidump is in the zip');
    // In the profile's most recently active window (not necessarily the first notice's).
    const shown = async () => Promise.all([...connected.values()].map((c) => c.call('window.noticeTest')));
    check(await untilFn(async () => (await shown()).some((n) => n?.id === 'reliability.crashSaved' && /saved as .+\.zip\./.test(n.text)), 5000),
      'a notice says where the report went', JSON.stringify(await shown()));
    const settings = await w1.c.call('reliability.status');
    check((settings?.crashReports?.count ?? 0) >= 1, 'Settings > System counts the report', JSON.stringify(settings?.crashReports ?? null));
    if (!mac) {
      // The OS session ends right after a change: Veyra must save it synchronously (WM_ENDSESSION).
      check(await openTab(w1.c, 'i'), 'a change right before the OS session ends');
      const i = tabBy(await stateOf(w1.c), 'SES I');
      await w1.c.call('tabs.mute', { id: i?.id, muted: true });
      console.log('READY_FOR_ENDSESSION');
    } else {
      await sleep(6500);
      void w1.c.call('app.quit').catch(() => {});
      await sleep(500);
    }
  }
} else if (phase === 'afterend') {
  const { w1 } = await checkRestored('after the OS session ended', { w1: ['SES I'], h: 'Before crash', active1: 'SES I' });
  if (w1) {
    check(tabBy(w1.s, 'SES I')?.muted === true, 'the change made right before the end came back (muted tab I)');
    await sleep(2500);
    let crashed = false;
    for (const w of connected.values()) if ((await w.call('window.noticeTest'))?.id === 'reliability.crashed') crashed = true;
    check(!crashed, 'the crash notice is not shown a second time');
    const list = await w1.c.call('reliability.crashes');
    check(list?.items?.length >= 1 && list.items.every((c) => !c.isNew), 'the crash stays listed, no longer new', JSON.stringify(list?.items?.map((c) => c.isNew) ?? list));
    void w1.c.call('app.quit').catch(() => {});
    await sleep(500);
  }
} else {
  check(false, `unknown phase ${phase}`);
}
server.close();
for (const c of connected.values()) c.ws.close();
process.exit(failed ? 1 : 0);
