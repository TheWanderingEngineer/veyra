// Crash sweep over heavy live sites (REL-012), for tests/stability/sweep_e2e.ps1 (Windows) and sweep_e2e_mac.sh:
//   node sweep_cdp.mjs <port> <win|mac> <sweep|restore> <stateFile>
// Drives a test build over its test-only CDP port with bridge commands and DevTools Input events into the sidebar
// (never OS input). Fresh profile, Shields on; no account is signed in to anything.
//   sweep    opens about 25 heavy sites one after another, then: fast tab switching (in order, then at random),
//            hover cards over every row, sleep and wake (MEM-001), close and reopen closed tabs, and at every step
//            checks that the browser process answers and no tab shows the crashed page ("Page crashed", the "Aw
//            snap" of Veyra); the tabs are written to <stateFile>, then app.quit
//   restore  the session brings every tab back (same count, same pages); a few are woken; nothing crashed; quit
// Live sites change: a site that does not load is reported as INFO, never as a failure. A failure is the browser
// process dying (no CDP answer), a tab crashing, or tabs lost across the restart.
// Prints "PASS|FAIL <what>" and "INFO <what>"; exits 1 on any failure.
import { readFileSync, writeFileSync } from 'node:fs';
import { alive, reporter, sidebars, sleep, untilFn } from './cdp_lib.mjs';

const [port, platform, phase, stateFile] = process.argv.slice(2);
const r = reporter();
const SITES = [
  'https://www.reddit.com/',
  'https://www.reddit.com/r/pics/',
  'https://www.youtube.com/',
  'https://music.youtube.com/',
  'https://x.com/',
  'https://github.com/',
  'https://docs.google.com/document/u/0/',
  'https://mail.google.com/',
  'https://www.amazon.com/',
  'https://www.netflix.com/',
  'https://www.twitch.tv/',
  'https://en.wikipedia.org/wiki/Main_Page',
  'https://www.imdb.com/',
  'https://www.nytimes.com/',
  'https://discord.com/login',
  'https://www.figma.com/',
  'https://www.notion.so/',
  'https://open.spotify.com/',
  'https://www.google.com/maps',
  'https://outlook.live.com/mail/',
  'https://stackoverflow.com/questions',
  'https://www.bbc.com/news',
  'https://www.instagram.com/',
  'https://www.linkedin.com/',
  'https://www.apple.com/',
];

let [sb] = await sidebars(port, 1, 30000);
if (!sb) {
  r.check(false, `${phase}: a window with its sidebar is up`);
  process.exit(1);
}
const state = async () => (await sb.call('window.stateTest'))?.state ?? { tabs: [] };
const CRASHED = /^Page crashed/;
const crashedTabs = async () => (await state()).tabs.filter((t) => CRASHED.test(t.title ?? '') || /veyra:\/\/error\/\?kind=crash/.test(t.url));
let step = 0;
/** After every step: the browser process answers and no tab crashed. */
async function healthy(what) {
  step++;
  const up = await alive(port);
  if (!up) {
    r.check(false, `${what}: the browser process answers`);
    process.exit(1);
  }
  // The sidebar may have been reloaded (its renderer died: logged and reloaded by the browser): reconnect.
  try {
    await sb.js('1');
  } catch {
    r.info(`${what}: the sidebar connection dropped; reconnecting`);
    [sb] = await sidebars(port, 1, 15000);
  }
  const bad = await crashedTabs();
  r.check(bad.length === 0, `${what}: no tab crashed`, bad.map((t) => t.url).join(' '));
}
const mouse = (type, x, y) => sb.send('Input.dispatchMouseEvent', { type, x, y, button: 'none' });
const rowBoxes = () =>
  sb.js(`[...document.querySelectorAll('.tabs .tab[data-key^="t"]')].map((e) => { const b = e.getBoundingClientRect();
    return { id: Number(e.dataset.key.slice(1)), x: b.left + b.width / 2, y: b.top + b.height / 2, h: b.height }; })`);

