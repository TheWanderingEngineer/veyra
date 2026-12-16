// Two-finger swipe between pages (OSM-002) end to end, for tests/mac/gestures_e2e_mac.sh:
//   node gestures_cdp.mjs <port>
// Trackpad scroll events with phases are made from CGEvents and posted to Veyra's own event queue by gestures.test
// (app/features/gestures/gestures_mac.mm; never to the system). Checks: content moving toward its left edge (fingers
// right with natural scrolling) goes Back, the other way Forward, the
// arrow shows only for a real swipe; a short slow swipe, a vertical scroll, a page that scrolls sideways itself and a
// page with a wheel listener never navigate; the page under a horizontal scroller keeps its scrolling.
// Prints "PASS|FAIL <what>" / "INFO" lines; exits 1 on any failure.
import { createServer } from 'node:http';

const [port] = process.argv.slice(2);
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
let failed = 0;
const check = (ok, what, detail = '') => {
  console.log(`${ok ? 'PASS' : 'FAIL'}  ${what}${detail ? ` (${detail})` : ''}`);
  if (!ok) failed++;
  return ok;
};
const info = (what) => console.log(`INFO  ${what}`);

const PAGES = {
  wide: `<div id="s" style="position:fixed;inset:0;overflow-x:auto;overflow-y:hidden"><div style="width:4000px;height:100%;background:linear-gradient(90deg,#fde,#def)"></div></div>
<script>addEventListener('load',()=>{document.getElementById('s').scrollLeft=600;});</script>`,
  wheel: `<div style="position:fixed;inset:0;background:#efe"></div><script>addEventListener('wheel',(e)=>{window.__wheel=(window.__wheel||0)+1;},{passive:false});</script>`,
  tall: `<div style="height:6000px;background:linear-gradient(#eef,#ffe)"></div>`,
};
const server = createServer((req, res) => {
  res.writeHead(200, { 'content-type': 'text/html; charset=utf-8' });
  const name = req.url.slice(1);
  res.end(`<!doctype html><title>GS ${name}</title><body style="margin:0;font:18px system-ui">${PAGES[name] ?? `<h1>Page ${name}</h1>`}</body>`);
});
await new Promise((r) => server.listen(0, '127.0.0.1', r));
const base = `http://127.0.0.1:${server.address().port}`;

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

const state = async () => (await call('window.stateTest'))?.state ?? {};
const activeTitle = async () => {
  const s = await state();
  return (s.tabs ?? []).find((t) => t.id === s.activeId)?.title ?? '';
};
const go = async (name) => {
  await call('nav.go', { text: `${base}/${name}` });
  return until(async () => (await activeTitle()) === `GS ${name}`, 10000);
};
const gs = (args = {}) => call('gestures.test', args);
// A swipe and its outcome (after the posted events and a navigation had time to land).
async function swipe(args, settleMs = 1500) {
  const before = await gs();
  await gs(args);
  await sleep(((args.steps ?? 12) + 2) * (args.gapMs ?? 16) + settleMs);
  const after = await gs();
  return { swiped: after.swipes - before.swipes, navigated: after.navigations - before.navigations, last: after.last };
}
async function pageOf(name) {
  const t = await until(async () => (await targets()).find((x) => x.type === 'page' && x.url === `${base}/${name}`), 5000);
  return t ? connect(t) : null;
}

const s0 = await gs({ force: true });
info(`system setting "Swipe between pages": ${s0.enabled ? 'on' : 'off'} (the test forces it on)`);
await call('window.macInputTest', { activate: true });

await go('one');
await go('two');
let r = await swipe({ swipe: 320, steps: 16 });
check(r.swiped === 1 && r.navigated === 1 && r.last === 'back', 'a swipe toward the left edge: Back', JSON.stringify(r));
check(!!(await until(async () => (await activeTitle()) === 'GS one', 5000)), 'the tab went back', await activeTitle());
r = await swipe({ swipe: -320, steps: 16 });
check(r.navigated === 1 && r.last === 'forward', 'a swipe toward the right edge: Forward', JSON.stringify(r));
check(!!(await until(async () => (await activeTitle()) === 'GS two', 5000)), 'the tab went forward', await activeTitle());

r = await swipe({ swipe: 50, steps: 16, gapMs: 30 });
check(r.navigated === 0, 'a short, slow swipe springs back', JSON.stringify(r));
r = await swipe({ swipe: -320, steps: 16 });
check(r.swiped === 0 && r.navigated === 0, 'no forward history: no arrow, nothing happens', JSON.stringify(r));

await go('tall');
r = await swipe({ swipe: 0, dy: -400, steps: 16 });
const tall = await pageOf('tall');
const scrolled = tall ? await tall.js('scrollY') : -1;
check(r.swiped === 0 && r.navigated === 0, 'a vertical scroll never swipes', JSON.stringify(r));
check(scrolled > 0, 'the page scrolled', `scrollY ${scrolled}`);
tall?.close();

await go('wide');
const wide = await pageOf('wide');
await until(async () => (await wide.js('document.getElementById("s").scrollLeft')) === 600, 3000);
r = await swipe({ swipe: 300, steps: 16 });
const left = await wide.js('document.getElementById("s").scrollLeft');
check(r.swiped === 0 && r.navigated === 0, 'a sideways scroller under the fingers keeps the gesture', JSON.stringify(r));
check(left < 600, 'the scroller scrolled', `scrollLeft ${left}`);
wide.close();

await go('wheel');
const wheel = await pageOf('wheel');
r = await swipe({ swipe: 300, steps: 16 });
check(r.swiped === 0 && r.navigated === 0, 'a page with a wheel listener keeps the gesture', JSON.stringify(r));
check((await wheel.js('window.__wheel || 0')) > 0, 'the page got the wheel events');
wheel.close();

// After all that, a plain swipe still goes Back (three -> wheel).
await go('three');
r = await swipe({ swipe: 320, steps: 16 });
check(r.navigated === 1 && r.last === 'back', 'a swipe on a plain page still goes Back afterwards', JSON.stringify(r));

await gs({ force: false });
sb.close();
server.close();
console.log(failed ? `RESULT FAIL (${failed})` : 'RESULT PASS');
process.exit(failed ? 1 : 0);
