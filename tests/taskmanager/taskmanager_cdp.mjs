// Task manager (MEM-007) end to end, for tests/taskmanager/taskmanager_e2e.ps1 (Windows) and
// taskmanager_e2e_mac.sh:  node taskmanager_cdp.mjs <port> <win|mac>
// Drives a Veyra test build over its test-only CDP port: bridge commands from the sidebar page, the
// veyra://task-manager page's own DOM and bridge, and two local fixture pages. Checks:
//   - the command opens veyra://task-manager (one tab; again = the same tab);
//   - the rows: browser, GPU, a utility, each fixture tab's renderer with its title, Veyra's own UI (sidebar);
//   - memory and CPU against the OS's own numbers (Windows: Get-Process / the private working set counter;
//     macOS: footprint / ps), printed as INFO lines and checked within a tolerance;
//   - sorting by clicking the headers, keyboard navigation;
//   - "End process" on a tab's renderer: the tab shows the crashed page, Reload brings it back;
//   - refusals: the browser process, the sidebar's renderer, a process that is not Veyra's, a wrong start id;
//   - no work while closed or hidden (the snapshot counter does not move), open / close 20 times (browser memory).
// Prints "PASS|FAIL <what>" / "INFO" lines; exits 1 on any failure.
import { execFileSync } from 'node:child_process';
import { createServer } from 'node:http';

const [port, platform] = process.argv.slice(2);
const mac = platform === 'mac';

const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
let failed = 0;
const check = (ok, what, detail = '') => {
  console.log(`${ok ? 'PASS' : 'FAIL'}  ${what}${detail ? ` (${detail})` : ''}`);
  if (!ok) failed++;
  return ok;
};
const info = (what) => console.log(`INFO  ${what}`);
const mb = (b) => `${(b / 1048576).toFixed(1)} MB`;

// ---------------------------------------------------------------- fixtures
const page = (title, body = '') =>
  `<!doctype html><html><head><meta charset="utf-8"><title>${title}</title></head><body style="font:18px system-ui">${body}<h1>${title}</h1></body></html>`;
const server = createServer((req, res) => {
  res.writeHead(200, { 'content-type': 'text/html; charset=utf-8' });
  if (req.url.startsWith('/busy')) {
    // Keeps one core busy, for the CPU column: a worker with no timers (a background tab's timers are throttled).
    const worker = 'let n = 0; for (;;) n++;';
    return res.end(page('TM busy', `<script>new Worker(URL.createObjectURL(new Blob([${JSON.stringify(worker)}],{type:'text/javascript'})))</script>`));
  }
  res.end(page('TM fixture'));
});
await new Promise((r) => server.listen(0, '127.0.0.1', r));
const base = `http://127.0.0.1:${server.address().port}`;
// Another site for the second tab (a separate renderer under site isolation).
const base2 = `http://localhost:${server.address().port}`;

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
  return { ws, send, js, close: () => ws.close() };
}
const until = async (fn, ms = 6000, step = 100) => {
  for (let waited = 0; waited < ms; waited += step) {
    try {
      const v = await fn();
      if (v) return v;
    } catch {
      /* Navigating. */
    }
    await sleep(step);
  }
  return false;
};
const queryJs = (cmd, args) => `new Promise((res) => window.cefQuery({ request: JSON.stringify({ v: 1, cmd: ${JSON.stringify(cmd)}, args: ${JSON.stringify(args)} }),
    persistent: false, onSuccess: (r) => { try { res(JSON.parse(r)); } catch { res(r); } }, onFailure: (c, m) => res({ error: c, message: m }) }))`;

let sidebarTarget;
for (let i = 0; i < 150 && !sidebarTarget; i++) {
  sidebarTarget = (await targets()).find((x) => x.type === 'page' && x.url.startsWith('veyra://ui/'));
  if (!sidebarTarget) await sleep(300);
}
if (!check(!!sidebarTarget, 'sidebar target')) process.exit(1);
const sb = await connect(sidebarTarget);
const call = (cmd, args = {}) => sb.js(queryJs(cmd, args));
await until(async () => typeof (await call('settings.getTheme')) === 'object', 15000, 200);

