// Live backgrounds end to end (NTP-003): run by tests/newtab/livebg_e2e.ps1 through tools/design/shots.ps1
// (-Script shots_livebg.mjs -Cpu), against a test build started with a test catalog and a loopback feed
// (--veyra-livebg-catalog-test, --veyra-livebg-base-test):
//   node shots_livebg.mjs <cdp port> <demo base url> <out dir> <tag> <sets: ignored> <server log> <catalog json>
// Checks, each printed as PASS/FAIL: the catalog and posters, download progress events, the retry with a Range
// request after a cut connection, a file with the wrong SHA-256 refused (and not served), playback (playing,
// paused while hidden, half speed for "Slow", poster only for "Still" and for reduced motion), a synced choice of a
// clip that is not downloaded yet (fetched on its own, with the note), the clip's tone for the text, and the
// Customize panel (thumbnails, progress ring, pick-when-ready, remove unused). Saves screenshots and prints
// MEASURE START/END lines around the cost measurements (shots.ps1 -Cpu prints the CPU use of each process kind).
import { mkdirSync, readFileSync, writeFileSync } from 'node:fs';

const [port, base, outDir, tag = 'livebg', , serverLog, catalogPath] = process.argv.slice(2);
const catalog = JSON.parse(readFileSync(catalogPath, 'utf8')).items;
const entry = (id) => catalog.find((x) => x.id === id);
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
mkdirSync(outDir, { recursive: true });

let failures = 0;
const check = (ok, what) => {
  if (!ok) failures++;
  console.log(`${ok ? 'PASS' : 'FAIL'}  ${what}`);
  return ok;
};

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

async function until(fn, ms = 20000, step = 100) {
  for (let waited = 0; waited < ms; waited += step) {
    const v = await fn();
    if (v) return v;
    await sleep(step);
  }
  return null;
}

const serverRequests = () =>
  readFileSync(serverLog, 'utf8')
    .split('\n')
    .filter(Boolean)
    .map((l) => JSON.parse(l));

const sidebar = await open((t) => t.url.startsWith('veyra://ui/'));
await sidebar.bridge('settings.set', { key: 'appearance.theme', value: 'dark' });
const ntp = await open((t) => t.url.startsWith('veyra://newtab'));
await sleep(800);
const tabIds = () => sidebar.js(`[...document.querySelectorAll('[data-key^="t"]')].map((e) => Number(e.dataset.key.slice(1)))`);
const ntpTab = (await tabIds())[0];
const shot = async (name, clip) => {
  const r = await ntp.send('Page.captureScreenshot', clip ? { format: 'png', clip } : { format: 'png' });
  writeFileSync(`${outDir}/${tag}-${name}.png`, Buffer.from(r.data, 'base64'));
};
const list = () => ntp.bridge('newtab.liveList', {});
const item = async (id) => (await list()).items?.find((x) => x.id === id);
const setBg = (bg, extra = {}) => ntp.bridge('newtab.setConfig', { style: 'search', search: { background: bg }, ...extra });

// Record the newtab.live events as the page's live chunk sees them (NewTab.svelte relays them as veyra:live).
await ntp.js(`(() => { window.__live = []; addEventListener('veyra:live', (e) => window.__live.push(e.detail.item)); return 1; })()`);

// ---------------------------------------------------------------------------------------------------------
// Catalog and posters

const first = await ntp.bridge('newtab.liveList', { posters: true });
check(first.available === true && first.items?.length === catalog.length, `catalog: ${first.items?.length} clips, available ${first.available}`);
const postersReady = await until(async () => { const l = await list(); return l.items?.length > 0 && l.items.every((x) => x.posterState === 'ready' && x.poster); });
check(!!postersReady, 'every poster downloaded and verified (posterState ready, veyra://livebg/ URL)');
const unknownDl = await ntp.bridge('newtab.liveDownload', { id: 'not-in-catalog' });
check(typeof unknownDl === 'string' && unknownDl.startsWith('404'), `unknown clip refused (${unknownDl})`);

// ---------------------------------------------------------------------------------------------------------
// Download with progress, a cut connection and the resume

