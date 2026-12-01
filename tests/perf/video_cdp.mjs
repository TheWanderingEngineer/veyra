// Video playback smoothness over the test-only CDP port (TST-003), for tests/perf/measure_video.ps1.
//   node video_cdp.mjs <port> <url-substring> <seconds> [quality] [jsonOut]
// Finds the page target whose URL contains <url-substring> (a YouTube watch page or any page with a <video>), mutes
// and plays the first <video> (YouTube: through its player API, at [quality], default hd1080), waits for it to
// play, then measures for <seconds>:
//   - HTMLVideoElement.getVideoPlaybackQuality(): dropped / total frames;
//   - requestVideoFrameCallback rate and presentedFrames (frames that reached the compositor);
//   - the page's requestAnimationFrame rate and its worst gap;
//   - the same rAF rate in the sidebar (veyra://ui), if there is one;
// plus GPU feature status (SystemInfo.getInfo) and the media pipeline's properties (Media domain: decoder name,
// platform decoder or not, frame rate). Input is CDP into the page only (no desktop input). Prints one JSON object.
import { writeFileSync } from 'node:fs';

const [port, match, secondsArg, qualityArg, jsonOut, mode] = process.argv.slice(2);
const seconds = Number(secondsArg || 20);
const quality = qualityArg || 'hd1080';
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));

async function list() {
  for (let i = 0; i < 100; i++) {
    try {
      return await (await fetch(`http://127.0.0.1:${port}/json/list`)).json();
    } catch {
      await sleep(300);
    }
  }
  throw new Error('no CDP endpoint');
}

function connect(wsUrl) {
  const ws = new WebSocket(wsUrl);
  let seq = 0;
  const pending = new Map();
  const listeners = [];
  ws.onmessage = (m) => {
    const msg = JSON.parse(m.data);
    if (msg.id && pending.has(msg.id)) {
      const p = pending.get(msg.id);
      pending.delete(msg.id);
      msg.error ? p.rej(new Error(JSON.stringify(msg.error))) : p.res(msg.result);
    } else if (msg.method) {
      for (const l of listeners) l(msg);
    }
  };
  const send = (method, params = {}) =>
    new Promise((res, rej) => {
      const id = ++seq;
      pending.set(id, { res, rej });
      ws.send(JSON.stringify({ id, method, params }));
    });
  const js = async (expression) => {
    const r = await send('Runtime.evaluate', { expression, awaitPromise: true, returnByValue: true, userGesture: true });
    if (r.exceptionDetails) throw new Error(`evaluate: ${JSON.stringify(r.exceptionDetails).slice(0, 300)}`);
    return r.result.value;
  };
  const open = new Promise((res, rej) => ((ws.onopen = res), (ws.onerror = rej)));
  return { ws, send, js, open, on: (f) => listeners.push(f) };
}

// Page target (waits for it to appear).
let pageTarget = null;
for (let i = 0; i < 100 && !pageTarget; i++) {
  const l = await list();
  pageTarget = l.find((t) => t.type === 'page' && t.url.includes(match));
  if (!pageTarget) {
    // YouTube's consent interstitial (some regions): handled below on that page.
    pageTarget = l.find((t) => t.type === 'page' && t.url.includes('consent.youtube.com'));
  }
  if (!pageTarget) await sleep(300);
}
if (!pageTarget) throw new Error(`no page target matching ${match}`);
const ui = (await list()).find((t) => t.type === 'page' && t.url.startsWith('veyra://ui'));

const out = { url: pageTarget.url, seconds, quality };

// GPU status (browser-level domain).
try {
  const ver = await (await fetch(`http://127.0.0.1:${port}/json/version`)).json();
  const b = connect(ver.webSocketDebuggerUrl);
  await b.open;
  const info = await b.send('SystemInfo.getInfo');
  out.browser = ver.Browser;
  out.gpu = {
    featureStatus: info.gpu.featureStatus,
    devices: info.gpu.devices.map((d) => `${d.vendorString} ${d.deviceString} ${d.driverVersion}`),
    videoDecoding: (info.gpu.videoDecoding || []).map((v) => `${v.profile} ${v.maxResolution.width}x${v.maxResolution.height}`),
    driverBugWorkarounds: info.gpu.driverBugWorkarounds,
  };
  b.ws.close();
} catch (e) {
  out.gpuError = String(e);
}

const p = connect(pageTarget.webSocketDebuggerUrl);
await p.open;
const players = {};
p.on((msg) => {
  if (msg.method === 'Media.playerPropertiesChanged') {
    const id = msg.params.playerId;
    players[id] = players[id] || {};
    for (const prop of msg.params.properties) players[id][prop.name] = prop.value;
  } else if (msg.method === 'Media.playerErrorsRaised') {
    const id = msg.params.playerId;
    players[id] = players[id] || {};
    players[id].errors = (players[id].errors || []).concat(msg.params.errors.map((e) => `${e.errorType}:${e.code}`));
  }
});
await p.send('Media.enable');

