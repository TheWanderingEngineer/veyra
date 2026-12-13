// Live backgrounds end to end (NTP-003, the library NTP-006, only the clip in use on disk NTP-007): run by
// tests/newtab/livebg_e2e.ps1 through tools/design/shots.ps1 (-Script shots_livebg.mjs -Cpu), or by
// tests/newtab/livebg_e2e_mac.sh, against a test build started with the fixture catalog of
// tests/newtab/livebg_fixture.mjs (70 clips) and a loopback feed (--veyra-livebg-catalog-test, --veyra-livebg-base-test):
//   node shots_livebg.mjs <cdp port> <demo base url> <out dir> <tag> <sets: ignored> <server log> <catalog json>
// The profile folder comes from the environment (VEYRA_SHOTS_PROFILE) for the checks of the cache folder on disk.
// Checks, each printed as PASS/FAIL: nothing fetched at start; download progress events, the retry with a Range
// request after a cut connection, a file with the wrong SHA-256 refused (and not served); playback (playing, paused
// while hidden, half speed for "Slow", poster only for "Still" and for reduced motion); a synced choice of a clip that
// is not downloaded yet (fetched on its own, with the note) and the old clip deleted once it plays; the clip's tone
// for the text; the Customize row; the library (70 cards in 8 mood sections, posters fetched only for cards in view,
// search with typos, collection and Downloaded filters, hover preview fetched on demand and none with reduced motion,
// choosing downloads only that clip and deletes the one it replaced, a clip another style shows is kept, keyboard,
// the footer's storage line); favorites (NTP-010: the heart on a card that is not downloaded, the Favorites filter
// and its count, choosing from there downloads the clip, a favorite stays one after its file is deleted, F on a
// focused card). Saves screenshots (dark and light, right to left, narrow) and prints MEASURE START/END
// lines around the cost measurements (shots.ps1 -Cpu prints the CPU use of each process kind).
import { existsSync, mkdirSync, readFileSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';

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

const profile = process.env.VEYRA_SHOTS_PROFILE || '';
const cacheDir = profile ? join(profile, 'Veyra', 'backgrounds') : '';
const onDisk = (file) => (cacheDir ? existsSync(join(cacheDir, file)) : null);
const requested = (re) => serverRequests().filter((r) => re.test(r.path));

// ---------------------------------------------------------------------------------------------------------
// Catalog: nothing fetched until asked

const first = await ntp.bridge('newtab.liveList', {});
check(first.available === true && first.items?.length === catalog.length, `catalog: ${first.items?.length} clips, available ${first.available}`);
const collections = first.collections ?? [];
check(collections.length === 8 && collections[0]?.id === 'cozy-rooms', `collections: ${collections.map((c) => c.id).join(', ')}`);
const sample = first.items?.find((x) => x.id === 'cat-at-a-rainy-window');
check(!!sample && sample.collection === 'rainy-days' && sample.tags.includes('cat') && sample.seconds > 0 && sample.previewBytes > 0,
  `items carry collection, tags, seconds, preview size (${JSON.stringify(sample && { c: sample.collection, s: sample.seconds, p: sample.previewBytes })})`);
await sleep(1500);
check(serverRequests().length === 0, `nothing fetched at start (${serverRequests().length} requests)`);
await ntp.bridge('newtab.livePosters', { ids: ['test-clip', 'test-gradient', 'bad-clip'] });
const postersReady = await until(async () => {
  const l = await list();
  return ['test-clip', 'test-gradient', 'bad-clip'].every((id) => l.items.find((x) => x.id === id)?.posterState === 'ready');
});
check(!!postersReady, 'livePosters: the asked posters downloaded and verified');
check(requested(/\.webp$/).length === 3, `only those posters fetched (${requested(/\.webp$/).length} .webp requests)`);
const unknownDl = await ntp.bridge('newtab.liveDownload', { id: 'not-in-catalog' });
check(typeof unknownDl === 'string' && unknownDl.startsWith('404'), `unknown clip refused (${unknownDl})`);

// Cost: no background first (the reference).
await setBg('none');
await sleep(1500);
console.log('MEASURE START none');
await sleep(6000);
console.log('MEASURE END none');

// ---------------------------------------------------------------------------------------------------------
// Download with progress, a cut connection and the resume

const clip = entry('test-clip');
await ntp.bridge('newtab.liveDownload', { id: 'test-clip' });
const ready = await until(async () => (await item('test-clip'))?.state === 'ready', 60000, 200);
check(!!ready, 'test-clip downloaded, verified and ready');
// Shown at once (as the page does when a picked clip is ready): this style uses it from now on.
await setBg('live:test-clip', { backdrop: { motion: 'normal', dim: 0, blur: 0, brightness: 100, text: 'auto' } });
const events = (await ntp.js('window.__live')).filter((x) => x.id === 'test-clip');
const partial = events.filter((x) => x.state === 'downloading' && x.received > 0 && x.received < clip.bytes);
check(partial.length >= 2, `progress events while downloading: ${partial.length} (${partial.map((x) => Math.round((100 * x.received) / clip.bytes) + '%').join(' ')})`);
check(events.at(-1)?.state === 'ready' && events.at(-1)?.video === `veyra://livebg/${clip.file}`, 'the last event says ready, with the video URL');
const reqs = serverRequests().filter((r) => r.path === `/backgrounds/${clip.file}`);
check(reqs.length >= 2 && reqs[0].cut && /^bytes=\d+-$/.test(reqs[1].range ?? '') && reqs[1].status === 206,
  `cut connection retried with a Range request (${reqs.map((r) => `${r.status}${r.range ? ' ' + r.range : ''}${r.cut ? ' cut' : ''}`).join(', ')})`);
check(serverRequests().every((r) => !r.cookie && !r.authorization), 'no cookies or credentials sent to the feed');
if (cacheDir) check(onDisk(clip.file) === true, `the video is in the cache folder (${cacheDir})`);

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
// A synced choice of a clip that is not on this device yet: fetched on its own, poster and a note meanwhile; the
// clip it replaced is deleted once it is ready (no style uses it any more).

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
const cleaned = await until(async () => (await item('test-clip'))?.state === 'none', 15000, 250);
check(!!cleaned, 'the replaced clip (test-clip) is deleted once the new one is shown');
if (cacheDir) {
  await sleep(500);
  check(onDisk(clip.file) === false && onDisk(grad.file) === true, `on disk: ${clip.file} ${onDisk(clip.file) ? 'still there' : 'gone'}, ${grad.file} ${onDisk(grad.file) ? 'kept' : 'missing'}`);
  check(onDisk(clip.poster) === true, 'its poster stays (small; the library shows it)');
}

// An unknown clip (a newer catalog on another device): the plain dark backdrop, no errors.
await setBg('live:from-the-future');
await sleep(800);
const unknown = await ntp.js(`({ video: !!document.querySelector('.backdrop video'), media: !!document.querySelector('.backdrop .media'), note: !!document.querySelector('.getting') })`);
check(!unknown.video && !unknown.note, `unknown clip: no video, no note (media layer ${unknown.media})`);

// ---------------------------------------------------------------------------------------------------------
// Customize: the compact row

await setBg('live:test-gradient');
await sleep(500);
await ntp.js(`document.querySelector('button.customize').click()`);
const row = await until(() => ntp.js(`(() => { const r = document.querySelector('dialog.panel .live'); return r ? r.textContent.replace(/\\s+/g, ' ').trim() : ''; })()`), 8000);
check(!!row && row.includes(grad.name) && row.includes('Open library'), `Customize shows the current clip and "Open library" ("${row}")`);
check(!(await ntp.js(`!!document.querySelector('dialog.panel [aria-label="Live backgrounds"]')`)), 'the long inline list is gone');
await ntp.js(`document.querySelector('dialog.panel .live').scrollIntoView({ block: 'center' })`);
await sleep(500);
const panelBox = await ntp.js(`(() => { const r = document.querySelector('dialog.panel').getBoundingClientRect(); return { x: r.x, y: r.y, width: r.width, height: r.height, scale: 1 }; })()`);
await shot('customize-row', panelBox);

// ---------------------------------------------------------------------------------------------------------
// The library

const lib = (expr) => ntp.js(`(() => { const d = document.querySelector('dialog.library[open]'); if (!d) return null; return ${expr}; })()`);
const cardIds = () => lib(`[...d.querySelectorAll('button.tile')].map((b) => b.dataset.id)`);
// The machine's real pointer may rest over the test window: its hovers would fetch previews of their own. The page
// ignores real input until the keyboard checks (the hovers below are dispatched to the cards directly).
await ntp.send('Input.setIgnoreInputEvents', { ignore: true });
const webpBefore = requested(/\.webp$/).length;
await ntp.js(`document.querySelector('dialog.panel .live button.open').click()`);
const opened = await until(async () => (await cardIds())?.length === catalog.length, 8000);
check(!!opened, `the library opens with every clip (${(await cardIds())?.length} cards)`);
const heads = await lib(`[...d.querySelectorAll('.sec-head h3')].map((h) => h.textContent)`);
check(heads?.length === 8 && heads[0] === 'Cozy rooms', `sections by mood: ${heads?.join(', ')}`);
await sleep(2000);
const lazy = requested(/\.webp$/).length - webpBefore;
check(lazy > 3 && lazy < catalog.length - 10, `posters fetched only for cards in view: ${lazy} of ${catalog.length}`);
const firstPosters = await lib(`[...d.querySelectorAll('button.tile')].slice(0, 4).every((b) => b.querySelector('img')?.complete && b.querySelector('img').naturalWidth > 0)`);
check(!!firstPosters, 'the first cards show their posters');
check(requested(/-p1\.webm$/).length === 0, 'no hover preview fetched without hovering');
await shot('library-dark');
// Scrolling loads the rest (smooth enough to measure: frames while scrolling).
const scrollFrames = await lib(`new Promise((res) => { const s = d.querySelector('.scroller'); let frames = 0, last = performance.now(), worst = 0;
  const end = performance.now() + 1500; let long = 0; const step = () => { const now = performance.now(); const dt = now - last; worst = Math.max(worst, dt); if (dt > 34) long++; last = now; frames++;
  s.scrollTop += 40; if (now < end) requestAnimationFrame(step); else res({ frames, worst: Math.round(worst), long }); }; requestAnimationFrame(step); })`);
console.log(`info  scrolling the grid: ${scrollFrames?.frames} frames in 1.5 s, ${scrollFrames?.long} longer than 34 ms, longest ${scrollFrames?.worst} ms`);
await lib(`d.querySelector('.scroller').scrollTop = 1e6`);
const lastPoster = await until(() => lib(`(() => { const b = [...d.querySelectorAll('button.tile')].at(-1); return !!b.querySelector('img')?.complete; })()`), 15000, 200);
check(!!lastPoster, `scrolled to the end: the last cards' posters load (${requested(/\.webp$/).length - webpBefore} posters so far)`);
await lib(`d.querySelector('.scroller').scrollTop = 0`);

// Search: names, tags, collections; typos.
const search = async (text) => {
  await lib(`(() => { const i = d.querySelector('.search input'); i.value = ${JSON.stringify(text)}; i.dispatchEvent(new Event('input', { bubbles: true })); return 1; })()`);
  await sleep(250);
  return cardIds();
};
let ids = await search('rain cat');
check(ids?.[0] === 'cat-at-a-rainy-window' && ids.length <= 3, `"rain cat": ${ids?.join(', ')}`);
ids = await search('fireplcae');
check(['cat-by-the-fireplace', 'stone-lodge-fireplace', 'rainy-porch-fireplace'].every((x) => ids?.includes(x)), `typo "fireplcae": ${ids?.join(', ')}`);
ids = await search('nier');
check(ids?.length === 1 && ids[0] === '2b-in-winter-snow', `a franchise word from the tags ("nier"): ${ids?.join(', ')}`);
ids = await search('pixel');
check(ids?.length === 8, `a collection name ("pixel"): ${ids?.length} clips`);
await search('snow');
const counts = await lib(`Object.fromEntries([...d.querySelectorAll('.chip')].map((c) => [c.querySelector('.chip-name').textContent, Number(c.querySelector('.count').textContent)]))`);
check(counts?.All > 0 && counts['Snow and winter'] >= 8 && counts['Rainy days'] === 0, `counts follow the search ("snow": ${JSON.stringify(counts)})`);
await shot('library-search');
ids = await search('zzzz');
const empty = await lib(`d.querySelector('.empty')?.textContent.trim() || ''`);
check(ids?.length === 0 && empty.includes('Nothing matches'), `no match: "${empty}"`);
await search('');

// Filters.
const chip = (name) => lib(`[...d.querySelectorAll('.chip')].find((c) => c.querySelector('.chip-name').textContent === ${JSON.stringify(name)}).click()`);
await chip('Pixel art');
await sleep(200);
ids = await cardIds();
check(ids?.length === 8 && ids.every((x) => entry(x).collection === 'pixel-art'), `"Pixel art": ${ids?.length} clips`);
await chip('Downloaded');
await sleep(200);
ids = await cardIds();
check(ids?.length === 1 && ids[0] === 'test-gradient', `"Downloaded": ${ids?.join(', ')}`);
await shot('library-downloaded');
await chip('All');
await sleep(300);

// Hover preview: fetched on demand, plays muted in the card; none with reduced motion.
const hover = (id, on = true) =>
  lib(`(() => { const b = d.querySelector('button.tile[data-id=${JSON.stringify(id)}]'); b.scrollIntoView({ block: 'center' });
    b.dispatchEvent(new PointerEvent(${on ? "'pointerenter'" : "'pointerleave'"}, { bubbles: false })); return 1; })()`);
const target = 'cat-at-a-rainy-window';
await hover(target);
const previewing = await until(() => lib(`(() => { const v = d.querySelector('button.tile[data-id="${target}"] video'); return !!v && !v.paused && v.currentTime > 0.1 && v.muted; })()`), 15000, 100);
check(!!previewing, 'hover: the preview loop plays muted in the card');
const previewReqs = requested(/-p1\.webm$/);
check(previewReqs.length === 1 && previewReqs[0].path.endsWith(entry(target).preview), `only that preview fetched (${previewReqs.map((r) => r.path).join(', ')})`);
await sleep(600);
const cardBox = await lib(`(() => { const r = d.querySelector('button.tile[data-id="${target}"]').getBoundingClientRect(); return { x: r.x - 12, y: r.y - 12, width: r.width + 24, height: r.height + 24, scale: 1 }; })()`);
await shot('library-preview', cardBox);
await hover(target, false);
check(!!(await until(() => lib(`!d.querySelector('button.tile[data-id="${target}"] video')`), 3000)), 'leaving the card stops the preview (no video element)');
await ntp.send('Emulation.setEmulatedMedia', { features: [{ name: 'prefers-reduced-motion', value: 'reduce' }] });
// Only requests made from now on count.
const other = 'pixel-night-city';
const rmBefore = requested(/pixel-night-city-p1\.webm$/).length;
await hover(other);
await sleep(1200);
const rmVideo = await lib(`!!d.querySelector('button.tile[data-id="${other}"] video')`);
const rmFetched = requested(/pixel-night-city-p1\.webm$/).length - rmBefore;
const rmMedia = await ntp.js(`matchMedia('(prefers-reduced-motion: reduce)').matches`);
check(!rmVideo && rmFetched === 0, `reduced motion: no preview (video element ${rmVideo}, preview requests ${rmFetched}, media query ${rmMedia})`);
await hover(other, false);
await ntp.send('Emulation.setEmulatedMedia', { features: [] });

// Choosing: only that clip is downloaded, applied once ready, and the one it replaced is deleted.
const videosBefore = requested(/-v1\.webm$/).map((r) => r.path);
const pick = 'neon-alley';
await lib(`(() => { const b = d.querySelector('button.tile[data-id="${pick}"]'); b.scrollIntoView({ block: 'center' }); b.click(); return 1; })()`);
const ring = await until(() => lib(`!!d.querySelector('button.tile[data-id="${pick}"] .ring')`), 5000, 50);
check(!!ring, 'a progress ring on the card while it downloads');
const pickBox = await lib(`(() => { const r = d.querySelector('button.tile[data-id="${pick}"]').getBoundingClientRect(); return { x: r.x - 12, y: r.y - 12, width: r.width + 24, height: r.height + 24, scale: 1 }; })()`);
await shot('library-ring', pickBox);
const applied = await until(async () => (await ntp.bridge('newtab.getConfig', {})).search?.background === `live:${pick}`, 60000, 200);
check(!!applied, `chosen once ready (search.background = live:${pick})`);
const newVideos = requested(/-v1\.webm$/).map((r) => r.path).filter((p) => !videosBefore.includes(p));
check(newVideos.length >= 1 && newVideos.every((p) => p.endsWith(entry(pick).file)), `only that video downloaded (${[...new Set(newVideos)].join(', ')})`);
const gone = await until(async () => (await item('test-gradient'))?.state === 'none', 15000, 250);
check(!!gone, 'the clip it replaced (test-gradient) is deleted');
if (cacheDir) {
  await sleep(500);
  check(onDisk(entry(pick).file) === true && onDisk(grad.file) === false, `on disk: ${entry(pick).file} kept, ${grad.file} ${onDisk(grad.file) ? 'still there' : 'gone'}`);
}
const inUse = await lib(`d.querySelector('button.tile[data-id="${pick}"]').getAttribute('aria-pressed') === 'true' && !!d.querySelector('button.tile[data-id="${pick}"] .in-use')`);
check(!!inUse, 'the chosen card is marked "In use"');
await sleep(400);
const foot = await lib(`d.querySelector('.foot .device').textContent.replace(/\\s+/g, ' ').trim()`);
check(/^On this device: 1 clip, [\d.]+ (KB|MB)$/.test(foot ?? ''), `footer: "${foot}"`);

// A clip another style shows is kept: the clock style shows koi-pond; choosing moonlit-lake for this style keeps it.
await ntp.bridge('newtab.liveDownload', { id: 'koi-pond' });
await until(async () => (await item('koi-pond'))?.state === 'ready', 30000, 200);
await ntp.bridge('newtab.setConfig', { clock: { background: 'live:koi-pond' } });
await lib(`d.querySelector('button.tile[data-id="moonlit-lake"]').click()`);
await until(async () => (await ntp.bridge('newtab.getConfig', {})).search?.background === 'live:moonlit-lake', 30000, 200);
const neonGone = await until(async () => (await item(pick))?.state === 'none', 15000, 250);
const kept = (await item('koi-pond'))?.state === 'ready';
check(!!neonGone && kept, `another style's clip is kept (koi-pond ${kept ? 'kept' : 'deleted'}), the replaced one deleted (${pick} ${neonGone ? 'deleted' : 'kept'})`);
await ntp.bridge('newtab.setConfig', { clock: { background: 'none' } });

// Favorites (NTP-010): the heart on a card that is not downloaded; the Favorites filter lists it with its count, and
// choosing it there downloads it.
const fav = 'cat-by-the-fireplace';
const chipCount = (name) => lib(`Number([...d.querySelectorAll('.chip')].find((c) => c.querySelector('.chip-name').textContent === ${JSON.stringify(name)})?.querySelector('.count').textContent ?? -1)`);
const heart = (id) => `d.querySelector('button.tile[data-id="${id}"]')?.parentElement.querySelector('.heart')`;
const favorites = async () => (await list()).favorites ?? [];
check((await favorites()).length === 0 && (await chipCount('Favorites')) === 0, 'favorites: none at first, the Favorites filter counts 0');
check((await item(fav))?.state === 'none', `${fav} is not downloaded`);
await lib(`(() => { ${heart(fav)}.scrollIntoView({ block: 'center' }); ${heart(fav)}.click(); return 1; })()`);
const favored = await until(async () => (await favorites()).includes(fav), 5000, 100);
const pressed = await lib(`${heart(fav)}.getAttribute('aria-pressed')`);
check(!!favored && pressed === 'true', `the heart makes it a favorite (liveList favorites ${JSON.stringify(await favorites())}, aria-pressed ${pressed})`);
check(!!(await until(async () => (await chipCount('Favorites')) === 1, 3000)), `the Favorites filter counts it (${await chipCount('Favorites')})`);
const favBox = await lib(`(() => { const r = d.querySelector('button.tile[data-id="${fav}"]').parentElement.getBoundingClientRect(); return { x: r.x - 12, y: r.y - 12, width: r.width + 24, height: r.height + 24, scale: 1 }; })()`);
await shot('library-heart', favBox);
await chip('Favorites');
await sleep(300);
ids = await cardIds();
check(ids?.length === 1 && ids[0] === fav, `"Favorites": ${ids?.join(', ')}`);
await shot('library-favorites');
await lib(`d.querySelector('button.tile[data-id="${fav}"]').click()`);
const favApplied = await until(async () => (await ntp.bridge('newtab.getConfig', {})).search?.background === `live:${fav}`, 60000, 200);
check(!!favApplied && (await item(fav))?.state === 'ready', `choosing it from Favorites downloads and applies it (${(await item(fav))?.state})`);
// A favorite is a mark, not a file: removed from the device, it stays a favorite and is listed to download again.
await ntp.bridge('newtab.setConfig', { search: { background: 'none' } });
await ntp.bridge('newtab.liveRemove', { id: fav });
const removed = await until(async () => (await item(fav))?.state === 'none', 10000, 200);
await sleep(300);
ids = await cardIds();
check(!!removed && (await favorites()).includes(fav) && ids?.length === 1 && ids[0] === fav,
  `a favorite stays one when its file is deleted (${fav}: ${(await item(fav))?.state}, listed: ${ids?.join(', ')})`);
await chip('All');
await sleep(300);

await ntp.send('Input.setIgnoreInputEvents', { ignore: false });
// Keyboard: arrows move between cards, "/" goes to the search, Escape closes.
const key = async (k, code = k, text = '') => {
  for (const type of ['keyDown', 'keyUp']) {
    await ntp.send('Input.dispatchKeyEvent', { type: type === 'keyDown' && text ? 'keyDown' : type, key: k, code, windowsVirtualKeyCode: { ArrowRight: 39, ArrowDown: 40, ArrowLeft: 37, ArrowUp: 38, Escape: 27, '/': 191 }[k] ?? 0, text: type === 'keyDown' ? text : undefined });
  }
  await sleep(250);
};
const active = () => lib(`document.activeElement?.dataset?.id || document.activeElement?.tagName`);
await lib(`d.querySelector('.scroller').scrollTop = 0`);
await lib(`d.querySelector('button.tile').focus()`);
const k0 = await active();
await key('ArrowRight');
const k1 = await active();
await key('ArrowDown');
const k2 = await active();
const cols = await lib(`(() => { const b = [...d.querySelectorAll('button.tile')]; const top = b[0].getBoundingClientRect().top; return b.filter((x) => Math.abs(x.getBoundingClientRect().top - top) < 2).length; })()`);
const all = await cardIds();
check(k1 === all[1] && k2 === all[1 + cols], `arrows: ${k0} -> ${k1} -> ${k2} (${cols} columns)`);
// F on a focused card: a favorite, F again: not.
const fKey = async () => {
  await ntp.send('Input.dispatchKeyEvent', { type: 'keyDown', key: 'f', code: 'KeyF', windowsVirtualKeyCode: 70, text: 'f' });
  await ntp.send('Input.dispatchKeyEvent', { type: 'keyUp', key: 'f', code: 'KeyF', windowsVirtualKeyCode: 70 });
  await sleep(400);
};
await fKey();
const fOn = (await favorites()).includes(k2);
await fKey();
const fOff = !(await favorites()).includes(k2);
check(fOn && fOff && (await active()) === k2, `F on a focused card toggles the favorite (${k2}: on ${fOn}, off ${fOff})`);
await key('/', 'Slash', '/');
check((await active()) === 'INPUT', '"/" focuses the search');
await key('Escape');
check(!(await ntp.js(`!!document.querySelector('dialog.library[open]')`)) && (await ntp.js(`!!document.querySelector('dialog.panel[open]')`)),
  'Escape closes the library (Customize under it stays open)');

// Screenshots: light theme, right to left, a narrow window.
const reopen = async () => {
  await ntp.js(`document.querySelector('dialog.panel .live button.open').click()`);
  await until(async () => (await cardIds())?.length === catalog.length, 8000);
  await sleep(1200);
};
await sidebar.bridge('settings.set', { key: 'appearance.theme', value: 'light' });
await reopen();
await shot('library-light');
await search('coffee');
await shot('library-light-search');
await search('');
await ntp.js(`document.documentElement.dir = 'rtl'`);
await sleep(600);
await shot('library-rtl');
await ntp.js(`document.documentElement.dir = ''`);
await ntp.send('Emulation.setDeviceMetricsOverride', { width: 720, height: 800, deviceScaleFactor: 1, mobile: false });
await sleep(900);
await shot('library-narrow');
await ntp.send('Emulation.clearDeviceMetricsOverride', {});
await sidebar.bridge('settings.set', { key: 'appearance.theme', value: 'dark' });
// Removing the last favorite: the filter's empty state.
await chip('Favorites');
await sleep(300);
await lib(`${heart(fav)}.click()`);
const emptied = await until(async () => (await favorites()).length === 0, 5000, 100);
await sleep(300);
const favEmpty = await lib(`d.querySelector('.empty')?.textContent.trim() || ''`);
check(!!emptied && favEmpty.startsWith('No favorites yet'), `unfavorited: the list is empty ("${favEmpty}")`);
await shot('library-favorites-empty');
await chip('All');
await lib(`d.close()`);
await ntp.js(`document.querySelector('dialog.panel')?.close()`);

await setBg('none');
sidebar.close();
ntp.close();
console.log(failures ? `done: ${failures} FAILED` : 'done: all passed');
process.exit(failures ? 1 : 0);
