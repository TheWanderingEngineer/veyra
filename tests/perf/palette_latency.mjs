// Command palette opening latency (KEY-003 responsiveness; measurement only): over the test-only CDP port of a
// running test instance, the sidebar runs "palette.open" (what Ctrl/Cmd+K runs) and the script waits for the
// veyra://palette page to report its first contentful paint. Interval = the sidebar's Date.now() right before the
// command -> performance.timeOrigin + first-contentful-paint of the palette page (both wall clock, same machine).
// Closes the palette with its own "palette.close" between runs. No OS input.
//   node [--experimental-websocket] palette_latency.mjs <cdpPort> [runs=10]
const [cdpPort, runsArg] = process.argv.slice(2);
const runs = Number(runsArg || 10);
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));

async function list() {
  return (await fetch(`http://127.0.0.1:${cdpPort}/json/list`)).json();
}
async function connect(t) {
  const ws = new WebSocket(t.webSocketDebuggerUrl);
  await new Promise((res, rej) => ((ws.onopen = res), (ws.onerror = rej)));
  let seq = 0;
  const pending = new Map();
  ws.onmessage = (m) => {
    const msg = JSON.parse(m.data);
    if (msg.id && pending.has(msg.id)) {
      pending.get(msg.id)(msg.result);
      pending.delete(msg.id);
    }
  };
  // A page that closes while a call is open never answers: give up after 3 s.
  const js = (expression) =>
    new Promise((res) => {
      const id = ++seq;
      pending.set(id, (r) => res(r?.result?.value));
      setTimeout(() => pending.has(id) && (pending.delete(id), res(undefined)), 3000);
      ws.send(JSON.stringify({ id, method: 'Runtime.evaluate', params: { expression, awaitPromise: true, returnByValue: true } }));
    });
  return { js, close: () => ws.close() };
}
const query = (cmd) =>
  `new Promise((res) => window.cefQuery({ request: JSON.stringify({ v: 1, cmd: ${JSON.stringify(cmd)}, args: {} }),
    persistent: false, onSuccess: () => res(true), onFailure: () => res(false) }))`;

let sidebarT;
for (let waited = 0; waited < 45000 && !sidebarT; waited += 300) {
  try {
    sidebarT = (await list()).find((x) => x.type === 'page' && x.url.startsWith('veyra://ui'));
  } catch {
    /* Not up yet. */
  }
  if (!sidebarT) await sleep(300);
}
if (!sidebarT) {
  console.log('PALETTE error: no sidebar');
  process.exit(1);
}
const sidebar = await connect(sidebarT);
await sleep(3000);
const samples = [];
for (let i = 0; i < runs; i++) {
  const t0 = await sidebar.js(`(() => { const t = Date.now(); ${query('palette.open')}; return t; })()`);
  let pal;
  for (let waited = 0; waited < 10000 && !pal; waited += 20) {
    pal = (await list()).find((x) => x.type === 'page' && x.url.startsWith('veyra://palette'));
    if (!pal) await sleep(20);
  }
  if (!pal) {
    console.log(`  run ${i + 1}: no palette page`);
    continue;
  }
  const p = await connect(pal);
  let fcp;
  for (let waited = 0; waited < 5000 && !fcp; waited += 50) {
    fcp = await p.js(`(() => { const e = performance.getEntriesByName('first-contentful-paint')[0]; return e ? performance.timeOrigin + e.startTime : 0; })()`);
    if (!fcp) await sleep(50);
  }
  const ms = fcp ? Math.round(fcp - t0) : null;
  samples.push(ms);
  console.log(`  run ${i + 1}: palette first contentful paint ${ms} ms after the command`);
  void p.js(query('palette.close'));
  p.close();
  for (let waited = 0; waited < 5000; waited += 100) {
    if (!(await list()).some((x) => x.url.startsWith('veyra://palette'))) break;
    await sleep(100);
  }
  await sleep(700);
}
sidebar.close();
const s = samples.filter((x) => x !== null).sort((a, b) => a - b);
const q = (f) => s[Math.min(s.length - 1, Math.floor(f * s.length))];
console.log(`Palette open -> first paint: n=${s.length}, p50 ${q(0.5)} ms, p95 ${q(0.95)} ms, max ${s[s.length - 1]} ms`);