// Consent interstitial: the privacy-preserving answer ("Reject all").
if (pageTarget.url.includes('consent.youtube.com')) {
  await p.js(`(() => { const b = [...document.querySelectorAll('button, input[type=submit]')]
      .find((e) => /reject all|alle ablehnen|tout refuser|rechazar todo/i.test(e.innerText || e.value || e.ariaLabel || ''));
      if (b) b.click(); return !!b; })()`);
  await sleep(4000);
}

// Start: muted, playing, at the asked quality (YouTube), past any ad.
const start = `(async () => {
  const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
  for (let i = 0; i < 300; i++) {
    const v = document.querySelector('video');
    const mp = document.getElementById('movie_player');
    if (v) {
      v.muted = true;
      if (mp && mp.mute) mp.mute();
      const ad = mp && mp.classList && mp.classList.contains('ad-showing');
      if (!ad && mp && mp.setPlaybackQualityRange && ${JSON.stringify(quality)} !== "auto") { try { mp.setPlaybackQualityRange(${JSON.stringify(quality)}, ${JSON.stringify(quality)}); } catch (e) {} }
      if (v.paused) { if (mp && mp.playVideo) mp.playVideo(); else v.play().catch(() => {}); }
      if (!ad && !v.paused && v.readyState >= 3 && v.currentTime > 1) return { ok: true, waited: i };
    }
    await sleep(200);
  }
  return { ok: false };
})()`;
for (let attempt = 0; attempt < 10; attempt++) {
  try {
    out.start = await p.js(start); // The page may still navigate (redirects, consent).
    if (out.start && out.start.ok) break;
  } catch (e) {
    out.start = { error: String(e).slice(0, 200) };
    await sleep(1500);
  }
}
// [mode] "fullscreen": the player's own full-screen button (a user gesture through CDP), "theater": its theater
// button.
if (mode === 'fullscreen' || mode === 'theater') {
  out.mode = await p.js(`(() => { const b = document.querySelector(${JSON.stringify(mode === 'fullscreen' ? '.ytp-fullscreen-button' : '.ytp-size-button')});
      if (!b) return 'no button'; b.click(); return 'clicked'; })()`).catch((e) => String(e).slice(0, 100));
}
// Past the start (quality switches, the page loading its comments): 10 s, muted again (YouTube restores its own
// volume state).
await sleep(10000);
if (mode === 'fullscreen') out.fullscreenElement = await p.js('!!document.fullscreenElement + " " + innerWidth + "x" + innerHeight');
// The start again (muted, playing, quality): YouTube may have reloaded the page meanwhile (e.g. "&themeRefresh=1"
// when the browser's dark theme differs from YouTube's), and the video is new then.
for (let attempt = 0; attempt < 10; attempt++) {
  try {
    out.restart = await p.js(start);
    if (out.restart && out.restart.ok) break;
  } catch (e) {
    out.restart = { error: String(e).slice(0, 200) };
    await sleep(1500);
  }
}

