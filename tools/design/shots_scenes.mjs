// New tab scenes: screenshots and cost (tools/design/shots.ps1 -Script shots_scenes.mjs):
//   node shots_scenes.mjs <cdp port> <demo base url> <out dir> <tag> [scene,scene,...|all] [seconds]
// For each animated background: sets it on the new tab page through the bridge, waits for the canvas, saves a
// screenshot (and a 2x crop of the middle), then counts for [seconds] the frames the scene draws (the page's
// animation frames that follow a draw) and reads the canvas size. Prints one line per scene; the launcher
// (shots.ps1) prints the CPU time of the browser's processes around the whole run when -Cpu is given. Finally it
// hides the page (another tab in front) and checks that the scene draws nothing while hidden.
import { mkdirSync, writeFileSync } from 'node:fs';

const [port, base, outDir, tag = 'scene', which = 'all', secondsArg = '6'] = process.argv.slice(2);
const seconds = Number(secondsArg) || 6;
const ALL = ['rain', 'aurora', 'night', 'snow', 'fireflies', 'embers', 'waves', 'lagoon', 'bokeh', 'clouds', 'lava', 'flow'];
const scenes = which === 'all' ? ALL : which.split(',');
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
mkdirSync(outDir, { recursive: true });

async function open(find, ms = 15000) {
  for (let waited = 0; waited < ms; waited += 200) {
    try {
      const list = await (await fetch(`http://127.0.0.1:${port}/json/list`)).json();
      const t = list.filter((x) => x.type === 'page').find(find);
      if (t) {
        const ws = new WebSocket(t.webSocketDebuggerUrl);
        await new Promise((res, rej) => ((ws.onopen = res), (ws.onerror = rej)));
        let seq = 0;
        const pending = new Map();
        ws.onmessage = (m) => {
          const msg = JSON.parse(m.data);
          const p = msg.id && pending.get(msg.id);
          if (!p) return;
          pending.delete(msg.id);
          msg.error ? p.rej(new Error(JSON.stringify(msg.error))) : p.res(msg.result);
        };
        const send = (method, params = {}) =>
          new Promise((res, rej) => {
            const id = ++seq;
            pending.set(id, { res, rej });
            ws.send(JSON.stringify({ id, method, params }));
          });
        const js = async (expression) => {
          const r = await send('Runtime.evaluate', { expression, awaitPromise: true, returnByValue: true });
          if (r.exceptionDetails) throw new Error(JSON.stringify(r.exceptionDetails).slice(0, 400));
          return r.result.value;
        };
        const bridge = (cmd, args = {}) =>
          js(`new Promise((res) => window.cefQuery({ request: JSON.stringify({ v: 1, cmd: ${JSON.stringify(cmd)}, args: ${JSON.stringify(args)} }),
            persistent: false, onSuccess: (r) => { try { res(JSON.parse(r)); } catch { res(r || true); } }, onFailure: (c, m) => res(c + ' ' + m) }))`);
        return { send, js, bridge, close: () => ws.close() };
      }
    } catch {
      /* Not up yet. */
    }
    await sleep(200);
  }
  throw new Error('target not found');
}

const sidebar = await open((t) => t.url.startsWith('veyra://ui/'));
await sidebar.bridge('settings.set', { key: 'appearance.theme', value: 'dark' });
const ntp = await open((t) => t.url.startsWith('veyra://newtab'));
await sleep(800);

// Counts the scene's draws: WebGL drawArrays calls on the page's canvas.
await ntp.js(`(() => { const p = WebGLRenderingContext.prototype, d = p.drawArrays; window.__draws = 0;
  p.drawArrays = function (...a) { window.__draws++; return d.apply(this, a); }; return 1; })()`);

for (const scene of scenes) {
  const r = await ntp.bridge('newtab.setConfig', { search: { background: scene } });
  if (typeof r === 'string') console.log(`FAIL  ${scene}: ${r}`);
  let ready = false;
  for (let i = 0; i < 60 && !ready; i++) {
    await sleep(100);
    ready = await ntp.js(`!!document.querySelector('canvas.live')`);
  }
  await sleep(1800); // The canvas fades in over 1.2 s.
  const shot = await ntp.send('Page.captureScreenshot', { format: 'png' });
  writeFileSync(`${outDir}/${tag}-${scene}.png`, Buffer.from(shot.data, 'base64'));
  const w = await ntp.js('innerWidth');
  const h = await ntp.js('innerHeight');
  const crop = await ntp.send('Page.captureScreenshot', { format: 'png', clip: { x: w * 0.55, y: h * 0.45, width: 480, height: 300, scale: 2 } });
  writeFileSync(`${outDir}/${tag}-${scene}@2x.png`, Buffer.from(crop.data, 'base64'));
  const before = await ntp.js('window.__draws');
  console.log(`MEASURE START ${scene}`);
  await sleep(seconds * 1000);
  console.log(`MEASURE END ${scene}`);
  const draws = (await ntp.js('window.__draws')) - before;
  const size = await ntp.js(`(() => { const c = document.querySelector('canvas'); return c ? c.width + 'x' + c.height : 'no canvas'; })()`);
  console.log(`scene ${scene.padEnd(10)} ${ready ? 'live' : 'NOT LIVE'}  canvas ${size}  ${(draws / seconds).toFixed(1)} draws/s`);
}

// Hidden: another tab in front; the scene must draw nothing.
await sidebar.bridge('tabs.new', { url: `${base}docs/` });
await sleep(1500);
const hiddenBefore = await ntp.js('window.__draws');
await sleep(3000);
const hiddenDraws = (await ntp.js('window.__draws')) - hiddenBefore;
console.log(`${hiddenDraws === 0 ? 'PASS' : 'FAIL'}  hidden page draws nothing (${hiddenDraws} draws in 3 s, visibility ${await ntp.js('document.visibilityState')})`);
await ntp.bridge('newtab.setConfig', { search: { background: 'none' } });
sidebar.close();
ntp.close();
console.log('done');
process.exit(0);
