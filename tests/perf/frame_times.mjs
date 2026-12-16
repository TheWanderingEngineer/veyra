// UI frame times during animations (PERF-006; measurement only): over the test-only CDP port of a running test
// build, the sidebar records the interval between its animation frames (requestAnimationFrame) while it runs each
// scenario a few times, and prints n / median / p95 / max / frames over 16.7 and 33.4 ms per scenario. Scenarios:
// the main menu opening and closing, the tab menu with its submenu, a tab opening and closing (rows growing in,
// neighbours gliding), a tab dragged across the list (rows gliding), and the Quick Wheel's own frame timings while the
// selection follows the pointer; and the sidebar's JS heap and DOM size after a GC before and after the scenarios
// (a leak check). Start the build with --veyra-wheel-test (its test state lists the tabs). No OS input: CDP input events to the sidebar page, bridge
// commands, mouse events posted to Veyra's own window queue.
//   node [--experimental-websocket] frame_times.mjs <cdpPort> [rounds=5] [json out file]
import { writeFileSync } from 'node:fs';

const [cdpPort, roundsArg, jsonOut] = process.argv.slice(2);
const rounds = Number(roundsArg || 5);
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));

const targets = async () => (await fetch(`http://127.0.0.1:${cdpPort}/json/list`)).json();
async function connect(t) {
  const ws = new WebSocket(t.webSocketDebuggerUrl);
  await new Promise((res, rej) => ((ws.onopen = res), (ws.onerror = rej)));
  let seq = 0;
  const pending = new Map();
  ws.onmessage = (m) => {
    const msg = JSON.parse(m.data);
    const p = msg.id && pending.get(msg.id);
    if (!p) return;
    pending.delete(msg.id);
    p(msg);
  };
  const send = (method, params = {}) =>
    new Promise((res) => {
      const id = ++seq;
      pending.set(id, (msg) => res(msg.result));
      ws.send(JSON.stringify({ id, method, params }));
    });
  const js = async (expression) => (await send('Runtime.evaluate', { expression, awaitPromise: true, returnByValue: true }))?.result?.value;
  return { send, js };
}
let target;
for (let i = 0; i < 100 && !target; i++) {
  target = (await targets()).find((x) => x.type === 'page' && x.url.startsWith('veyra://ui/'));
  if (!target) await sleep(300);
}
const sb = await connect(target);
for (let i = 0; i < 100 && !(await sb.js(`!!document.querySelector('.tabs')`)); i++) await sleep(200);
const call = (cmd, args = {}) =>
  sb.js(`new Promise((res) => window.cefQuery({ request: JSON.stringify({ v: 1, cmd: ${JSON.stringify(cmd)}, args: ${JSON.stringify(args)} }),
    persistent: false, onSuccess: (r) => { try { res(JSON.parse(r)); } catch { res(r || true); } }, onFailure: (c, m) => res({ error: c, message: m }) }))`);

const mouse = (type, x, y, button = 'left') => sb.send('Input.dispatchMouseEvent', { type, x, y, button, clickCount: type === 'mouseMoved' ? 0 : 1 });
const center = (sel) =>
  sb.js(`(() => { const e = document.querySelector(${JSON.stringify(sel)}); if (!e) return null; const r = e.getBoundingClientRect();
    return { x: r.left + r.width / 2, y: r.top + r.height / 2 }; })()`);
async function click(sel, button = 'left') {
  const c = await center(sel);
  if (!c) return false;
  await mouse('mouseMoved', c.x, c.y);
  await mouse('mousePressed', c.x, c.y, button);
  await mouse('mouseReleased', c.x, c.y, button);
  return true;
}
const escape = () =>
  sb.send('Input.dispatchKeyEvent', { type: 'keyDown', key: 'Escape', code: 'Escape', windowsVirtualKeyCode: 27 }).then(() =>
    sb.send('Input.dispatchKeyEvent', { type: 'keyUp', key: 'Escape', code: 'Escape', windowsVirtualKeyCode: 27 }));

// Frame recorder in the sidebar page.
const start = () => sb.js(`(() => { const r = window.__ft = { d: [], on: true, last: 0 };
  const f = (t) => { if (!r.on) return; if (r.last) r.d.push(t - r.last); r.last = t; requestAnimationFrame(f); }; requestAnimationFrame(f); return 1; })()`);
const stop = () => sb.js(`(() => { const r = window.__ft; r.on = false; return r.d; })()`);
function stats(d) {
  if (!d.length) return { n: 0 };
  const s = [...d].sort((a, b) => a - b);
  const q = (p) => s[Math.min(s.length - 1, Math.floor(s.length * p))];
  return { n: d.length, median: +q(0.5).toFixed(1), p95: +q(0.95).toFixed(1), max: +s.at(-1).toFixed(1), over16: d.filter((x) => x > 17.5).length, over33: d.filter((x) => x > 34).length };
}