const stateTabs = async () => (await call('window.stateTest'))?.state?.tabs ?? [];
const tabByUrl = async (prefix) => (await stateTabs()).find((t) => (t.url || '').startsWith(prefix));

// ---------------------------------------------------------------- OS numbers
function osProcess(pid) {
  try {
    if (mac) {
      const out = { pid };
      try {
        const fp = execFileSync('/usr/bin/footprint', ['-p', String(pid)], { encoding: 'utf8', stdio: ['ignore', 'pipe', 'ignore'], timeout: 15000 });
        const m = fp.match(/phys_footprint:\s*([\d.]+)\s*([KMG]?B)/i) || fp.match(/Footprint:\s*([\d.]+)\s*([KMG]?B)/i);
        if (m) out.footprint = Number(m[1]) * { B: 1, KB: 1024, MB: 1048576, GB: 1073741824 }[m[2].toUpperCase()];
      } catch {
        /* footprint not available */
      }
      const ps = execFileSync('/bin/ps', ['-o', 'rss=,%cpu=', '-p', String(pid)], { encoding: 'utf8', stdio: ['ignore', 'pipe', 'ignore'] })
        .trim()
        .split(/\s+/);
      out.rss = Number(ps[0]) * 1024;
      out.cpu = Number(ps[1]);
      return out;
    }
    const script =
      `$p = Get-Process -Id ${pid} -ErrorAction Stop; ` +
      `$c = Get-CimInstance Win32_PerfFormattedData_PerfProc_Process -Filter "IDProcess=${pid}" -ErrorAction SilentlyContinue | Select-Object -First 1; ` +
      `"$($p.PrivateMemorySize64) $($p.WorkingSet64) $(if ($c) { $c.WorkingSetPrivate } else { -1 }) $($p.TotalProcessorTime.TotalMilliseconds) $([DateTime]::UtcNow.Ticks / 10000)"`;
    const v = execFileSync('powershell', ['-NoProfile', '-Command', script], { encoding: 'utf8', stdio: ['ignore', 'pipe', 'ignore'] })
      .trim()
      .split(/\s+/)
      .map(Number);
    return { pid, commit: v[0], workingSet: v[1], privateWorkingSet: v[2], cpuMs: v[3], atMs: v[4] };
  } catch {
    return null;
  }
}

// ---------------------------------------------------------------- open the fixture tabs and the task manager
await call('tabs.new', { url: `${base}/fixture` });
await call('tabs.new', { url: `${base2}/busy` });
check(!!(await until(async () => (await stateTabs()).some((t) => t.title === 'TM fixture'), 15000)), 'fixture tab loaded');
check(!!(await until(async () => (await stateTabs()).some((t) => t.title === 'TM busy'), 15000)), 'busy tab loaded');

const run = await call('commands.run', { id: 'taskmanager.open' });
check(run?.ran === true, 'command taskmanager.open runs', JSON.stringify(run));
const tmTab = await until(() => tabByUrl('veyra://task-manager'), 8000);
check(!!tmTab, 'veyra://task-manager opened in a tab');
let tmTarget = await until(async () => (await targets()).find((x) => x.type === 'page' && x.url.startsWith('veyra://task-manager')), 8000);
if (!check(!!tmTarget, 'task manager page target')) process.exit(1);
let tm = await connect(tmTarget);
const tmCall = (cmd, args = {}) => tm.js(queryJs(cmd, args));

// Opening again focuses the same tab.
await call('tabs.activate', { id: (await tabByUrl(`${base}/fixture`)).id });
await call('commands.run', { id: 'taskmanager.open' });
await sleep(500);
const tmTabs = (await stateTabs()).filter((t) => (t.url || '').startsWith('veyra://task-manager'));
check(tmTabs.length === 1 && (await call('window.stateTest'))?.state?.activeId === tmTabs[0].id, 'running the command again focuses the one task manager tab', `${tmTabs.length} tabs`);

