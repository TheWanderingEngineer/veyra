// Screenshots of the ambient mini-player (tools/design/shots.ps1 -Script shots_ambient.mjs):
//   node shots_ambient.mjs <cdp port> <demo base url> <out dir> <tag>
// Dark and light; paused with two layers (and a saved mix), playing with three, a preset playing, the pointer over
// a layer's row, the "Add from YouTube" field open, the "Save mix" field open, the narrowest sidebar (200 px), and
// two YouTube sources, one of them in the mix (mocked inside the sidebar page: nothing asks YouTube).
// The finish is the profile's (pass -Prefs 'appearance.finish|2|aurora' to shots.ps1 for another one). Everything
// is driven through the bridge and CDP on the test port; the sounds go to the null sink (shots.ps1).
// Then a few checks of the panel's motion and behaviour, printed as "check ... ok|FAIL": a new layer's row and the
// sections above it animate, a removed one leaves, the wheel moves the rail of mixes, and the sidebar threw nothing.
import { mkdirSync, writeFileSync } from 'node:fs';

const [port, , outDir, tag = 'ambient'] = process.argv.slice(2);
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
          if (msg.method === 'Runtime.exceptionThrown') thrown.push(JSON.stringify(msg.params.exceptionDetails).slice(0, 300));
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

const thrown = [];
const side = await open((t) => t.url.startsWith('veyra://ui/'));
await side.send('Runtime.enable');
const popOpen = () => side.js(`!!document.querySelector('.footer .pop')`);
async function toggle(want) {
  if ((await popOpen()) !== want) await side.js(`document.querySelector('.footer .amb-x').click()`);
  for (let i = 0; i < 40 && (await popOpen()) !== want; i++) await sleep(100);
  await sleep(700); // Arrival and the first state.
}
async function shot(name) {
  // The sidebar from above the panel down to the footer, at 2x.
  const box = await side.js(`(() => { const p = document.querySelector('.footer .pop'); const r = p ? p.getBoundingClientRect() : { top: innerHeight - 200 };
    return { y: Math.max(0, Math.floor(r.top) - 28), w: innerWidth, h: innerHeight }; })()`);
  const r = await side.send('Page.captureScreenshot', { format: 'png', clip: { x: 0, y: box.y, width: box.w, height: box.h - box.y, scale: 2 } });
  writeFileSync(`${outDir}/${tag}-${name}.png`, Buffer.from(r.data, 'base64'));
  console.log(`shot  ${tag}-${name}.png`);
}
const move = (x, y) => side.send('Input.dispatchMouseEvent', { type: 'mouseMoved', x, y });
const layers = async (list) => {
  await side.bridge('ambient.stop', {});
  const st = await side.bridge('ambient.getState', {});
  for (const l of st?.mix?.layers ?? []) await side.bridge('ambient.setSound', { sound: l.sound, volume: 0 });
  for (const [sound, volume] of list) await side.bridge('ambient.setSound', { sound, volume });
};
const playing = async (want) => {
  const st = await side.bridge('ambient.getState', {});
  if (!!st?.playing !== want) await side.bridge('ambient.toggle', {});
};

// YouTube sources without YouTube: while window.__yt is set, the library and the state the bridge parses carry two
// sources (as tools/design/shots_overlays.mjs does; cefQuery itself cannot be wrapped).
await side.js(`(() => {
  const poster = (a, b) => { const c = document.createElement('canvas'); c.width = 96; c.height = 54; const g = c.getContext('2d');
    const gr = g.createLinearGradient(0, 0, 96, 54); gr.addColorStop(0, a); gr.addColorStop(1, b); g.fillStyle = gr; g.fillRect(0, 0, 96, 54); return c.toDataURL('image/png'); };
  const yt = [
    { id: 1, videoId: 'aaaaaaaaaaa', name: 'Rain on a tin roof', title: 'Rain on a tin roof, 10 hours', duration: 36000, thumb: poster('#2b4a6f', '#89a8c8'), url: 'https://www.youtube.com/watch?v=aaaaaaaaaaa', options: {} },
    { id: 2, videoId: 'bbbbbbbbbbb', name: 'Cafe in Lisbon', title: 'Cafe ambience, Lisbon', duration: 5400, thumb: poster('#6b3f1f', '#e0a96d'), url: 'https://www.youtube.com/watch?v=bbbbbbbbbbb', options: {} },
  ];
  const has = (o, ...keys) => o && typeof o === 'object' && !Array.isArray(o) && keys.every((k) => k in o);
  const parse = JSON.parse;
  JSON.parse = function (text, reviver) {
    const o = parse.call(this, text, reviver);
    if (!window.__yt) return o;
    if (has(o, 'sounds', 'presets', 'mixes')) return { ...o, youtube: yt };
    if (has(o, 'playing', 'pausedBy', 'mix') && o.mix) return { ...o, mix: { ...o.mix, yt: [{ source: 1, volume: 0.55, muted: false, solo: false }] },
      youtube: [{ source: 1, status: o.playing ? 'playing' : 'paused', error: '', message: '', position: 1234, duration: 36000, speed: 1, at: Date.now() }] };
    return o;
  };
  return 1;
})()`);

// A saved mix next to the presets, like a profile in use.
await layers([['rain', 0.5], ['fire', 0.4]]);
const saved = await side.bridge('ambient.saveMix', { name: 'Test1' });
if (typeof saved === 'string') console.log(`note  saveMix: ${saved}`);