const clip = entry('test-clip');
await ntp.bridge('newtab.liveDownload', { id: 'test-clip' });
const ready = await until(async () => (await item('test-clip'))?.state === 'ready', 60000, 200);
check(!!ready, 'test-clip downloaded, verified and ready');
const events = (await ntp.js('window.__live')).filter((x) => x.id === 'test-clip');
const partial = events.filter((x) => x.state === 'downloading' && x.received > 0 && x.received < clip.bytes);
check(partial.length >= 2, `progress events while downloading: ${partial.length} (${partial.map((x) => Math.round((100 * x.received) / clip.bytes) + '%').join(' ')})`);
check(events.at(-1)?.state === 'ready' && events.at(-1)?.video === `veyra://livebg/${clip.file}`, 'the last event says ready, with the video URL');
const reqs = serverRequests().filter((r) => r.path === `/backgrounds/${clip.file}`);
check(reqs.length >= 2 && reqs[0].cut && /^bytes=\d+-$/.test(reqs[1].range ?? '') && reqs[1].status === 206,
  `cut connection retried with a Range request (${reqs.map((r) => `${r.status}${r.range ? ' ' + r.range : ''}${r.cut ? ' cut' : ''}`).join(', ')})`);
check(serverRequests().every((r) => !r.cookie && !r.authorization), 'no cookies or credentials sent to the feed');

// ---------------------------------------------------------------------------------------------------------
// Wrong SHA-256: refused, never served

await ntp.bridge('newtab.liveDownload', { id: 'bad-clip' });
const bad = await until(async () => {
  const x = await item('bad-clip');
  return x?.state === 'failed' ? x : null;
}, 60000, 200);
check(!!bad && !bad.video && /did not match/.test(bad.error ?? ''), `wrong hash refused: state ${bad?.state}, error "${bad?.error}"`);
const mediaLoads = (url) =>
  ntp.js(`new Promise((res) => { const v = document.createElement('video'); v.muted = true; v.preload = 'auto';
    v.oncanplay = () => res('loads'); v.onerror = () => res('error'); setTimeout(() => res('timeout'), 5000); v.src = ${JSON.stringify(url)}; })`);
check((await mediaLoads(`veyra://livebg/${entry('bad-clip').file}`)) === 'error', 'the refused file is not served at veyra://livebg/');
check((await mediaLoads(`veyra://livebg/${clip.file}`)) === 'loads', 'the verified file plays from veyra://livebg/ (CSP media-src allows it)');
check((await mediaLoads(`${base}docs/`)) !== 'loads', 'CSP blocks any other media source on the page');

// ---------------------------------------------------------------------------------------------------------
// Cost: no background first (the reference)

await setBg('none');
await sleep(1500);
console.log('MEASURE START none');
await sleep(6000);
console.log('MEASURE END none');

// ---------------------------------------------------------------------------------------------------------
// Playback

await setBg('live:test-clip', { backdrop: { motion: 'normal', dim: 0, blur: 0, brightness: 100, text: 'auto' } });
const playing = await until(() =>
  ntp.js(`(() => { const v = document.querySelector('.backdrop video'); return !!v && !v.paused && v.currentTime > 0.2 && v.classList.contains('live'); })()`),
);
check(!!playing, 'live background plays (muted loop, faded in)');
const props = await ntp.js(`(() => { const v = document.querySelector('.backdrop video'); if (!v) return {}; return { muted: v.muted, loop: v.loop, rate: v.playbackRate, src: v.currentSrc, w: v.videoWidth, h: v.videoHeight, poster: !!document.querySelector('.backdrop .media img') }; })()`);
check(props.muted && props.loop && props.rate === 1 && props.src === `veyra://livebg/${clip.file}` && props.poster,
  `video: muted ${props.muted}, loop ${props.loop}, rate ${props.rate}, ${props.w}x${props.h}, poster under it ${props.poster}`);
await sleep(1500);
await shot('playing');
// Frames shown per second (requestVideoFrameCallback) while CPU is measured.
await ntp.js(`(() => { window.__frames = 0; const v = document.querySelector('.backdrop video'); if (!v) return 0;
  const tick = () => { window.__frames++; v.requestVideoFrameCallback(tick); }; v.requestVideoFrameCallback(tick); return 1; })()`);
console.log('MEASURE START live playing');
await sleep(6000);
console.log('MEASURE END live playing');
console.log(`info  ${((await ntp.js('window.__frames')) / 6).toFixed(1)} video frames/s shown while playing`);