// ---------------------------------------------------------------- rows
const rowsReady = await until(async () => (await tm.js('document.querySelectorAll("tbody tr").length')) > 3, 10000);
check(!!rowsReady, 'the page shows rows');
const snap = await tmCall('taskmanager.snapshot');
check(Array.isArray(snap?.rows) && snap.rows.length >= 4, 'taskmanager.snapshot from the page', `${snap?.rows?.length} rows, waited ${snap?.waitMs} ms`);
const rows = snap.rows || [];
const byKind = (k) => rows.filter((r) => r.kind === k);
for (const r of rows) info(`row ${r.kind.padEnd(9)} pid ${String(r.pid).padStart(6)} ${mb(r.memBytes).padStart(9)} cpu ${r.cpu == null ? '-' : r.cpu.toFixed(1)} ${r.canEnd ? 'endable' : '       '} ${r.label}`);
const browserRow = byKind('browser')[0];
check(!!browserRow && !browserRow.canEnd, 'the browser process is listed and cannot be ended');
check(byKind('gpu').length === 1, 'the GPU process is listed');
check(rows.some((r) => r.kind === 'utility' || r.kind === 'network'), 'a utility / network process is listed');
const fixtureRow = rows.find((r) => r.tasks.some((t) => t.title === 'TM fixture'));
const busyRow = rows.find((r) => r.tasks.some((t) => t.title === 'TM busy'));
check(!!fixtureRow && fixtureRow.kind === 'tab' && fixtureRow.canEnd, "the fixture tab's renderer is listed with its title", fixtureRow?.label);
check(!!busyRow && busyRow.pid !== fixtureRow?.pid, 'the second site has its own renderer');
const uiRow = rows.find((r) => r.kind === 'ui' && r.tasks.some((t) => /sidebar|Veyra/i.test(t.title)));
check(!!uiRow && !uiRow.canEnd, "Veyra's own UI (the sidebar) is listed and cannot be ended", uiRow?.label);
check(snap.totalMem > 0 && snap.totalMem === rows.reduce((a, r) => a + r.memBytes, 0), 'the total is the sum of the rows', mb(snap.totalMem));
check(['machine', 'core'].includes(snap.cpuScale) && snap.cpuScale === (mac ? 'core' : 'machine'), `CPU is a share of ${mac ? 'one core (Activity Monitor)' : 'the machine (Task Manager)'}`);

// ---------------------------------------------------------------- numbers against the OS
await sleep(2500);
const os0 = new Map();
for (const r of [browserRow, fixtureRow, busyRow].filter(Boolean)) os0.set(r.pid, osProcess(r.pid));
const snap2 = await tmCall('taskmanager.snapshot');
await sleep(2000);
const snap3 = await tmCall('taskmanager.snapshot');
for (const r of [browserRow, fixtureRow, busyRow].filter(Boolean)) {
  const ours = snap2.rows.find((x) => x.pid === r.pid);
  const os = osProcess(r.pid);
  if (!ours || !os) {
    check(false, `OS numbers for pid ${r.pid}`);
    continue;
  }
  if (mac) {
    const fp = os.footprint ?? os0.get(r.pid)?.footprint;
    info(`${r.kind} pid ${r.pid}: Veyra ${mb(ours.memBytes)}; footprint ${fp ? mb(fp) : 'n/a'} (Activity Monitor "Memory"); RSS ${mb(os.rss)}; ps %cpu ${os.cpu} vs Veyra ${snap3.rows.find((x) => x.pid === r.pid)?.cpu?.toFixed(1)}`);
    if (fp) check(Math.abs(ours.memBytes - fp) <= Math.max(0.15 * fp, 8 * 1048576), `${r.kind} memory matches phys_footprint (15% / 8 MB)`, `${mb(ours.memBytes)} vs ${mb(fp)}`);
  } else {
    info(`${r.kind} pid ${r.pid}: Veyra ${mb(ours.memBytes)}; commit (PrivateMemorySize64) ${mb(os.commit)}; private working set (Task Manager "Memory") ${os.privateWorkingSet >= 0 ? mb(os.privateWorkingSet) : 'n/a'}; working set ${mb(os.workingSet)}`);
    check(Math.abs(ours.memBytes - os.commit) <= Math.max(0.1 * os.commit, 8 * 1048576), `${r.kind} memory matches the commit size (10% / 8 MB)`, `${mb(ours.memBytes)} vs ${mb(os.commit)}`);
    const a = os0.get(r.pid);
    if (a && os.cpuMs >= a.cpuMs) {
      const cores = snap.cores || 1;
      // Get-Process's CPU time between its two reads, as a share of the machine (Task Manager's CPU column).
      const osPct = ((os.cpuMs - a.cpuMs) / (Math.max(1, os.atMs - a.atMs) * cores)) * 100;
      const ourPct = snap3.rows.find((x) => x.pid === r.pid)?.cpu ?? 0;
      info(`${r.kind} pid ${r.pid}: CPU Veyra ${ourPct.toFixed(2)}% vs OS ${osPct.toFixed(2)}% of ${cores} logical cores`);
    }
  }
}
if (!mac && busyRow) {
  // The busy tab's CPU against Get-Process's CPU time over about the same seconds (each snapshot's rate covers the
  // time since the one before, by the test or the page's own refresh): six samples about 1 s apart, averaged (the
  // worker's share moves with whatever else the machine runs).
  let ours = 0;
  let theirs = 0;
  let prev = osProcess(busyRow.pid);
  for (let k = 0; k < 6; k++) {
    await sleep(1000);
    const sn = await tmCall('taskmanager.snapshot');
    const o = osProcess(busyRow.pid);
    if (!o || !prev) break;
    ours += sn.rows.find((x) => x.pid === busyRow.pid)?.cpu ?? 0;
    theirs += ((o.cpuMs - prev.cpuMs) / (Math.max(1, o.atMs - prev.atMs) * (snap.cores || 1))) * 100;
    prev = o;
  }
  ours /= 6;
  theirs /= 6;
  check(Math.abs(ours - theirs) <= Math.max(1, 0.3 * theirs), "the busy tab's CPU matches the OS's CPU time (average of 6, 30% / 1 point)", `${ours.toFixed(2)} vs ${theirs.toFixed(2)}`);
}
const busyCpu = snap3.rows.find((x) => x.pid === busyRow?.pid)?.cpu ?? 0;
const quietCpu = snap3.rows.find((x) => x.pid === fixtureRow?.pid)?.cpu ?? 0;
check(busyCpu > quietCpu, 'the busy tab shows more CPU than the quiet one', `${busyCpu.toFixed(2)} vs ${quietCpu.toFixed(2)}`);