for (const theme of ['dark', 'light']) {
  await side.bridge('settings.set', { key: 'appearance.theme', value: theme });
  await sleep(500);
  try {
    // Paused, two layers: the owner's screenshot.
    await layers([['rain', 0.27], ['crickets', 0.23]]);
    await playing(false);
    await toggle(true);
    await shot(`${theme}-paused`);

    // Playing, three layers.
    await side.bridge('ambient.setSound', { sound: 'fire', volume: 0.6 });
    await playing(true);
    await sleep(900);
    await shot(`${theme}-playing`);

    // The pointer over a layer's row, then over a sound tile.
    const row = await side.js(`(() => { const e = document.querySelector('.footer .pop .mixer li'); if (!e) return null; const r = e.getBoundingClientRect();
      return { x: r.left + r.width * 0.3, y: r.top + r.height / 2 }; })()`);
    if (row) {
      await move(row.x, row.y);
      await sleep(400);
      await shot(`${theme}-playing-row-hover`);
      await move(4, 4);
    }

    // A preset playing (its chip lit).
    const lib = await side.bridge('ambient.getLibrary', {});
    const preset = (lib?.presets ?? []).find((p) => /rainy/i.test(p.name)) ?? lib?.presets?.[0];
    if (preset) {
      await side.bridge('ambient.play', { preset: preset.id });
      await sleep(900);
      await shot(`${theme}-preset`);
    }

    // "Add from YouTube" open, then "Save mix" open.
    if (await side.js(`(() => { const b = document.querySelector('.footer .pop .yt .add'); if (b) b.click(); return !!b; })()`)) {
      await sleep(500);
      await shot(`${theme}-youtube-add`);
      await side.js(`document.querySelector('.footer .pop .yt .add')?.click()`);
      await sleep(300);
    }
    if (await side.js(`(() => { const b = [...document.querySelectorAll('.footer .pop .foot button')].find((x) => /save mix/i.test(x.textContent)); if (b) b.click(); return !!b; })()`)) {
      await sleep(500);
      await shot(`${theme}-save`);
      await side.js(`[...document.querySelectorAll('.footer .pop .save button')].find((x) => /cancel/i.test(x.textContent))?.click()`);
      await sleep(300);
    }

    // The narrowest sidebar.
    await side.bridge('sidebar.setWidth', { width: 200, commit: true });
    await sleep(700);
    await shot(`${theme}-narrow`);
    await side.bridge('sidebar.setWidth', { width: 264, commit: true });
    await sleep(500);
    await toggle(false);

    // YouTube sources (mocked), one in the mix.
    await side.js('window.__yt = true');
    await toggle(true);
    await shot(`${theme}-youtube`);
    await toggle(false);
    await side.js('window.__yt = false');
  } catch (e) {
    console.log(`FAIL  ${theme}: ${String(e).slice(0, 300)}`);
  }
}
// ---- checks
const check = (name, ok, detail = '') => console.log(`check ${name}: ${ok ? 'ok' : 'FAIL'} ${detail}`);
try {
  await layers([['rain', 0.3]]);
  await toggle(true);
  await sleep(600); // The panel animates changes only once it has settled.
  const sample = `(() => { const p = document.querySelector('.footer .pop'); const rows = [...p.querySelectorAll('.mixer li')];
    return { rows: rows.length, row: rows.map((x) => x.getAnimations().length), sections: [...p.children].map((x) => x.getAnimations().length) }; })()`;
  await side.js(`document.querySelector('.footer .pop .tile[aria-label="Wind"]').click()`);
  let seen = null;
  for (let i = 0; i < 100 && !(seen && seen.rows === 2); i++) {
    seen = await side.js(sample);
    if (seen.rows !== 2) await sleep(10);
  }
  check('layer added: its row animates in', seen.rows === 2 && seen.row.some((n) => n > 0), JSON.stringify(seen.row));
  await sleep(50); // The panel's new size is seen at the next frame.
  seen = await side.js(sample);
  check('layer added: the sections above glide', seen.sections.filter((n) => n > 0).length >= 3, JSON.stringify(seen.sections));
  await sleep(500);
  const lit = await side.js(`(() => { const t = document.querySelector('.footer .pop .tile[aria-label="Wind"]'); const c = getComputedStyle(t); return t.getAttribute('aria-pressed') + ' ' + c.color; })()`);
  check('the key is lit', lit.startsWith('true'), lit);
  await side.js(`document.querySelector('.footer .pop .mixer li:last-child .remove').click()`);
  await sleep(700);
  check('layer removed', (await side.js(sample)).rows === 1);
  const wheel = await side.js(`(async () => { const r = document.querySelector('.footer .pop .chips'); const before = r.scrollLeft;
    const kept = r.dispatchEvent(new WheelEvent('wheel', { deltaY: 120, bubbles: true, cancelable: true }));
    await new Promise((res) => setTimeout(res, 700)); return { kept, moved: r.scrollLeft - before, room: r.scrollWidth - r.clientWidth }; })()`);
  check('the wheel moves the rail of mixes', !wheel.kept && wheel.moved > 60, JSON.stringify(wheel));
  for (let i = 0; i < 2; i++) {
    const st = await side.bridge('ambient.toggle', {});
    await sleep(500);
    const shown = await side.js(`document.querySelector('.footer .pop').classList.contains('playing') + ' ' + document.querySelector('.footer .pop .play').getAttribute('aria-label')`);
    check(`${st.playing ? 'playing' : 'paused'} state shown`, shown === (st.playing ? 'true Pause' : 'false Play'), shown);
  }
  await toggle(false);
} catch (e) {
  check('checks ran', false, String(e).slice(0, 300));
}
check('no exception in the sidebar', thrown.length === 0, thrown.join(' | '));
await side.bridge('ambient.stop', {});
side.close();
