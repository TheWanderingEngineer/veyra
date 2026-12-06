// Live smoke check of Shields on real sites (manual; needs the internet): tests/shields/live_smoke.ps1.
//   node live_smoke_cdp.mjs <cdpPort> <shotsDir> <off|standard> <videos>
// For the given level: loads a heavy-ad news site and a recipe site and counts requests to well-known ad and
// tracker hosts, ad slots still visible and the tab's blocked counter; then plays <videos> YouTube videos (no
// sign-in, muted autoplay) and records whether the player showed an ad (#movie_player.ad-showing, ad overlay or
// ad module) during the first 20 s of each. Prints one JSON line per page ("RESULT {...}"), screenshots to
// <shotsDir>. Input is CDP only (no desktop input).
import { mkdirSync, writeFileSync } from 'node:fs';

const [cdpPort, shotsDir, level, videosArg] = process.argv.slice(2);
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const AD_HOSTS = /(^|\.)(doubleclick\.net|googlesyndication\.com|googleadservices\.com|adservice\.google\.|amazon-adsystem\.com|adnxs\.com|criteo\.(com|net)|taboola\.com|outbrain\.com|rubiconproject\.com|pubmatic\.com|openx\.net|casalemedia\.com|scorecardresearch\.com|moatads\.com|adsafeprotected\.com|google-analytics\.com|googletagmanager\.com|facebook\.net|quantserve\.com|teads\.tv|3lift\.com|sharethrough\.com|indexww\.com|smartadserver\.com|yieldmo\.com|chartbeat\.(com|net)|hotjar\.com|media\.net|33across\.com|adsrvr\.org|bidswitch\.net|gumgum\.com|lijit\.com|sovrn\.com|id5-sync\.com|liadm\.com|rlcdn\.com|krxd\.net|bluekai\.com|demdex\.net|everesttech\.net)$/;

async function list() {
  return (await fetch(`http://127.0.0.1:${cdpPort}/json/list`)).json();
}
async function findTarget(pred, ms = 30000) {
  for (let w = 0; w < ms; w += 250) {
    try {
      const t = (await list()).find(pred);
      if (t) return t;
    } catch {}
    await sleep(250);
  }
  throw new Error('target not found');
}
async function connect(target) {
  const ws = new WebSocket(target.webSocketDebuggerUrl);
  await new Promise((res, rej) => ((ws.onopen = res), (ws.onerror = rej)));
  let seq = 0;
  const pending = new Map();
  const listeners = new Set();
  ws.onmessage = (m) => {
    const msg = JSON.parse(m.data);
    if (msg.id && pending.has(msg.id)) {
      const p = pending.get(msg.id);
      pending.delete(msg.id);
      msg.error ? p.rej(new Error(JSON.stringify(msg.error))) : p.res(msg.result);
    } else if (msg.method) for (const l of listeners) l(msg);
  };
  const send = (method, params = {}) =>
    new Promise((res, rej) => {
      const id = ++seq;
      pending.set(id, { res, rej });
      ws.send(JSON.stringify({ id, method, params }));
    });
  const js = async (expression) => {
    const r = await send('Runtime.evaluate', { expression, awaitPromise: true, returnByValue: true });
    return r.exceptionDetails ? undefined : r.result.value;
  };
  const q = (cmd, args = {}) =>
    js(`new Promise((res, rej) => window.cefQuery({ request: ${JSON.stringify(JSON.stringify({ v: 1, cmd, args }))},
      onSuccess: (r) => res(r ? JSON.parse(r) : null), onFailure: (c, m) => rej(new Error(c + ' ' + m)) }))`);
  return { send, js, q, listeners, close: () => ws.close() };
}
const shot = async (c, name) => {
  mkdirSync(shotsDir, { recursive: true });
  try {
    const r = await c.send('Page.captureScreenshot', { format: 'jpeg', quality: 70 });
    writeFileSync(`${shotsDir}/${name}.jpg`, Buffer.from(r.data, 'base64'));
  } catch {}
};

const side = await connect(await findTarget((t) => t.url.startsWith('veyra://ui/')));
for (let i = 0; i < 120 && !(await side.js('typeof window.cefQuery === "function"')); i++) await sleep(250);
for (let i = 0; i < 240; i++) {
  try {
    if ((await side.q('shields.getSettings')).lists.length) break;
  } catch {}
  await sleep(500);
}
await side.q('shields.setSettings', { level });
await sleep(1500); // the engines (first start: compile)