// ---------------------------------------------------------------- sorting and keyboard
const order = () => tm.js('[...document.querySelectorAll("tbody tr")].map((r) => r.dataset.pid)');
const headerSort = (label) =>
  tm.js(`(async () => { const b = [...document.querySelectorAll('th button')].find((x) => x.textContent.trim().startsWith(${JSON.stringify(label)})); b.click(); await new Promise((r) => setTimeout(r, 100)); return b.closest('th').getAttribute('aria-sort'); })()`);
const memSort = await headerSort('Memory');
await sleep(200);
const memOrder = await tm.js('[...document.querySelectorAll("tbody tr")].map((r) => Number(r.dataset.mem))');
check(memSort === 'descending' && memOrder.every((v, i) => i === 0 || memOrder[i - 1] >= v), 'clicking Memory sorts largest first', memSort);
const pidSort = await headerSort('Process ID');
await sleep(200);
const pids = (await order()).map(Number);
check(!!pidSort && pids.every((v, i) => i === 0 || (pidSort === 'ascending' ? pids[i - 1] <= v : pids[i - 1] >= v)), 'clicking PID sorts by process id', pidSort);
const keys = await tm.js(`(async () => {
  const grid = document.querySelector('[role=grid]'); const first = document.querySelector('tbody tr'); first.focus();
  grid.dispatchEvent(new KeyboardEvent('keydown', { key: 'ArrowDown', bubbles: true }));
  await new Promise((r) => setTimeout(r, 50));
  const a = document.activeElement?.dataset?.pid;
  grid.dispatchEvent(new KeyboardEvent('keydown', { key: 'End', bubbles: true }));
  await new Promise((r) => setTimeout(r, 50));
  const rows = [...document.querySelectorAll('tbody tr')];
  return { second: rows[1]?.dataset.pid === a, last: document.activeElement === rows[rows.length - 1] };
})()`);
check(keys.second && keys.last, 'arrow keys and End move the selection', JSON.stringify(keys));

