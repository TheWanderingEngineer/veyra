// Tabs are never lost (SES-012, SES-007): driven by tests/session/keeptabs_e2e.ps1 (Windows) and
// keeptabs_e2e_mac.sh, one browser run per phase on one profile, over the test-only CDP port (TST-003), bridge
// commands into the sidebar pages (never OS input):
//   node keeptabs_cdp.mjs <port> <win|mac> <phase> <pagesPort> [stateFile]
// Phases:
//   setup      a pinned Kanban board (veyra://kanban/?id=..., WRK-001), pages A and B, and page C in front; app.quit.
//   quickquit  as soon as the window is up: app.quit (well inside the first second: before the first save).
//   check      everything came back (the runner calls it after two runs killed within a second, and after three
//              quick quits): the pinned board pinned, A, B, C in order, C in front. (A third kill in a row would be
//              a crash loop: a kill is a crash to the browser.)
//   crash      everything came back; 1.5 s later a browser-process crash (reliability.crashTest, VEYRA_TEST_HOOKS).
//              Three in a row are a crash loop (SES-007: startup crashes before the run settled).
//   afterloop  everything came back asleep: a new tab page in front, C not loaded; the notice names C's page and
//              "Load it anyway" loads it; app.quit.
//   final      everything came back with C in front (it was loaded last run), nothing duplicated; app.quit.
// The Kanban board's id is kept in <stateFile> between phases. Prints PASS/FAIL/INFO lines; exits 1 on a failure.
import { createServer } from 'node:http';
import { readFileSync, writeFileSync } from 'node:fs';
import { reporter, sidebars, sleep, untilFn } from '../stability/cdp_lib.mjs';

const [port, platform, phase, pagesPort = '0', stateFile = ''] = process.argv.slice(2);
const r = reporter();

const server = createServer((req, res) => {
  const path = (req.url ?? '/').slice(1);
  res.writeHead(200, { 'content-type': 'text/html; charset=utf-8', 'cache-control': 'no-store' });
  res.end(`<!doctype html><title>KEEP ${path.toUpperCase()}</title><body style="font:40px system-ui">${path}</body>`);
});
await new Promise((ok) => server.listen(Number(pagesPort), '127.0.0.1', ok));
const origin = `http://127.0.0.1:${server.address().port}`;
const url = (n) => `${origin}/${n}`;
const finish = () => {
  server.close();
  process.exit(r.failed ? 1 : 0);
};

const state = (() => {
  try {
    return JSON.parse(readFileSync(stateFile, 'utf8'));
  } catch {
    return {};
  }
})();
const saveState = () => stateFile && writeFileSync(stateFile, JSON.stringify(state));

const windowState = async (c) => c.call('window.stateTest');
const tabsOf = (s) => s?.state?.tabs ?? [];
const boardUrl = () => `veyra://kanban/?id=${state.board}`;

const [side] = await sidebars(port, 1, 30000);
if (!r.check(!!side, `${phase}: a window with its sidebar is up`)) finish();

if (phase === 'quickquit') {
  // Right away: the session's first save comes 1 s after the restore.
  r.info('quitting at once (app.quit)');
  void side.call('app.quit').catch(() => {});
  await sleep(500);
  finish();
}

if (phase === 'setup') {
  const opened = await side.call('workspace.open', { kind: 'kanban' });
  state.board = opened?.id;
  saveState();
  r.check(typeof state.board === 'string' && /^[0-9a-f]{16}$/.test(state.board), 'a Kanban board was created', JSON.stringify(opened));
  let board = null;
  await untilFn(async () => (board = tabsOf(await windowState(side)).find((t) => t.url === boardUrl())), 10000);
  r.check(!!board, 'its tab opened', JSON.stringify(tabsOf(await windowState(side)).map((t) => t.url)));
  if (board) await side.call('tabs.pin', { id: board.id, pinned: true });
  for (const n of ['a', 'b', 'c']) {
    await side.call('tabs.new', { url: url(n) });
    await untilFn(async () => tabsOf(await windowState(side)).some((t) => t.title === `KEEP ${n.toUpperCase()}`), 10000);
  }
  for (const t of tabsOf(await windowState(side))) if (t.url.startsWith('veyra://newtab')) await side.call('tabs.close', { id: t.id });
  const s = await windowState(side);
  r.check(tabsOf(s).find((t) => t.url === boardUrl())?.pinned === true, 'the board is pinned');
  r.check(tabsOf(s).find((t) => t.id === s.state.activeId)?.title === 'KEEP C', 'page C is in front');
  await sleep(2500);  // Saved (1 s after the last change).
  r.info('quitting (app.quit)');
  void side.call('app.quit').catch(() => {});
  await sleep(500);
  finish();
}

