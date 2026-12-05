// Drives the sidebar and veyra://settings/#sounds over the test-only CDP port (TST-003) for
// tests/sounds/sounds_e2e.ps1. The browser runs with --veyra-sounds-null-sink: the sound player renders to a null
// output, nothing is heard. The sounds.test* hooks (VEYRA_TEST_HOOKS builds only) report what the player received.
//   node sounds_cdp.mjs <port> <shotsDir|"">
// Prints "PASS|FAIL <what>" lines and exits 1 on any failure. Input is CDP events into the pages only.
import { mkdirSync, writeFileSync } from 'node:fs';

const [port, shotsDir] = process.argv.slice(2);
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
let failed = 0;
const check = (ok, what, detail = '') => {
  console.log(`${ok ? 'PASS' : 'FAIL'}  ${what}${!ok && detail ? ` (${detail})` : ''}`);
  if (!ok) failed++;
};

async function targets() {
  for (let i = 0; i < 100; i++) {
    try {
      const list = await (await fetch(`http://127.0.0.1:${port}/json/list`)).json();
      const settings = list.find((t) => t.type === 'page' && t.url.startsWith('veyra://settings'));
      const sidebar = list.find((t) => t.url.startsWith('veyra://ui/'));
      if (settings && sidebar) return { settings, sidebar };
    } catch {
      /* Not up yet. */
    }
    await sleep(300);
  }
  throw new Error('no veyra://settings or veyra://ui target');
}

