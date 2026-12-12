// Turns the Agent Connector on in a test instance through its own Settings page (veyra://settings over the
// test-only CDP port; the same bridge call as the switch in Settings > Claude & agents), for the idle wakeup
// measurements (tests/perf/measure_wakeups.ps1, measure_wakeups_mac.sh). Prints "AGENT listening=<bool>".
//   node [--experimental-websocket] agent_on.mjs <cdpPort> <mcpPort>
const [cdpPort, mcpPort] = process.argv.slice(2).map(Number);
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));

let t;
for (let waited = 0; waited < 45000 && !t; waited += 300) {
  try {
    const list = await (await fetch(`http://127.0.0.1:${cdpPort}/json/list`)).json();
    t = list.find((x) => x.type === 'page' && x.url.startsWith('veyra://settings'));
  } catch {
    /* Not up yet. */
  }
  if (!t) await sleep(300);
}
if (!t) {
  console.log('AGENT error: no settings page');
  process.exit(1);
}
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
const evaluate = (expression) =>
  new Promise((res) => {
    const id = ++seq;
    pending.set(id, res);
    ws.send(JSON.stringify({ id, method: 'Runtime.evaluate', params: { expression, awaitPromise: true, returnByValue: true } }));
  });
const call = async (cmd, args = {}) =>
  (
    await evaluate(`new Promise((res) => window.cefQuery({ request: JSON.stringify({ v: 1, cmd: ${JSON.stringify(cmd)}, args: ${JSON.stringify(args)} }),
      persistent: false, onSuccess: (r) => res(JSON.parse(r)), onFailure: (c, m) => res({ error: c, message: m }) }))`)
  )?.result?.value;

for (let i = 0; i < 50; i++) {
  if (await evaluate('typeof window.cefQuery === "function"').then((r) => r?.result?.value)) break;
  await sleep(200);
}
const set = await call('agent.set', { enabled: true, port: mcpPort });
await sleep(500);
const s = await call('agent.get');
console.log(`AGENT listening=${Boolean(s && s.listening)}${set && set.error ? ` error=${set.message}` : ''}`);
ws.close();
process.exit(s && s.listening ? 0 : 1);