await ntp.bridge('newtab.setConfig', { backdrop: { motion: 'slow' } });
const slow = await until(() => ntp.js(`document.querySelector('.backdrop video')?.playbackRate === 0.5`), 5000);
check(!!slow, '"Slow" plays at half speed (playbackRate 0.5)');
await ntp.bridge('newtab.setConfig', { backdrop: { motion: 'normal' } });

// Hidden: another tab in front pauses the video.
await sidebar.bridge('tabs.new', { url: `${base}docs/` });
const paused = await until(() =>
  ntp.js(`document.visibilityState === 'hidden' && document.querySelector('.backdrop video')?.paused === true`), 8000);
check(!!paused, 'paused while the page is hidden');
const t0 = await ntp.js(`document.querySelector('.backdrop video')?.currentTime ?? -1`);
console.log('MEASURE START live hidden');
await sleep(6000);
console.log('MEASURE END live hidden');
const t1 = await ntp.js(`document.querySelector('.backdrop video')?.currentTime ?? -1`);
check(t0 >= 0 && t0 === t1, `no decoding while hidden (currentTime ${t0.toFixed(2)} -> ${t1.toFixed(2)})`);
const docsTab = (await tabIds()).find((id) => id !== ntpTab);
await sidebar.bridge('tabs.activate', { id: ntpTab });
const resumed = await until(() => ntp.js(`document.visibilityState === 'visible' && document.querySelector('.backdrop video')?.paused === false`), 8000);
check(!!resumed, 'plays again once visible');
if (docsTab) await sidebar.bridge('tabs.close', { id: docsTab });

// Still: poster only, no video element.
await ntp.bridge('newtab.setConfig', { backdrop: { motion: 'off' } });
const still = await until(() => ntp.js(`!document.querySelector('.backdrop video') && !!document.querySelector('.backdrop .media img')?.complete`), 5000);
check(!!still, '"Still": the poster only (no video element)');
await sleep(500);
await shot('still');
await ntp.bridge('newtab.setConfig', { backdrop: { motion: 'normal' } });
await until(() => ntp.js(`!!document.querySelector('.backdrop video')`), 5000);

// Reduced motion (system setting): poster only.
await ntp.send('Emulation.setEmulatedMedia', { features: [{ name: 'prefers-reduced-motion', value: 'reduce' }] });
const reduced = await until(() => ntp.js(`!document.querySelector('.backdrop video') && !!document.querySelector('.backdrop .media img')`), 5000);
check(!!reduced, 'reduced motion: the poster only');
await ntp.send('Emulation.setEmulatedMedia', { features: [] });
await until(() => ntp.js(`!!document.querySelector('.backdrop video')`), 5000);

// Adjustments apply to the video: blur and dim.
await ntp.bridge('newtab.setConfig', { backdrop: { blur: 12, dim: 30 } });
await sleep(800);
const filter = await ntp.js(`getComputedStyle(document.querySelector('.backdrop .media')).filter`);
check(/blur\(12px\)/.test(filter), `blur applies to the video layer (${filter})`);
await shot('blur-dim');
await ntp.bridge('newtab.setConfig', { backdrop: { blur: 0, dim: 0 } });

// ---------------------------------------------------------------------------------------------------------
// A synced choice of a clip that is not on this device yet: fetched on its own, poster and a note meanwhile.

const grad = entry('test-gradient');
await setBg('live:test-gradient');
const note = await until(() => ntp.js(`document.querySelector('.getting')?.textContent || ''`), 8000, 50);
check(!!note && note.includes(grad.name), `downloading note shown: "${note}"`);
await shot('downloading');
const gradPlaying = await until(() =>
  ntp.js(`(() => { const v = document.querySelector('.backdrop video'); return !!v && v.currentSrc.endsWith(${JSON.stringify(grad.file)}) && !v.paused && v.currentTime > 0.1; })()`), 60000, 200);
check(!!gradPlaying, 'then plays it (no broken page meanwhile)');
check(!(await ntp.js(`!!document.querySelector('.getting')`)), 'the note goes away once ready');
const ink = await ntp.js(`[...document.querySelector('main').classList].find((c) => c.startsWith('ink-'))`);
check(ink === `ink-${grad.tone === 'light' ? 'dark' : 'light'}`, `text color follows the clip's tone (${grad.tone} clip -> ${ink})`);
await sleep(800);
await shot('light-clip');

