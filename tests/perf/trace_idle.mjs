// Which code wakes Veyra up while it is idle (PERF-014, PERF-040): records a Chromium trace of every process
// ("toplevel" category: one event per task a thread runs, with the place that posted it) over the test-only CDP
// port of a running test instance and prints the tasks per second by thread and by the posting location.
// Veyra's own delayed tasks show up as posted through CEF (cef/libcef/common/task_runner_impl.cc or
// cef_task_runner); Chromium's under their own files.
//   node [--experimental-websocket] trace_idle.mjs <cdpPort> [seconds=20] [top=25]
const [cdpPort, secondsArg, topArg] = process.argv.slice(2);
const seconds = Number(secondsArg || 20);
const top = Number(topArg || 25);

const version = await (await fetch(`http://127.0.0.1:${cdpPort}/json/version`)).json();
const ws = new WebSocket(version.webSocketDebuggerUrl);
await new Promise((res, rej) => ((ws.onopen = res), (ws.onerror = rej)));
let seq = 0;
const pending = new Map();
const events = [];
let done;
const complete = new Promise((r) => (done = r));
ws.onmessage = (m) => {
  const msg = JSON.parse(m.data);
  if (msg.id && pending.has(msg.id)) {
    pending.get(msg.id)(msg);
    pending.delete(msg.id);
  } else if (msg.method === 'Tracing.dataCollected') {
    events.push(...msg.params.value);
  } else if (msg.method === 'Tracing.tracingComplete') {
    done();
  }
};
const send = (method, params = {}) =>
  new Promise((res) => {
    const id = ++seq;
    pending.set(id, res);
    ws.send(JSON.stringify({ id, method, params }));
  });

const started = await send('Tracing.start', {
  traceConfig: { includedCategories: ['toplevel', '__metadata'], recordMode: 'recordContinuously' },
  transferMode: 'ReportEvents',
});
if (started.error) {
  console.log('trace error', JSON.stringify(started.error));
  process.exit(1);
}
await new Promise((r) => setTimeout(r, seconds * 1000));
await send('Tracing.end');
await complete;
ws.close();

const threadNames = new Map();
const processNames = new Map();
for (const e of events) {
  if (e.ph !== 'M') continue;
  if (e.name === 'thread_name') threadNames.set(`${e.pid}:${e.tid}`, e.args.name);
  if (e.name === 'process_name') processNames.set(e.pid, e.args.name);
  if (e.name === 'process_labels' && !processNames.has(`${e.pid}l`)) processNames.set(`${e.pid}l`, e.args.labels);
}
const tasks = events.filter((e) => e.ph === 'X' && /RunTask|RunWorkItem|Task$/.test(e.name));
const byThread = new Map();
const bySource = new Map();
for (const e of tasks) {
  const proc = processNames.get(e.pid) || `pid ${e.pid}`;
  const label = processNames.get(`${e.pid}l`);
  const thread = `${proc}${label ? ` (${String(label).slice(0, 40)})` : ''} / ${threadNames.get(`${e.pid}:${e.tid}`) || e.tid}`;
  byThread.set(thread, (byThread.get(thread) || 0) + 1);
  const src = e.args?.src_func ? `${e.args.src_file || '?'} ${e.args.src_func}` : e.args?.src || e.name;
  const key = `${thread}  <-  ${src}`;
  bySource.set(key, (bySource.get(key) || 0) + 1);
}
const fmt = (n) => (n / seconds).toFixed(2).padStart(7);
console.log(`Trace: ${seconds} s, ${tasks.length} tasks (${(tasks.length / seconds).toFixed(1)}/s) in ${byThread.size} threads`);
console.log('Tasks per second by thread:');
for (const [k, n] of [...byThread].sort((a, b) => b[1] - a[1]).slice(0, top)) console.log(`${fmt(n)}  ${k}`);
console.log('Tasks per second by thread and posting location:');
for (const [k, n] of [...bySource].sort((a, b) => b[1] - a[1]).slice(0, top)) console.log(`${fmt(n)}  ${k}`);