const measure = `(async () => {
  const v = document.querySelector('video');
  const mp = document.getElementById('movie_player');
  const ms = ${seconds * 1000};
  const q0 = v.getVideoPlaybackQuality();
  const ct0 = v.currentTime; let waits = 0; v.addEventListener("waiting", () => waits++);
  let vfc = 0, firstPresented = -1, lastPresented = -1, vfcWorst = 0, vfcLast = 0;
  const onFrame = (now, meta) => {
    if (vfc > 0) vfcWorst = Math.max(vfcWorst, now - vfcLast);
    vfcLast = now; vfc++;
    if (firstPresented < 0) firstPresented = meta.presentedFrames;
    lastPresented = meta.presentedFrames;
    if (!done) v.requestVideoFrameCallback(onFrame);
  };
  let raf = 0, rafWorst = 0, rafLast = 0, over20 = 0, done = false;
  const onRaf = (now) => {
    if (raf > 0) { const d = now - rafLast; rafWorst = Math.max(rafWorst, d); if (d > 20) over20++; }
    rafLast = now; raf++;
    if (!done) requestAnimationFrame(onRaf);
  };
  const t0 = performance.now();
  v.requestVideoFrameCallback(onFrame);
  requestAnimationFrame(onRaf);
  await new Promise((r) => setTimeout(r, ms));
  done = true;
  const el = (performance.now() - t0) / 1000;
  const q1 = v.getVideoPlaybackQuality();
  let stats = null;
  try { stats = mp && mp.getStatsForNerds ? mp.getStatsForNerds() : null; } catch (e) {}
  return {
    elapsed: +el.toFixed(2),
    videoSize: v.videoWidth + 'x' + v.videoHeight,
    playing: !v.paused, muted: v.muted, visibility: document.visibilityState,
    mediaSecondsPerSecond: +((v.currentTime - ct0) / el).toFixed(3), waitingEvents: waits, buffered: v.buffered.length ? +(v.buffered.end(v.buffered.length - 1) - v.currentTime).toFixed(1) : 0,
    quality: { dropped: q1.droppedVideoFrames - q0.droppedVideoFrames, total: q1.totalVideoFrames - q0.totalVideoFrames,
               decodedFps: +((q1.totalVideoFrames - q0.totalVideoFrames) / el).toFixed(1) },
    vfc: { perSec: +(vfc / el).toFixed(1), worstGapMs: +vfcWorst.toFixed(1),
           presentedPerSec: +((lastPresented - firstPresented) / el).toFixed(1) },
    raf: { perSec: +(raf / el).toFixed(1), worstGapMs: +rafWorst.toFixed(1), gapsOver20ms: over20 },
    ytQuality: mp && mp.getPlaybackQuality ? mp.getPlaybackQuality() : null,
    yt: stats ? { codecs: stats.codecs, optimal: stats.optimal_format, current: stats.resolution, dims: stats.dims_and_frames || stats.resolution, droppedNerd: stats.dropped_frames,
                  viewport: stats.viewport_frame_dims || stats.viewport, color: stats.color } : null,
    sheets: document.adoptedStyleSheets.length,
    sheetRules: document.adoptedStyleSheets.reduce((n, s) => n + s.cssRules.length, 0),
    dpr: devicePixelRatio, inner: innerWidth + 'x' + innerHeight,
  };
})()`;

// The sidebar's running animations half way through (no requestAnimationFrame probe there: it would itself make
// the sidebar draw a frame at every display refresh).
let uiResult = Promise.resolve(null);
if (ui) {
  const u = connect(ui.webSocketDebuggerUrl);
  await u.open;
  uiResult = u.js(`(async () => { await new Promise((r) => setTimeout(r, ${seconds * 500}));
      return { runningAnimations: document.getAnimations().filter((a) => a.playState === 'running').map((a) =>
                 (a.animationName || a.constructor.name) + ' on ' + (a.effect && a.effect.target ?
                   (a.effect.target.className && a.effect.target.className.baseVal !== undefined ? a.effect.target.className.baseVal : a.effect.target.className) : '?')).slice(0, 10) }; })()`)
    .catch((e) => ({ error: String(e) }));
}
// Other pages (background tabs): they should not be producing frames.
const others = (await list()).filter((t) => t.type === 'page' && t.id !== pageTarget.id && (!ui || t.id !== ui.id));
const otherResults = others.map(async (t) => {
  try {
    const o = connect(t.webSocketDebuggerUrl);
    await o.open;
    const r = await o.js(`(async () => { let n = 0, done = false; const f = () => { n++; if (!done) requestAnimationFrame(f); };
        requestAnimationFrame(f); await new Promise((r) => setTimeout(r, ${seconds * 1000})); done = true;
        return { visibility: document.visibilityState, rafPerSec: +(n / ${seconds}).toFixed(1) }; })()`);
    return { url: t.url.slice(0, 80), ...r };
  } catch (e) {
    return { url: t.url.slice(0, 80), error: String(e).slice(0, 200) };
  }
});
if (jsonOut) writeFileSync(`${jsonOut}.start`, String(Date.now())); // measure_video.ps1 samples CPU / GPU now.
out.page = await p.js(measure);
out.sidebar = await uiResult;
out.otherPages = await Promise.all(otherResults);
out.media = Object.values(players).map((pl) => ({
  decoder: pl.kVideoDecoderName, platformDecoder: pl.kIsPlatformVideoDecoder, framerate: pl.kFramerate,
  resolution: pl.kResolution, renderer: pl.kRendererName, roughness: pl.kVideoPlaybackRoughness,
  freezing: pl.kVideoPlaybackFreezing, errors: pl.errors,
})).filter((m) => m.decoder || m.resolution);
const text = JSON.stringify(out, null, 2);
const g = out.gpu ? out.gpu.featureStatus : {};
console.log(JSON.stringify({ browser: out.browser, gpu_compositing: g.gpu_compositing, video_decode: g.video_decode,
  start: out.start, mode: out.mode, fullscreen: out.fullscreenElement, page: out.page, sidebar: out.sidebar, otherPages: out.otherPages, media: out.media }));
if (jsonOut) writeFileSync(jsonOut, text);
process.exit(0);
