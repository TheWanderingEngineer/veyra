// A page's full screen inside a window that is already full screen (WIN-005), over the test-only CDP port (TST-003),
// for tests/window/fullscreen_e2e.ps1 (Windows) and tests/window/fullscreen_e2e_mac.sh:
//   node fullscreen_cdp.mjs <port> <win|mac>
// The window's full screen comes from window.stateTest {setFullscreen} (VEYRA_TEST_HOOKS; the way the macOS green
// button or Ctrl+Cmd+F's system full screen does it) and from the "window.fullscreen" command (Veyra's own full
// screen, F11 / Ctrl+Cmd+F); the page's from requestFullscreen()/exitFullscreen() run in the page with a user gesture
// (CDP), as a video player's button does. Never OS input.
//   1. window in system full screen, page enters and leaves full screen -> the window stays in full screen;
//   2. window in Veyra's full screen (F11), the same -> it stays in Veyra's full screen;
//   3. a normal window, the same -> the page's full screen takes the window to full screen and back.
// Prints "PASS|FAIL <what>" and "INFO <what>" lines; exits 1 on any failure.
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

const server = createServer((req, res) => {
  res.writeHead(200, { 'content-type': 'text/html; charset=utf-8' });
  // The whole page is the "full screen" button of a video player (a click anywhere asks for it).
  res.end(`<!doctype html><title>FS video</title><body style="margin:0;background:#123">
    <div id="v" style="position:fixed;inset:0;background:#c33"></div>
    <script>document.getElementById('v').onclick = () => document.getElementById('v').requestFullscreen()
      .then(() => (window.last = 'ok'), (e) => (window.last = String(e)));</script>`);
});
await new Promise((r) => server.listen(0, '127.0.0.1', r));
const pageUrl = `http://127.0.0.1:${server.address().port}/video`;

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
  const js = async (expression, userGesture = false) => {
    const r = await send('Runtime.evaluate', { expression, awaitPromise: true, returnByValue: true, userGesture });
    if (r.exceptionDetails) throw new Error(JSON.stringify(r.exceptionDetails).slice(0, 300));
    return r.result.value;
  };
  return { ws, send, js };
}
const until = async (fn, ms = 8000) => {
  for (let waited = 0; waited < ms; waited += 100) {
    try {
      if (await fn()) return true;
    } catch {
      /* Not yet. */
    }
    await sleep(100);
  }
  return false;
};

let sidebarTarget;
for (let i = 0; i < 150 && !sidebarTarget; i++) {
  sidebarTarget = (await targets()).find((x) => x.type === 'page' && x.url.startsWith('veyra://ui/'));
  if (!sidebarTarget) await sleep(300);
}
if (!check(!!sidebarTarget, 'sidebar target')) process.exit(1);
const sb = await connect(sidebarTarget);
await until(() => sb.js("typeof window.cefQuery === 'function'"), 10000);
const call = (cmd, args = {}) =>
  sb.js(`new Promise((res) => window.cefQuery({ request: JSON.stringify({ v: 1, cmd: ${JSON.stringify(cmd)}, args: ${JSON.stringify(args)} }),
    persistent: false, onSuccess: (r) => { try { res(JSON.parse(r)); } catch { res(r); } }, onFailure: (c, m) => res(c + ' ' + m) }))`);
const state = () => call('window.stateTest');
const brief = (s) => `window=${s.fullscreen} veyra=${s.veyraFullscreen} page=${s.pageFullscreen} max=${s.maximized}`;

await call('tabs.new', { url: pageUrl });
let page;
await until(async () => {
  page = (await targets()).find((x) => x.type === 'page' && x.url === pageUrl);
  return !!page;
}, 10000);
if (!check(!!page, 'the video page is open')) process.exit(1);
const pg = await connect(page);
await until(() => pg.js("document.readyState === 'complete'"), 10000);
// Windows: script with a user gesture (CDP). macOS refuses a DevTools-made request (KNOWN_GAPS #23), so a real
// click (an NSEvent posted to Veyra's own window, window.macInputTest) presses the page's button there.
const enterPage = async () => {
  if (!mac) return pg.js(`document.getElementById('v').requestFullscreen().then(() => 'ok', (e) => String(e))`, true);
  await pg.js(`window.last = ''`);
  await call('window.macInputTest', { activate: true, click: [200, 200], inPage: true });
  await until(() => pg.js(`window.last !== ''`), 5000);
  return pg.js(`window.last`);
};
const exitPage = () => pg.js(`document.fullscreenElement ? document.exitFullscreen().then(() => 'ok', (e) => String(e)) : 'none'`, true);
// macOS full screen transitions animate (about a second); a settled state is required before the next step.
const settle = () => sleep(mac ? 1500 : 600);

async function pageCycle(label, want) {
  const hadKeys = await pg.js('document.hasFocus()');
  check((await enterPage()) === 'ok', `${label}: the page asks for full screen`);
  check(await until(async () => (await state()).pageFullscreen === true), `${label}: the page is in full screen`, brief(await state()));
  await settle();
  check((await state()).fullscreen === true, `${label}: the window is in full screen with it`, brief(await state()));
  // The keys stay with the page in full screen (a video's Space / K / arrows; owner report before 0.4.0: the
  // window's full screen left the focus on the frame). Only when the page had them: a test window behind the
  // owner's apps has no focus to give.
  if (hadKeys) check(await until(() => pg.js('document.hasFocus()'), 3000), `${label}: the page keeps the keys in full screen`);
  else console.log(`INFO  ${label}: the page had no focus before (window not in front); focus not checked`);
  check((await exitPage()) === 'ok', `${label}: the page leaves full screen (as a video's exit button)`);
  check(await until(async () => (await state()).pageFullscreen === false), `${label}: the page is out of full screen`, brief(await state()));
  await settle();
  await sleep(mac ? 1500 : 500); // Long enough for a wrong exit to show.
  const s = await state();
  check(s.fullscreen === want.fullscreen && s.veyraFullscreen === want.veyra, `${label}: the window ${want.fullscreen ? 'stays' : 'leaves'} full screen`, brief(s));
}

// 1. System full screen (the macOS green button; Windows: the window's own full screen without Veyra's mode).
await call('window.stateTest', { setFullscreen: true });
check(await until(async () => (await state()).fullscreen === true, 8000), 'system full screen: the window is in full screen', brief(await state()));
await settle();
check((await state()).veyraFullscreen === false, 'system full screen: not Veyra\'s own full screen mode');
await pageCycle('system full screen', { fullscreen: true, veyra: false });
await call('window.stateTest', { setFullscreen: false });
check(await until(async () => (await state()).fullscreen === false, 8000), 'system full screen: left again', brief(await state()));
await settle();

// 2. Veyra's own full screen (F11 / Ctrl+Cmd+F: the "window.fullscreen" command).
await call('commands.run', { id: 'window.fullscreen' });
check(await until(async () => (await state()).veyraFullscreen === true && (await state()).fullscreen === true, 8000), 'Veyra full screen: on', brief(await state()));
await settle();
await pageCycle('Veyra full screen', { fullscreen: true, veyra: true });
await call('commands.run', { id: 'window.fullscreen' });
check(await until(async () => (await state()).fullscreen === false, 8000), 'Veyra full screen: off again', brief(await state()));
await settle();

// 3. A normal window: the page's full screen is the only reason for the window's.
await pageCycle('normal window', { fullscreen: false, veyra: false });

pg.ws.close();
sb.ws.close();
server.close();
process.exit(failed ? 1 : 0);