// An unknown clip (a newer catalog on another device): the plain dark backdrop, no errors.
await setBg('live:from-the-future');
await sleep(800);
const unknown = await ntp.js(`({ video: !!document.querySelector('.backdrop video'), media: !!document.querySelector('.backdrop .media'), note: !!document.querySelector('.getting') })`);
check(!unknown.video && !unknown.note, `unknown clip: no video, no note (media layer ${unknown.media})`);

// ---------------------------------------------------------------------------------------------------------
// Customize panel: thumbnails, ring, pick when ready, remove unused

await setBg('live:test-gradient');
await ntp.bridge('newtab.liveRemove', { id: 'test-clip' });
check((await item('test-clip'))?.state === 'none', 'liveRemove: test-clip back to not downloaded');
await ntp.js(`document.querySelector('button.customize').click()`);
const panel = await until(() => ntp.js(`!!document.querySelector('dialog.panel [aria-label="Live backgrounds"]')`), 8000);
check(!!panel, 'Customize shows the Live group');
await ntp.js(`document.querySelector('[aria-label="Live backgrounds"]').scrollIntoView({ block: 'center' })`);
await sleep(600);
const panelBox = await ntp.js(`(() => { const r = document.querySelector('dialog.panel').getBoundingClientRect(); return { x: r.x, y: r.y, width: r.width, height: r.height, scale: 1 }; })()`);
await shot('customize');
const tiles = await ntp.js(`[...document.querySelectorAll('[aria-label="Live backgrounds"] button')].map((b) => ({ name: b.querySelector('.cap').textContent, size: b.querySelector('.size').textContent.trim(), pressed: b.getAttribute('aria-pressed') }))`);
console.log(`info  tiles: ${tiles.map((t) => `${t.name} [${t.size}]${t.pressed === 'true' ? ' (chosen)' : ''}`).join(', ')}`);
check(tiles.some((t) => /Failed/.test(t.size)), 'the refused clip shows "Failed · Retry"');
// Pick test-clip (not downloaded): ring, then chosen once ready.
await ntp.js(`[...document.querySelectorAll('[aria-label="Live backgrounds"] button')].find((b) => b.querySelector('.cap').textContent === ${JSON.stringify(clip.name)}).click()`);
const ring = await until(() => ntp.js(`!!document.querySelector('[aria-label="Live backgrounds"] .ring')`), 5000, 50);
check(!!ring, 'progress ring while the picked clip downloads');
await sleep(900);
await shot('customize-ring', panelBox);
const picked = await until(async () => (await ntp.bridge('newtab.getConfig', {})).search?.background === 'live:test-clip', 60000, 200);
check(!!picked, 'picked clip chosen once ready (search.background = live:test-clip)');
await sleep(1200);
const unusedLink = await ntp.js(`[...document.querySelectorAll('dialog.panel button.link')].find((b) => b.textContent.includes('Remove unused'))?.textContent.trim() || ''`);
check(/Remove unused downloads/.test(unusedLink), `offers "${unusedLink}"`);
await shot('customize-ready', panelBox);
await ntp.js(`[...document.querySelectorAll('dialog.panel button.link')].find((b) => b.textContent.includes('Remove unused')).click()`);
const removed = await until(async () => (await item('test-gradient'))?.state === 'none', 8000);
check(!!removed && (await item('test-clip'))?.state === 'ready', 'remove unused: the gradient removed, the chosen clip kept');
const syncToggle = await ntp.js(`[...document.querySelectorAll('dialog.panel label.check')].some((l) => l.textContent.includes('Sync background across devices'))`);
check(syncToggle, 'Customize has the "Sync background across devices" switch');
await ntp.js(`document.querySelector('.sync').scrollIntoView({ block: 'center' })`);
await sleep(500);
await shot('customize-sync', panelBox);
await ntp.js(`document.querySelector('dialog.panel').close()`);

await setBg('none');
sidebar.close();
ntp.close();
console.log(failures ? `done: ${failures} FAILED` : 'done: all passed');
process.exit(failures ? 1 : 0);