const tab = await connect(await findTarget((t) => t.type === 'page' && !t.url.startsWith('veyra://ui/')));
await tab.send('Network.enable');
await tab.send('Page.enable');
let requests = [];
tab.listeners.add((m) => {
  if (m.method === 'Network.requestWillBeSent') requests.push(m.params.request.url);
});
const hostOf = (u) => {
  try {
    return new URL(u).hostname;
  } catch {
    return '';
  }
};

async function load(url, waitMs) {
  requests = [];
  await tab.send('Page.navigate', { url });
  await sleep(waitMs);
}

// ---------------------------------------------------------------- news and recipe pages
const PAGES = [
  ['news', 'https://www.dailymail.co.uk/news/index.html'],
  ['recipe', 'https://www.allrecipes.com/recipe/10813/best-chocolate-chip-cookies/'],
];
for (const [name, url] of PAGES) {
  await load(url, 15000);
  await tab.js('window.scrollTo(0, document.body.scrollHeight / 3)');
  await sleep(3000);
  const adRequests = requests.filter((u) => AD_HOSTS.test(hostOf(u)));
  const slots = await tab.js(`(() => {
    const sel = 'iframe[id^="google_ads"], ins.adsbygoogle, [id^="div-gpt-ad"], [class*="ad-slot"], [class*="adslot"], [data-ad-slot], [id*="taboola"], .OUTBRAIN';
    return [...document.querySelectorAll(sel)].filter((e) => { const r = e.getBoundingClientRect(); const s = getComputedStyle(e);
      return r.width > 20 && r.height > 20 && s.display !== 'none' && s.visibility !== 'hidden'; }).length; })()`);
  const t = await side.q('shields.get').catch(() => ({}));
  console.log(`RESULT ${JSON.stringify({ level, page: name, url, requests: requests.length, adRequests: adRequests.length, visibleAdSlots: slots, blocked: t.blocked })}`);
  await tab.js('window.scrollTo(0, 0)');
  await shot(tab, `${level}-${name}`);
}

// ---------------------------------------------------------------- YouTube
const videos = Number(videosArg || 10);
const ids = [];
await load('https://www.youtube.com/', 8000);
// Video ids from the home page (no sign-in); fall back to a fixed set of popular music videos.
const found = (await tab.js(`[...new Set([...document.querySelectorAll('a[href^="/watch?v="]')].map((a) => new URL(a.href).searchParams.get('v')))].slice(0, 30)`)) || [];
for (const id of [...found, 'kJQP7kiw5Fk', 'JGwWNGJdvx8', 'RgKAFK5djSk', 'OPf0YbXqDm0', 'fRh_vgS2dFE', '09R8_2nJtjg', 'hT_nvWreIhg', 'CevxZvSJLk8', 'pRpeEdMmmQ0', 'YQHsXMglC9A', 'kffacxfA7G4', '60ItHLz5WEA']) {
  if (id && !ids.includes(id)) ids.push(id);
}
let withAds = 0;
for (let i = 0; i < Math.min(videos, ids.length); i++) {
  const url = `https://www.youtube.com/watch?v=${ids[i]}`;
  await load(url, 2000);
  let ad = false;
  let played = false;
  for (let s = 0; s < 20; s++) {
    const st = await tab.js(`(() => { const p = document.getElementById('movie_player'); const v = document.querySelector('video');
      if (v && v.paused) { v.muted = true; v.play().catch(() => {}); }
      return { ad: !!(p && (p.classList.contains('ad-showing') || p.classList.contains('ad-interrupting'))) ||
                   !!document.querySelector('.ytp-ad-player-overlay, .ytp-ad-module .ytp-ad-text, .ytp-ad-preview-container'),
               t: v ? v.currentTime : 0 }; })()`);
    if (st?.ad) ad = true;
    if (st && st.t > 1) played = true;
    if (ad && s >= 3) break;
    await sleep(1000);
  }
  if (ad) withAds++;
  const adRequests = requests.filter((u) => /doubleclick\.net|googleads|\/pagead\/|\/api\/stats\/ads|\/ptracking/.test(u)).length;
  console.log(`RESULT ${JSON.stringify({ level, page: 'youtube', n: i + 1, id: ids[i], adShown: ad, played, adRequests })}`);
  if (i < 2 || ad) await shot(tab, `${level}-youtube-${i + 1}`);
}
console.log(`RESULT ${JSON.stringify({ level, page: 'youtube-summary', videos: Math.min(videos, ids.length), withAds })}`);
tab.close();
side.close();
process.exit(0);