const results = {};
// Leak check: the sidebar's JS heap and DOM size after a full GC, before and after all the scenarios.
async function heap() {
  await sb.send('HeapProfiler.collectGarbage');
  await sleep(300);
  await sb.send('HeapProfiler.collectGarbage');
  const h = await sb.send('Runtime.getHeapUsage');
  return { usedKB: Math.round((h?.usedSize ?? 0) / 1024), nodes: await sb.js('document.getElementsByTagName("*").length') };
}
async function scenario(name, body) {
  const all = [];
  for (let i = 0; i < rounds; i++) {
    await start();
    try {
      await body(i);
    } catch (e) {
      console.log(`warn  ${name}: ${String(e).slice(0, 120)}`);
    }
    all.push(...(await stop()));
    await sleep(250);
  }
  results[name] = stats(all);
  console.log(`${name.padEnd(16)} ${JSON.stringify(results[name])}`);
}

// Tabs to work with.
for (let i = 0; i < 8; i++) await call('tabs.new', { url: 'about:blank' });
await sleep(1500);

results.heapBefore = await heap();
await scenario('main-menu', async () => {
  await click('.nav [aria-haspopup="menu"]:last-of-type');
  await sleep(400);
  await escape();
  await sleep(300);
});
await scenario('tab-menu+sub', async () => {
  await click('.row:not(.cell, .newrow, .gh) .tab.active', 'right');
  await sleep(350);
  const c = await center('[role^="menuitem"][aria-haspopup="menu"]');
  if (c) {
    await mouse('mouseMoved', c.x - 4, c.y);
    await mouse('mouseMoved', c.x, c.y);
    await sleep(600);
  }
  await escape();
  await sleep(120);
  await escape();
  await sleep(300);
});
await scenario('tab-open-close', async () => {
  await call('tabs.new', { url: 'about:blank' });
  await sleep(450);
  const last = (await call('wheel.testState'))?.tabs?.at?.(-1)?.id;
  if (last) await call('tabs.close', { id: last });
  await sleep(450);
});
await scenario('tab-drag', async () => {
  const rows = await sb.js(`[...document.querySelectorAll('.row:not(.cell, .newrow, .gh) .tab')].slice(-6).map((e) => { const r = e.getBoundingClientRect(); return { x: r.left + 40, y: r.top + r.height / 2 }; })`);
  if (!rows || rows.length < 4) throw new Error('rows');
  const a = rows[0];
  const b = rows.at(-1);
  await mouse('mouseMoved', a.x, a.y);
  await mouse('mousePressed', a.x, a.y);
  for (let k = 1; k <= 30; k++) {
    await mouse('mouseMoved', a.x, a.y + ((b.y - a.y) * k) / 30);
    await sleep(16);
  }
  await mouse('mouseReleased', b.x, b.y);
  await sleep(450);
});

results.heapAfter = await heap();
console.log(`heap             before ${JSON.stringify(results.heapBefore)} after ${JSON.stringify(results.heapAfter)}`);

// The Quick Wheel reports its own frame intervals (its page draws in its own overlay).
const setup = await call('wheel.testSetup');
if (setup?.ok) {
  await call('nav.go', { text: 'about:blank' });
  await sleep(800);
  const state = () => call('wheel.testState');
  await call('wheel.testPerf', { on: true });
  const frames = [];
  for (let r = 0; r < rounds; r++) {
    const p = await call('wheel.testTabPoint', { x: 500, y: 300 });
    const before = (await state()).opens;
    await call('wheel.testMouse', { type: 'down', x: p.x, y: p.y });
    let s = null;
    for (let i = 0; i < 40 && !s; i++) {
      const st = await state();
      if (st.opens > before && st.open && st.visible) s = st;
      else await sleep(75);
    }
    if (!s) {
      await call('wheel.testMouse', { type: 'up', x: p.x, y: p.y });
      continue;
    }
    for (let k = 0; k < 60; k++) {
      const a = (k / 60) * Math.PI * 4;
      await call('wheel.testMouse', { type: 'move', x: s.cx + Math.sin(a) * 90, y: s.cy - Math.cos(a) * 90 });
      await sleep(16);
    }
    await call('wheel.testMouse', { type: 'move', x: s.cx, y: s.cy });
    await call('wheel.testMouse', { type: 'up', x: s.cx, y: s.cy });
    for (let i = 0; i < 30; i++) {
      const st = await state();
      if (st.frames) {
        frames.push(st.frames);
        break;
      }
      await sleep(100);
    }
    await sleep(400);
  }
  await call('wheel.testPerf', { on: false });
  results.wheel = frames;
  console.log(`wheel            ${frames.join(' | ')}`);
}
if (jsonOut) writeFileSync(jsonOut, JSON.stringify(results, null, 2));
process.exit(0);