// ---------------------------------------------------------------- refusals
const refuse = async (args, what) => {
  const r = await tmCall('taskmanager.endProcess', args);
  check(r?.error === 403 || r?.error === 404 || r?.error === 400, what, JSON.stringify(r));
};
await refuse({ pid: browserRow.pid, startId: browserRow.startId }, 'ending the browser process is refused');
if (uiRow) await refuse({ pid: uiRow.pid, startId: uiRow.startId }, "ending the sidebar's renderer is refused");
await refuse({ pid: process.pid, startId: '1' }, 'ending a process that is not Veyra\'s is refused');
await refuse({ pid: fixtureRow.pid, startId: String(BigInt(fixtureRow.startId) + 1n) }, 'a wrong start id (a reused pid) is refused');
check(!!osProcess(browserRow.pid), 'the browser is still running');

// ---------------------------------------------------------------- end a tab's process
const fixtureTab = await tabByUrl(`${base}/fixture`);
const ended = await tmCall('taskmanager.endProcess', { pid: fixtureRow.pid, startId: fixtureRow.startId });
check(ended?.ok === true, "ending the fixture tab's renderer", JSON.stringify(ended));
check(!!(await until(async () => !osProcess(fixtureRow.pid), 5000)), 'the process is gone');
const crashed = await until(async () => (await stateTabs()).find((t) => t.id === fixtureTab.id && /crashed/i.test(t.title)), 6000);
check(!!crashed, 'the tab shows the crashed page', crashed?.title);
check(!!osProcess(busyRow.pid), "the other site's renderer still runs");
const afterRows = (await tmCall('taskmanager.snapshot')).rows || [];
check(!afterRows.some((r) => r.pid === fixtureRow.pid), 'the ended process left the list');
await call('tabs.activate', { id: fixtureTab.id });
await call('commands.run', { id: 'page.reload' });
check(!!(await until(async () => (await stateTabs()).find((t) => t.id === fixtureTab.id && t.title === 'TM fixture'), 10000)), 'Reload brings the page back');

// ---------------------------------------------------------------- no work while hidden or closed
const tmNow = await tabByUrl('veyra://task-manager');
await call('tabs.activate', { id: tmNow.id });
await sleep(300);
const v0 = (await tmCall('taskmanager.snapshot')).snapshots;
await sleep(5000);
const v1 = (await tmCall('taskmanager.snapshot')).snapshots;
check(v1 - v0 >= 2 && v1 - v0 <= 5, 'visible: the page refreshes about every 2 s', `${v1 - v0 - 1} refreshes in 5 s`);
await call('tabs.activate', { id: fixtureTab.id });
await sleep(6500);
const v2 = (await call('taskmanager.snapshot')).snapshots;
check(v2 - v1 <= 2, 'hidden: no refreshes', `${v2 - v1 - 1} in 6.5 s`);
tm.close();
await call('tabs.close', { id: tmNow.id });
await sleep(4000);
const v3 = (await call('taskmanager.snapshot')).snapshots;
check(v3 - v2 === 1, 'closed: no refreshes', `${v3 - v2 - 1} in 4 s`);

// Open / close 20 times: the browser's memory does not climb.
const mem0 = osProcess(browserRow.pid);
for (let i = 0; i < 20; i++) {
  await call('commands.run', { id: 'taskmanager.open' });
  const t = await until(() => tabByUrl('veyra://task-manager'), 5000, 50);
  await sleep(700);
  if (t) await call('tabs.close', { id: t.id });
  await sleep(150);
}
await sleep(3000);
const mem1 = osProcess(browserRow.pid);
const memKey = mac ? 'rss' : 'commit';
if (mem0 && mem1) {
  const grew = mem1[memKey] - mem0[memKey];
  info(`browser ${memKey} after 20 open/close: ${mb(mem0[memKey])} -> ${mb(mem1[memKey])} (${grew >= 0 ? '+' : ''}${mb(grew)})`);
  check(grew < 40 * 1048576, 'open / close 20 times: the browser grows less than 40 MB');
}
const leftover = (await stateTabs()).filter((t) => (t.url || '').startsWith('veyra://task-manager')).length;
check(leftover === 0, 'no task manager tab left');

sb.close();
server.close();
console.log(failed ? `RESULT FAIL (${failed})` : 'RESULT PASS');
process.exit(failed ? 1 : 0);