if (phase === 'sweep') {
  const t0 = Date.now();
  // ---- Open every site (each in front while it loads, as the user would).
  for (const url of SITES) {
    await sb.call('tabs.new', { url });
    await sleep(2500);
    await healthy(`open ${url}`);
  }
  await sleep(6000);
  const s1 = await state();
  const host = (u) => {
    try {
      return new URL(u).host;
    } catch {
      return u;
    }
  };
  for (const url of SITES) {
    const t = s1.tabs.find((x) => host(x.url).endsWith(host(url).replace(/^www\./, '')) || x.url === url);
    if (!t || /^veyra:\/\/error/.test(t.url)) r.info(`not on its own host (a sign-in redirect, or it did not load; live site): ${url}${t ? ` -> ${t.url}` : ""}`);
  }
  r.check(s1.tabs.length >= SITES.length, `every site has a tab (${s1.tabs.length} tabs)`);

  // ---- Fast switching: in order (three rounds), then 80 at random.
  const ids = s1.tabs.map((t) => t.id);
  for (let round = 0; round < 3; round++) {
    for (const id of ids) {
      await sb.call('tabs.activate', { id });
      await sleep(round === 2 ? 40 : 120);
    }
  }
  await healthy('fast switching in order');
  for (let i = 0; i < 80; i++) {
    await sb.call('tabs.activate', { id: ids[Math.floor(Math.random() * ids.length)] });
    await sleep(80);
  }
  await sleep(2000);
  await healthy('fast switching at random');

  // ---- Hover cards: the pointer rests on every row (the card and its thumbnail), then sweeps fast over them.
  const boxes = await rowBoxes();
  for (const b of boxes) {
    await mouse('mouseMoved', b.x, b.y);
    await sleep(650);
  }
  for (let k = 0; k < 3; k++) for (const b of boxes) await mouse('mouseMoved', b.x, b.y + (k - 1) * (b.h / 3));
  await mouse('mouseMoved', 2, 2);
  for (const id of ids.slice(0, 10)) await sb.call('tabs.preview', { id });
  await sleep(1000);
  await healthy('hover cards');

  // ---- Sleep and wake: 12 tabs to sleep at once, then woken one by one (quickly), then sleepOthers.
  const active = (await state()).activeId;
  const sleepers = ids.filter((id) => id !== active).slice(0, 12);
  for (const id of sleepers) await sb.call('tabs.sleep', { id });
  await sleep(1500);
  const asleep = (await state()).tabs.filter((t) => sleepers.includes(t.id) && t.sleeping).length;
  r.info(`${asleep} of ${sleepers.length} tabs asleep`);
  await healthy('tabs put to sleep');
  for (const id of sleepers) {
    await sb.call('tabs.activate', { id });
    await sleep(700);
  }
  await sleep(3000);
  await healthy('tabs woken');
  await sb.call('tabs.sleepOthers', { id: (await state()).activeId });
  await sleep(1500);
  await healthy('sleep the others');
  for (const id of ids.slice(0, 6)) {
    await sb.call('tabs.activate', { id });
    await sleep(250);
  }
  await sleep(2500);
  await healthy('woken in quick succession');

  // ---- Close and reopen: six tabs closed fast, reopened (Ctrl+Shift+T) fast.
  const before = (await state()).tabs.length;
  const closing = (await state()).tabs.slice(-6).map((t) => t.id);
  for (const id of closing) {
    await sb.call('tabs.close', { id });
    await sleep(150);
  }
  // A heavy page can take a while to close (its unload handlers run; Chrome-style tabs close asynchronously): a
  // closed tab is listed once it is really gone. Wait for all six, as a user pressing Ctrl+Shift+T later would.
  const tc = Date.now();
  const listed = async () => ((await sb.call('session.recentlyClosed'))?.items ?? []).filter((i) => i.kind === 'tab').length;
  await untilFn(async () => (await listed()) >= closing.length && (await state()).tabs.length === before - closing.length, 15000);
  r.check((await listed()) >= closing.length, `the six closed tabs are listed as recently closed (${Date.now() - tc} ms)`);
  await healthy('six tabs closed');
  for (let i = 0; i < closing.length; i++) {
    await sb.call('commands.run', { id: 'session.reopenClosed' });
    await sleep(300);
  }
  await untilFn(async () => (await state()).tabs.length === before, 8000);
  r.check((await state()).tabs.length === before, `the six closed tabs came back (${(await state()).tabs.length}/${before})`);
  await sleep(4000);
  await healthy('closed tabs reopened');

  // ---- What the restart must bring back.
  const final = await state();
  writeFileSync(stateFile, JSON.stringify({ urls: final.tabs.map((t) => t.url) }));
  r.info(`sweep took ${Math.round((Date.now() - t0) / 1000)} s, ${step} health checks`);
  await sleep(2500); // The session is saved (1 s quiet).
  r.info('quitting (app.quit)');
  await sb.call('app.quit').catch(() => {});
} else if (phase === 'restore') {
  const want = JSON.parse(readFileSync(stateFile, 'utf8')).urls;
  await untilFn(async () => (await state()).tabs.length >= want.length, 15000);
  const got = (await state()).tabs;
  r.check(got.length === want.length, `restore: every tab came back (${got.length}/${want.length})`);
  const missing = want.filter((u) => !got.some((t) => t.url === u));
  // A page may have moved on (a redirect, a new path) during the sweep: compare hosts for those.
  const hostOf = (u) => u.replace(/^https?:\/\/([^/]+).*$/, '$1');
  const lost = missing.filter((u) => !got.some((t) => hostOf(t.url) === hostOf(u)));
  r.check(lost.length === 0, 'restore: the same pages', lost.join(' '));
  await healthy('restore');
  for (const t of got.slice(0, 8)) {
    await sb.call('tabs.activate', { id: t.id });
    await sleep(900);
  }
  await sleep(3000);
  await healthy('restored tabs woken');
  r.info('quitting (app.quit)');
  await sb.call('app.quit').catch(() => {});
}
process.exit(r.failed ? 1 : 0);