// ---- every other phase starts by checking that everything came back
let s = null;
await untilFn(async () => tabsOf((s = await windowState(side))).length >= 4, 15000);
const tabs = tabsOf(s);
const board = tabs.find((t) => t.url === boardUrl());
const named = tabs.filter((t) => /^KEEP [ABC]$/.test(t.title) || t.url.startsWith(origin)).map((t) => t.url.replace(origin, ''));
r.check(!!board && board.pinned === true, `${phase}: the Kanban board came back pinned`, JSON.stringify(tabs.map((t) => [t.url, t.pinned])));
r.check(JSON.stringify(named) === JSON.stringify(['/a', '/b', '/c']), `${phase}: pages A, B, C came back in order, once each`, named.join(', '));
const active = tabs.find((t) => t.id === s.state.activeId);

if (phase === 'check' || phase === 'crash' || phase === 'final') {
  r.check(active?.url === url('c'), `${phase}: page C is in front`, active?.url);
  // final: the new tab page the crash-loop restore put in front is still there (the user did not close it).
  const ntps = tabs.filter((t) => t.url.startsWith('veyra://newtab')).length;
  r.check(ntps === (phase === 'final' ? 1 : 0), `${phase}: no new tab page was added`, `${ntps}`);
}

if (phase === 'crash') {
  await sleep(1500);  // This run wrote its session (a crash later than that is what the owner saw).
  r.info('crashing the browser process (reliability.crashTest)');
  void side.call('reliability.crashTest').catch(() => {});
  await sleep(1000);
  finish();
}

if (phase === 'afterloop') {
  r.check(!!active && active.url.startsWith('veyra://newtab'), 'afterloop: a new tab page is in front', active?.url);
  const c = tabs.find((t) => t.url === url('c'));
  r.check(c?.sleeping === true, 'afterloop: page C did not load by itself (asleep)', JSON.stringify(c ?? null));
  r.check(tabs.filter((t) => t.url.startsWith('veyra://newtab')).length === 1, 'afterloop: exactly one new tab page');
  // The notice (another one, e.g. a crash report notice, may be on top: closed first).
  let notice = null;
  await untilFn(async () => {
    const n = await side.call('window.noticeTest');
    if (n?.id === 'session.crashLoop') return (notice = n);
    if (n?.id) await side.call('window.noticeTest', { click: -1 });
    return false;
  }, 10000);
  const host = `127.0.0.1:${server.address().port}`;
  r.check(!!notice && notice.text.includes(host) && /3 times in a row/.test(notice.text) && /asleep/.test(notice.text),
    'afterloop: the notice names the page that kept crashing', JSON.stringify(notice));
  r.check(notice?.actions?.[0] === 'Load it anyway', 'afterloop: the notice offers "Load it anyway"', JSON.stringify(notice?.actions));
  if (notice) await side.call('window.noticeTest', { click: 0 });
  const loaded = await untilFn(async () => {
    const now = await windowState(side);
    const cc = tabsOf(now).find((t) => t.url === url('c'));
    return now.state.activeId === cc?.id && cc?.sleeping === false && cc?.title === 'KEEP C';
  }, 10000);
  r.check(loaded, 'afterloop: "Load it anyway" brought page C to the front and loaded it');
  await sleep(2500);
  r.info('quitting (app.quit)');
  void side.call('app.quit').catch(() => {});
  await sleep(500);
}

if (phase === 'check' || phase === 'final') {
  await sleep(300);
  r.info('quitting (app.quit)');
  void side.call('app.quit').catch(() => {});
  await sleep(500);
}
finish();