async function connect(target) {
  const ws = new WebSocket(target.webSocketDebuggerUrl);
  await new Promise((res, rej) => ((ws.onopen = res), (ws.onerror = rej)));
  let seq = 0;
  const pending = new Map();
  const exceptions = [];
  ws.onmessage = (m) => {
    const msg = JSON.parse(m.data);
    if (msg.id && pending.has(msg.id)) {
      const p = pending.get(msg.id);
      pending.delete(msg.id);
      msg.error ? p.rej(new Error(JSON.stringify(msg.error))) : p.res(msg.result);
    } else if (msg.method === 'Runtime.exceptionThrown') {
      exceptions.push(msg.params.exceptionDetails?.exception?.description ?? msg.params.exceptionDetails?.text);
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
    if (r.exceptionDetails) throw new Error(`evaluate: ${JSON.stringify(r.exceptionDetails).slice(0, 300)}`);
    return r.result.value;
  };
  // One bridge command from this page (the same envelope as the UI's own bridge).
  const q = (cmd, args = {}) =>
    js(`new Promise((res, rej) => window.cefQuery({ request: ${JSON.stringify(JSON.stringify({ v: 1, cmd, args }))},
      onSuccess: (r) => res(JSON.parse(r)), onFailure: (c, m) => rej(new Error(c + ' ' + m)) }))`);
  const clickAt = async (x, y) => {
    for (const type of ['mouseMoved', 'mousePressed', 'mouseReleased']) {
      await send('Input.dispatchMouseEvent', { type, x, y, button: 'left', clickCount: 1 });
    }
  };
  const click = async (selector) => {
    const box = await js(`(() => { const e = document.querySelector(${JSON.stringify(selector)}); if (!e) return null;
      e.scrollIntoView({ block: 'center', inline: 'nearest' }); const b = e.getBoundingClientRect();
      return { x: b.x + b.width / 2, y: b.y + b.height / 2 }; })()`);
    if (!box) return false;
    await clickAt(box.x, box.y);
    return true;
  };
  const key = async (k, code, keyCode) => {
    for (const type of ['rawKeyDown', 'keyUp']) {
      await send('Input.dispatchKeyEvent', { type, key: k, code, windowsVirtualKeyCode: keyCode });
    }
  };
  await send('Runtime.enable');
  await send('Page.enable');
  return { send, js, q, click, clickAt, key, exceptions };
}

const t = await targets();
const page = await connect(t.settings);
const side = await connect(t.sidebar);
const until = async (fn, ms = 4000) => {
  for (let waited = 0; waited < ms; waited += 100) {
    if (await fn()) return true;
    await sleep(100);
  }
  return false;
};
const stats = () => page.q('sounds.testStats');
const playedOf = async (id) => (await stats()).played[id];
const droppedOf = async (why) => (await stats()).dropped[why];
const run = (id) => side.q('commands.run', { id });
const shot = async (name) => {
  if (!shotsDir) return;
  mkdirSync(shotsDir, { recursive: true });
  const r = await page.send('Page.captureScreenshot', { format: 'png' });
  writeFileSync(`${shotsDir}/${name}.png`, Buffer.from(r.data, 'base64'));
};

await page.send('Emulation.setDeviceMetricsOverride', { width: 1180, height: 1500, deviceScaleFactor: 1, mobile: false });
check(await until(() => page.js(`!!document.getElementById('sfx-enabled') && !!document.querySelector('#sounds-events .ev')`), 10000),
  'the Sound effects section loads (deep link #sounds)');

// 1. Off by default; nothing runs while off.
check(await page.js(`document.getElementById('sfx-enabled').checked === false`), 'sound effects are off by default');
let s = await stats();
check(!s.playerMade && !s.threadAlive, 'no player, thread or device while off', JSON.stringify(s));
let r = await page.q('sounds.testCue', { cue: 'download' });
check(r.played === false && r.reason === 'disabled', 'a cue while off is not played', JSON.stringify(r));
check(await page.js(`document.querySelectorAll('#sounds-events .ev').length === 12 && document.querySelectorAll('.packs .pack').length === 5`),
  'twelve sounds and five styles are listed');

// 2. Screenshots: light and dark, three finishes.
for (const [theme, finish] of [['light', 'matte'], ['dark', 'matte'], ['light', 'glossy'], ['dark', 'frosted'], ['dark', 'aurora'], ['light', 'paper']]) {
  await page.q('settings.set', { key: 'appearance.theme', value: theme });
  await page.q('settings.set', { key: 'appearance.finish', value: finish });
  await until(() => page.js(`document.documentElement.dataset.finish === '${finish}'`), 3000);
  await page.js(`scrollTo(0, 0); 1`);
  await sleep(500);
  await shot(`sounds-${theme}-${finish}`);
}
await page.q('settings.set', { key: 'appearance.theme', value: 'system' });
await page.q('settings.set', { key: 'appearance.finish', value: 'matte' });

// 3. A preview plays while off (a person pressed it), through the native player.
const playBtn = (id) => `#sounds-events .ev:has(#sfx-on-${id}) button.play`;
check(await page.click(playBtn('bookmark')), 'the bookmark preview button is there');
check(await until(async () => (await stats()).previews === 1 && (await stats()).triggers >= 1, 3000), 'a preview reaches the player');
s = await stats();
check(s.threadAlive && s.outputOpen && !s.device && s.sampleRate === 48000, 'the player opened the null output (no device)', JSON.stringify(s));

// 4. Turning sound effects on (the switch).
await page.click('#sfx-enabled');
check(await until(async () => (await page.q('sounds.getSettings')).enabled === true), 'the switch turns sound effects on');
await page.q('sounds.testReset');
await sleep(400);

// 5. Native tab events, from the sidebar: open, switch, pin, unpin, close.
const clickedNewTab = await side.click('button.new-tab');
if (!clickedNewTab) await run('tab.new');
check(await until(async () => (await playedOf('tabOpen')) === 1, 3000), `opening a tab plays "Open a tab" (${clickedNewTab ? 'new tab button' : 'command'})`);
await sleep(500);
s = await stats();
check(s.played.tabSwitch === 0, 'the new tab becoming active is not a switch', JSON.stringify(s.played));
await run('tab.next');
check(await until(async () => (await playedOf('tabSwitch')) === 1), 'Ctrl+Tab (tab.next) plays "Switch tabs"');
await sleep(300);
await run('tab.togglePin');
check(await until(async () => (await playedOf('pin')) === 1), 'pinning plays "Pin"');
await sleep(300);
await run('tab.togglePin');
check(await until(async () => (await playedOf('unpin')) === 1), 'unpinning plays the mirrored pin sound');
await sleep(300);
await run('tab.next');
check(await until(async () => (await playedOf('tabSwitch')) === 2), 'switching back');
await sleep(400);
await run('tab.close');
check(await until(async () => (await playedOf('tabClose')) === 1), 'closing a tab plays "Close a tab"');
await sleep(500);
check((await playedOf('tabSwitch')) === 2, 'the neighbour taking over is not a switch');

// 6. Sidebar menus and clicks (reported by ui/src/lib/sounds.ts).
await sleep(300);
check(await side.click('[aria-haspopup="menu"]'), 'the main menu button is there');
check(await until(async () => (await playedOf('menuOpen')) === 1), 'opening the main menu plays "Open a menu"');
await sleep(300);
await side.key('Escape', 'Escape', 27);
check(await until(async () => (await playedOf('menuClose')) === 1), 'Esc closing it plays "Close a menu"');
check((await playedOf('click')) === 0, 'the click that opened the menu made no second sound');
await sleep(400);
await side.js(`(() => { const b = document.createElement('button'); b.id = 'sfx-test-button'; b.textContent = 'x';
  Object.assign(b.style, { position: 'fixed', left: '4px', top: '4px', width: '40px', height: '24px', zIndex: 99999 });
  document.body.append(b); return 1; })()`);
await side.click('#sfx-test-button');
check(await until(async () => (await playedOf('click')) === 1), 'a plain sidebar button plays "Click"');

// 7. Cues from other features (FeatureHost::Cue), private windows.
await sleep(300);
r = await page.q('sounds.testCue', { cue: 'download' });
check(r.played === true && (await playedOf('download')) === 1, 'a finished download plays', JSON.stringify(r));
r = await page.q('sounds.testCue', { cue: 'bookmark' });
check(r.played === true, 'an added bookmark plays');
r = await page.q('sounds.testCue', { cue: 'error', private: true });
check(r.played === false && r.reason === 'private', 'a private window stays silent by default', JSON.stringify(r));
await page.click('#sfx-private');
await until(async () => (await page.q('sounds.getSettings')).private === true);
r = await page.q('sounds.testCue', { cue: 'error', private: true });
check(r.played === true, 'with "Play in private windows" on, it plays', JSON.stringify(r));
await page.click('#sfx-private');

// 8. Rate limits: a burst of clicks makes one sound, not twenty.
await sleep(400);
const before = await stats();
await side.js(`Promise.all(Array.from({ length: 20 }, () => new Promise((res) => window.cefQuery({
  request: JSON.stringify({ v: 1, cmd: 'sounds.play', args: { event: 'click' } }), onSuccess: res, onFailure: res })))).then(() => 1)`);
const after = await stats();
const burstPlayed = after.played.click - before.played.click;
check(burstPlayed >= 1 && burstPlayed <= 2 && after.dropped.rate - before.dropped.rate >= 18,
  `20 clicks at once: ${burstPlayed} played, ${after.dropped.rate - before.dropped.rate} dropped`);

// 9. Quiet while the system is busy (simulated), and the switch for it.
await sleep(400);
await page.q('sounds.testConfig', { busy: 'busy' });
r = await page.q('sounds.testCue', { cue: 'download' });
check(r.played === false && r.reason === 'busy', 'busy (presentation, full screen): silent', JSON.stringify(r));
await page.click('#sfx-busy');
await until(async () => (await page.q('sounds.getSettings')).quietWhenBusy === false);
await sleep(350);
r = await page.q('sounds.testCue', { cue: 'download' });
check(r.played === true, 'with "Stay quiet" off, busy does not matter', JSON.stringify(r));
await page.click('#sfx-busy');
await page.q('sounds.testConfig', { busy: 'auto' });

// 10. Per-event switch and the style.
await page.click('#sfx-on-tabSwitch');
await until(async () => (await page.q('sounds.getSettings')).events.find((e) => e.id === 'tabSwitch')?.on === false);
await run('tab.new');  // A second tab to switch to.
await sleep(600);
const offBefore = await droppedOf('eventOff');
await run('tab.next');
check(await until(async () => (await droppedOf('eventOff')) === offBefore + 1), 'a sound turned off is not played');
const previews = (await stats()).previews;
await page.click('.pack:has(input[value="glass"])');
check(await until(async () => (await page.q('sounds.getSettings')).pack === 'glass' && (await stats()).previews === previews + 1),
  'choosing Glass stores it and plays a sample');

// 11. What the player received: bounded, finite, low latency.
s = await stats();
check(s.frames > 0 && s.peak > 0 && s.peak <= 1 && s.nonFinite === 0, `output bounded and finite (peak ${s.peak.toFixed(3)})`, JSON.stringify(s));
check(s.maxVoices >= 1 && s.maxVoices <= 6, `voices limited (most at once: ${s.maxVoices})`);
check(s.maxLatencyMs < 40, `latency from cue to output: last ${s.lastLatencyMs.toFixed(1)} ms, max ${s.maxLatencyMs.toFixed(1)} ms (null output, 10 ms period)`);
console.log(`INFO  player: ${s.triggers} sounds, ${s.starts} stream starts, ${s.frames} frames, CPU ${(s.cpuSeconds * 1000).toFixed(1)} ms`);

// 12. Off again: the output is released, the sidebar stops reporting clicks.
await page.click('#sfx-enabled');
check(await until(async () => !(await stats()).threadAlive && !(await stats()).outputOpen), 'turning them off releases the output and ends the thread');
await sleep(300);
const disabledBefore = await droppedOf('disabled');
await side.click('#sfx-test-button');
await sleep(500);
check((await droppedOf('disabled')) === disabledBefore, 'while off, the sidebar sends nothing for clicks');

// 13. After a silence the thread ends by itself (idle close) and the next sound opens it again.
await page.q('sounds.testConfig', { idleCloseMs: 300 });
await page.click(playBtn('download'));
check(await until(async () => (await stats()).threadAlive, 2000), 'a preview starts the thread');
check(await until(async () => !(await stats()).threadAlive, 4000), 'after a silence it ends by itself');

// 14. Reset.
await page.js(`[...document.querySelectorAll('#sounds-quiet .button')].find((b) => b.textContent.trim() === 'Reset')?.click(); 1`);
check(await until(async () => (await page.q('sounds.getSettings')).pack === 'veyra'), 'Reset restores the defaults');
await side.js(`document.getElementById('sfx-test-button')?.remove(); 1`);

check(page.exceptions.length === 0 && side.exceptions.length === 0, 'no script errors', [...page.exceptions, ...side.exceptions].join(' | '));
console.log(failed ? `RESULT FAIL (${failed})` : 'RESULT PASS');
process.exit(failed ? 1 : 0);
