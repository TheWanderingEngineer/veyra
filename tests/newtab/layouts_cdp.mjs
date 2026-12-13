// New tab layouts (NTP-008), clock faces (NTP-009) and favorites that last (NTP-010): the driver of
// tests/newtab/layouts_e2e.ps1 and layouts_e2e_mac.sh. One Veyra test build on a fresh profile, driven over its
// test-only CDP port through the page's own bridge and DOM events (no desktop input). Run twice on the same profile:
//   node layouts_cdp.mjs <port> <shotsDir|""> first <wallpaper.webp> <live clip id> <favorite clip id>
//   node layouts_cdp.mjs <port> <shotsDir|""> second <wallpaper.webp> <live clip id> <favorite clip id>
// first: every layout renders (its own parts, no page error) over every background type (none, a gradient, an
// animated scene, the user's image, a live clip) in both themes; the Focus timer, Zen's wake and rest, the Agenda's
// note, Cinema's bar; the Customize layout and clock face pickers; every clock face renders (digital and analog, with
// and without seconds), the flip animates, the analog sweep pauses while the tab is hidden, and the CPU each face
// costs at rest (CPU lines). Then leaves a configuration and a favorite behind.
// second (after a restart): that configuration and the favorite are still there and the page shows them.
// Prints "PASS|FAIL <what>" lines (and "CPU ..." lines) and exits 1 on any failure.
import { mkdirSync, readFileSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';

const [port, shotsDir, phase, wallpaperPath, liveId, favId] = process.argv.slice(2);
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
let failed = 0;
const check = (ok, what, detail = '') => {
  console.log(`${ok ? 'PASS' : 'FAIL'}  ${what}${!ok && detail ? ` (${detail})` : ''}`);
  if (!ok) failed++;
  return ok;
};
if (shotsDir) mkdirSync(shotsDir, { recursive: true });

const LAYOUTS = ['search', 'minimal', 'clock', 'pomodoro', 'dashboard', 'zen', 'split', 'agenda', 'cinema'];
const DIGITAL = ['default', 'stack', 'bold', 'flip', 'terminal', 'soft'];
const ANALOG = ['minimal', 'classic', 'railway', 'ring', 'glass'];
// Each layout's default background.
const OWN_BACKGROUND = { search: 'none', minimal: 'none', clock: 'dusk', pomodoro: 'midnight', dashboard: 'graphite', zen: 'clouds', split: 'plum', agenda: 'linen', cinema: 'aurora' };
// What each layout must show (beyond the page itself).
const PARTS = {
  search: ['.search input'],
  minimal: ['.mark'],
  clock: ['.clock'],
  pomodoro: ['.clock', '.timer', 'section.focus'],
  dashboard: ['.dash-hero .clock', '.dash-main .search input', '.dash-main .tiles'],
  zen: ['.zen-time .clock', '.zen-wake .search input'],
  split: ['.split-left .clock', '.split-right .search input', '.split-right .tiles'],
  agenda: ['.ag-day', '.ag-week li', '#ag-note'],
  cinema: ['.cine-bar time', '.cine-bar .search input'],
};

// ---------------------------------------------------------------------------------------------------- CDP
async function connect(wsUrl, name) {
  const ws = new WebSocket(wsUrl);
  await new Promise((res, rej) => ((ws.onopen = res), (ws.onerror = rej)));
  let seq = 0;
  const pending = new Map();
  const errors = [];
  ws.onmessage = (m) => {
    const msg = JSON.parse(m.data);
    if (msg.id && pending.has(msg.id)) {
      const p = pending.get(msg.id);
      pending.delete(msg.id);
      msg.error ? p.rej(new Error(JSON.stringify(msg.error))) : p.res(msg.result);
    } else if (msg.method === 'Runtime.exceptionThrown') {
      errors.push(msg.params.exceptionDetails?.exception?.description ?? msg.params.exceptionDetails?.text ?? 'exception');
    } else if (msg.method === 'Runtime.consoleAPICalled' && msg.params.type === 'error') {
      errors.push(msg.params.args.map((a) => a.value ?? a.description ?? '').join(' '));
    } else if (msg.method === 'Log.entryAdded' && msg.params.entry.level === 'error' && msg.params.entry.source !== 'network') {
      errors.push(`${msg.params.entry.source}: ${msg.params.entry.text}`);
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
    if (r.exceptionDetails) throw new Error(`${name}: ${JSON.stringify(r.exceptionDetails).slice(0, 300)}`);
    return r.result.value;
  };
  const call = (cmd, args = {}) =>
    js(`new Promise((res) => window.cefQuery({ request: JSON.stringify({ v: 1, cmd: ${JSON.stringify(cmd)}, args: ${JSON.stringify(args)} }),
      persistent: false, onSuccess: (r) => res(JSON.parse(r)), onFailure: (c, m) => res({ error: c, message: m }) }))`);
  const shot = async (file) => {
    if (!shotsDir) return;
    await sleep(350);
    const r = await send('Page.captureScreenshot', { format: 'png' });
    writeFileSync(join(shotsDir, file), Buffer.from(r.data, 'base64'));
    console.log(`      screenshot ${file}`);
  };
  return { send, js, call, shot, errors, close: () => ws.close() };
}
async function until(fn, ms = 15000, step = 150) {
  for (let waited = 0; waited < ms; waited += step) {
    try {
      const v = await fn();
      if (v) return v;
    } catch {
      /* Navigating. */
    }
    await sleep(step);
  }
  return null;
}
const list = async () => (await fetch(`http://127.0.0.1:${port}/json/list`)).json();
async function target(name, pick) {
  let t;
  for (let i = 0; i < 150 && !t; i++) {
    try {
      t = (await list()).find((x) => x.type === 'page' && pick(x.url));
    } catch {
      /* Not up yet. */
    }
    if (!t) await sleep(300);
  }
  if (!t) throw new Error(`${name}: no matching page`);
  return connect(t.webSocketDebuggerUrl, name);
}

// CPU time of every Veyra process (SystemInfo on the browser target), for the cost of a clock face at rest.
let browser = null;
try {
  const v = await (await fetch(`http://127.0.0.1:${port}/json/version`)).json();
  browser = await connect(v.webSocketDebuggerUrl, 'browser');
  await browser.send('SystemInfo.getProcessInfo');
} catch {
  browser = null;
}
async function cpuOver(ms, page) {
  const sample = async () => {
    if (browser) {
      const info = await browser.send('SystemInfo.getProcessInfo');
      const by = {};
      for (const p of info.processInfo) by[p.type] = (by[p.type] ?? 0) + p.cpuTime;
      return by;
    }
    const m = await page.send('Performance.getMetrics');
    return { renderer: m.metrics.find((x) => x.name === 'TaskDuration')?.value ?? 0 };
  };
  const a = await sample();
  const t0 = Date.now();
  await sleep(ms);
  const b = await sample();
  const dt = (Date.now() - t0) / 1000;
  return Object.fromEntries(Object.keys(b).map((k) => [k, (100 * (b[k] - (a[k] ?? 0))) / dt]));
}
const cpuText = (c) =>
  Object.entries(c)
    .map(([k, v]) => `${k} ${v.toFixed(1)}%`)
    .join(', ');

// ---------------------------------------------------------------------------------------------------- the page
const sidebar = await target('sidebar', (u) => u.startsWith('veyra://ui/'));
const ntp = await target('newtab', (u) => u.startsWith('veyra://newtab'));
await ntp.send('Runtime.enable');
await ntp.send('Log.enable');
await ntp.send('Performance.enable').catch(() => {});
await ntp.send('Page.enable');
// Load again with the listeners on, so errors while starting count too.
await ntp.send('Page.reload', { ignoreCache: false });
await until(() => ntp.js(`!!document.querySelector('.page.ready')`), 20000);
const theme = (value) => sidebar.call('settings.set', { key: 'appearance.theme', value });
const config = () => ntp.call('newtab.getConfig');
const set = (patch) => ntp.call('newtab.setConfig', patch);
const errorsSince = (n) => ntp.errors.slice(n);
const tabIds = () => sidebar.js(`[...document.querySelectorAll('[data-key^="t"]')].map((e) => Number(e.dataset.key.slice(1)))`);

/** Shows |style| with |background| and waits for its parts; returns what is missing. */
async function show(style, background, extra = {}) {
  await set({ style, [style]: { background }, ...extra });
  const parts = PARTS[style];
  const ok = await until(
    () =>
      ntp.js(`(() => {
        const stage = document.querySelector('.page.ready .stage.style-${style}');
        if (!stage) return false;
        return ${JSON.stringify(parts)}.every((s) => { const el = document.querySelector(s); if (!el) return false; const r = el.getBoundingClientRect(); return r.width > 0 && r.height > 0 || s === '.zen-wake .search input'; });
      })()`),
    10000,
  );
  if (ok) return [];
  return ntp.js(`${JSON.stringify(parts)}.filter((s) => !document.querySelector(s))`);
}

if (phase === 'first') {
  // ------------------------------------------------------------------------------------------ backgrounds
  // The user's own picture (a poster of the fixture), sent the way the page sends it.
  const data = readFileSync(wallpaperPath).toString('base64');
  const chunks = data.match(/.{1,49152}/g);
  let up = null;
  for (let i = 0; i < chunks.length; i++) up = await ntp.call('newtab.setWallpaper', { token: 'e2elayouts', part: i, parts: chunks.length, data: chunks[i] });
  check(up?.complete === true, 'a background image is stored', JSON.stringify(up));
  // A live clip, downloaded from the loopback feed.
  await ntp.call('newtab.liveDownload', { id: liveId });
  const ready = await until(async () => (await ntp.call('newtab.liveList')).items?.find((x) => x.id === liveId)?.state === 'ready', 60000, 300);
  check(!!ready, `the live clip ${liveId} is on this device`);

  const backgrounds = ['none', 'dusk', 'rain', 'image', `live:${liveId}`];
  for (const t of ['dark', 'light']) {
    await theme(t);
    await sleep(400);
    for (const style of LAYOUTS) {
      const before = ntp.errors.length;
      const missing = [];
      for (const bg of backgrounds) {
        const gone = await show(style, bg);
        if (gone.length) missing.push(`${bg}: ${gone.join(' ')}`);
        if (bg === `live:${liveId}`) {
          const playing = await until(() => ntp.js(`!!document.querySelector('.backdrop video') && !document.querySelector('.backdrop video').paused`), 8000);
          if (!playing) missing.push('live: not playing');
        }
      }
      const errs = errorsSince(before);
      check(!missing.length && !errs.length, `${style} (${t}): renders over none, gradient, scene, image and live`, [...missing, ...errs].join('; '));
      // The shot over the live clip (still camera, the layout on top) and one over its own default background.
      await ntp.shot(`layout-${style}-${t}-live.png`);
      await show(style, OWN_BACKGROUND[style]);
      await ntp.shot(`layout-${style}-${t}.png`);
    }
  }
  await theme('dark');

  // ------------------------------------------------------------------------------------------ layout behavior
  // Focus: start, the countdown in the config (every tab shows the same), stop.
  await show('pomodoro', 'midnight', { pomodoro: { minutes: 25, until: 0, phase: 'focus' }, widgets: { focus: false } });
  check(await ntp.js(`!!document.querySelector('section.focus')`), 'Focus: today’s focus shows even with its widget off');
  await ntp.js(`document.querySelector('.timer .go').click()`);
  const running = await until(() => ntp.js(`document.querySelector('.timer')?.dataset.state === 'running'`), 4000);
  const until1 = (await config()).pomodoro?.until ?? 0;
  const left = await ntp.js(`document.querySelector('.timer .left')?.textContent`);
  check(!!running && until1 > 0 && /^2[45]:\d\d$/.test(left ?? ''), `Focus: the timer runs (${left}, until ${until1})`);
  await sleep(2100);
  const left2 = await ntp.js(`document.querySelector('.timer .left')?.textContent`);
  check(left2 !== left, `Focus: it counts down (${left} -> ${left2})`);
  await ntp.shot('layout-pomodoro-running.png');
  // Ended while away: "done", then a break.
  await set({ pomodoro: { until: Math.max(1, until1 - 3600) } });
  const done = await until(() => ntp.js(`document.querySelector('.timer')?.dataset.state === 'done'`), 4000);
  check(!!done, 'Focus: a phase that ended shows as done');
  await ntp.js(`document.querySelector('.timer .go').click()`);
  const brk = await until(async () => (await config()).pomodoro?.phase === 'break', 3000);
  check(!!brk && (await ntp.js(`document.querySelector('.timer')?.dataset.phase`)) === 'break', 'Focus: the break starts from there');
  await ntp.js(`document.querySelector('.timer .ghost').click()`);
  const stopped = await until(async () => (await config()).pomodoro?.until === 0, 3000);
  check(!!stopped, 'Focus: Stop resets the timer');

  // Zen: the search wakes on mouse move and rests again.
  await show('zen', 'clouds', { zen: { time: true, search: true, shortcuts: false } });
  await ntp.js(`document.activeElement?.blur()`);
  await sleep(3200);
  const asleep = await ntp.js(`!document.querySelector('.zen-wake.awake') && document.querySelector('.page')?.dataset.zen === 'idle'`);
  await ntp.js(`dispatchEvent(new PointerEvent('pointermove', { clientX: 300, clientY: 300 }))`);
  const awake = await until(() => ntp.js(`!!document.querySelector('.zen-wake.awake') && document.querySelector('.page')?.dataset.zen === 'awake'`), 2000);
  await sleep(500);
  await ntp.shot('layout-zen-awake.png');
  const rested = await until(() => ntp.js(`!document.querySelector('.zen-wake.awake')`), 5000);
  check(asleep && !!awake && !!rested, `Zen: wakes on mouse move, rests after 2.5 s (asleep ${asleep}, awake ${!!awake}, rested ${!!rested})`);

  // Agenda: the note saves as typed and keeps its lines; the week strip marks today.
  await show('agenda', 'linen', { agenda: { note: '', week: true, sites: true } });
  const note = 'Buy milk\nCall Ada\n\nShip 0.3.7';
  await ntp.js(`(() => { const t = document.getElementById('ag-note'); t.focus(); t.value = ${JSON.stringify(note)}; t.dispatchEvent(new Event('input', { bubbles: true })); return 1; })()`);
  const saved = await until(async () => (await config()).agenda?.note === note, 4000);
  check(!!saved, 'Agenda: the note is saved as typed, line breaks kept');
  const week = await ntp.js(`[...document.querySelectorAll('.ag-week li')].map((l) => l.classList.contains('today'))`);
  check(week?.length === 7 && week.filter(Boolean).length === 1, `Agenda: seven days, today marked (${JSON.stringify(week)})`);
  await ntp.js(`document.getElementById('ag-note').blur()`);
  await ntp.shot('layout-agenda-note.png');

  // Cinema: the bar at the top, or only the time.
  await show('cinema', 'aurora', { cinema: { bar: 'top', time: true, search: true } });
  const top = await ntp.js(`document.querySelector('.cine-bar').getBoundingClientRect().top < 100`);
  await set({ cinema: { bar: 'bottom', search: false } });
  const timeOnly = await until(() => ntp.js(`!!document.querySelector('.cine-bar time') && !document.querySelector('.cine-bar .search')`), 3000);
  check(top && !!timeOnly, `Cinema: bar at the top (${top}), time only (${!!timeOnly})`);
  await set({ cinema: { search: true } });

  // Split in a right-to-left page and a narrow window.
  await show('split', 'plum');
  await ntp.js(`document.documentElement.dir = 'rtl'`);
  await ntp.shot('layout-split-rtl.png');
  await ntp.js(`document.documentElement.dir = ''`);
  await ntp.send('Emulation.setDeviceMetricsOverride', { width: 720, height: 900, deviceScaleFactor: 1, mobile: false });
  await sleep(500);
  const oneColumn = await ntp.js(`(() => { const a = document.querySelector('.split-left').getBoundingClientRect(), b = document.querySelector('.split-right').getBoundingClientRect(); return b.top >= a.bottom - 1; })()`);
  check(oneColumn, 'Split: one column in a narrow window');
  await ntp.shot('layout-split-narrow.png');
  await show('dashboard', 'graphite');
  await ntp.shot('layout-dashboard-narrow.png');
  await ntp.send('Emulation.clearDeviceMetricsOverride');

  // ------------------------------------------------------------------------------------------ Customize
  await show('search', 'none');
  await ntp.js(`document.querySelector('.customize').click()`);
  await until(() => ntp.js(`!!document.querySelector('dialog.panel[open] .styles')`), 6000);
  const cards = await ntp.js(`[...document.querySelectorAll('dialog.panel .style-card')].map((c) => c.textContent.trim())`);
  check(cards?.length === 9, `Customize: nine layout cards (${cards?.join(', ')})`);
  await sleep(500);
  await ntp.shot('customize-layouts.png');
  await ntp.js(`document.querySelector('dialog.panel .style-card input[value="agenda"]').click()`);
  const picked = await until(async () => (await config()).style === 'agenda', 3000);
  check(!!picked, 'Customize: choosing a layout card applies it');
  await ntp.js(`document.querySelector('dialog.panel .style-card input[value="clock"]').click()`);
  await until(async () => (await config()).style === 'clock', 3000);
  const faces = await until(() => ntp.js(`document.querySelectorAll('dialog.panel .faces .face-card').length === 11 && document.querySelectorAll('dialog.panel .faces .face').length === 10 && document.querySelectorAll('dialog.panel .faces .face.analog').length === 5`), 6000);
  check(!!faces, 'Customize: eleven clock faces drawn as thumbnails (5 analog)');
  await ntp.js(`document.querySelector('dialog.panel .faces').scrollIntoView({ block: 'start' })`);
  await sleep(600);
  await ntp.shot('customize-clock-faces.png');
  await ntp.js(`document.querySelector('dialog.panel .faces input[value="railway"]').click()`);
  const facePicked = await until(async () => (await config()).clockFace === 'railway', 3000);
  check(!!facePicked, 'Customize: choosing a face applies it');
  for (const style of ['pomodoro', 'zen', 'agenda', 'cinema']) {
    await ntp.js(`document.querySelector('dialog.panel .style-card input[value="${style}"]').click()`);
    await until(async () => (await config()).style === style, 3000);
    await ntp.js(`document.querySelector('dialog.panel .styles').scrollIntoView({ block: 'start' })`);
    await sleep(500);
    await ntp.shot(`customize-options-${style}.png`);
  }
  await ntp.js(`document.querySelector('dialog.panel').close()`);

  // ------------------------------------------------------------------------------------------ clock faces
  for (const t of ['dark', 'light']) {
    await theme(t);
    for (const face of [...DIGITAL, ...ANALOG]) {
      const before = ntp.errors.length;
      await set({ style: 'clock', clockFace: face, clockDate: true, clock: { background: t === 'dark' ? 'dusk' : 'linen', seconds: false, size: 'large' } });
      const drawn = await until(
        () =>
          ntp.js(`(() => { const c = document.querySelector('.clock[data-face="${face}"]'); if (!c || c.classList.contains('wait')) return false;
            ${face === 'default' ? 'return !!c.querySelector(".time");' : `const f = c.querySelector('.face.face-${face}'); if (!f) return false; const r = f.getBoundingClientRect(); return r.width > 40 && r.height > 40;`} })()`),
        8000,
      );
      const errs = errorsSince(before);
      check(!!drawn && !errs.length, `clock face ${face} (${t}) renders`, errs.join('; '));
      await ntp.shot(`clock-${face}-${t}.png`);
      if (t === 'dark') {
        // At rest (minute ticks only): next to nothing.
        await sleep(800);
        const cpu = await cpuOver(5000, ntp);
        console.log(`CPU   face ${face} at rest: ${cpuText(cpu)}`);
        await set({ clock: { seconds: true } });
        const secs = await until(() => ntp.js(`${ANALOG.includes(face) ? `!!document.querySelector('.face .hand.second, .face .sweep')` : `/\\d\\d.*\\d\\d.*\\d\\d/.test(document.querySelector('.clock').textContent)`}`), 4000);
        check(!!secs, `clock face ${face}: seconds shown`);
        await sleep(800);
        const cpuS = await cpuOver(5000, ntp);
        console.log(`CPU   face ${face} with seconds: ${cpuText(cpuS)}`);
        if (face === 'railway' || face === 'flip' || face === 'terminal' || face === 'ring') await ntp.shot(`clock-${face}-${t}-seconds.png`);
      }
    }
  }
  await theme('dark');
  // The flip animates each change (seconds on).
  await set({ clockFace: 'flip', clock: { seconds: true } });
  const flipped = await until(() => ntp.js(`!!document.querySelector('.face-flip .flap')`), 3000, 50);
  check(!!flipped, 'flip: a change flips the card');
  // The railway sweep: a CSS animation, paused while the page is hidden.
  await set({ clockFace: 'railway', clock: { seconds: true } });
  await until(() => ntp.js(`!!document.querySelector('.face-railway .sweep')`), 3000);
  const sweeping = await ntp.js(`document.querySelector('.face-railway .sweep').getAnimations().some((a) => a.playState === 'running')`);
  check(sweeping, 'railway: the second hand sweeps (a running CSS animation)');
  const ntpTab = (await tabIds())[0];
  await sidebar.call('tabs.new', { url: 'veyra://history/' });
  const hidden = await until(() => ntp.js(`document.visibilityState === 'hidden' && !!document.querySelector('.face.paused')`), 6000);
  const cpuHidden = await cpuOver(4000, ntp);
  console.log(`CPU   face railway with seconds, tab hidden: ${cpuText(cpuHidden)}`);
  check(!!hidden, 'railway: paused while the tab is hidden');
  const other = (await tabIds()).find((id) => id !== ntpTab);
  await sidebar.call('tabs.activate', { id: ntpTab });
  const back = await until(() => ntp.js(`document.visibilityState === 'visible' && !document.querySelector('.face.paused')`), 6000);
  check(!!back, 'railway: runs again once visible');
  if (other) await sidebar.call('tabs.close', { id: other });
  // Reduced motion: no sweep, the second hand steps.
  await ntp.send('Emulation.setEmulatedMedia', { features: [{ name: 'prefers-reduced-motion', value: 'reduce' }] });
  await sleep(600);
  const steps = await ntp.js(`!document.querySelector('.face-railway .sweep')?.getAnimations().some((a) => a.playState === 'running')`);
  check(steps, 'reduced motion: the second hand does not sweep');
  await ntp.send('Emulation.setEmulatedMedia', { features: [] });

  // ------------------------------------------------------------------------------------------ what must survive
  const favOn = await ntp.call('newtab.liveFavorite', { id: favId, on: true });
  check(favOn?.favorites?.includes(favId), `favorite ${favId} set (${JSON.stringify(favOn)})`);
  await set({
    style: 'agenda',
    clockFace: 'glass',
    clockDate: false,
    agenda: { note, week: false, background: `live:${liveId}` },
    pomodoro: { minutes: 50 },
    cinema: { bar: 'top' },
  });
  check(ntp.errors.length === 0, 'no page errors during the run', ntp.errors.slice(0, 5).join('; '));
} else {
  // ------------------------------------------------------------------------------------------ after a restart
  const c = await config();
  check(
    c.style === 'agenda' && c.clockFace === 'glass' && c.clockDate === false && c.agenda?.note === 'Buy milk\nCall Ada\n\nShip 0.3.7' &&
      c.agenda?.week === false && c.agenda?.background === `live:${liveId}` && c.pomodoro?.minutes === 50 && c.cinema?.bar === 'top',
    'the configuration survives a restart',
    JSON.stringify({ style: c.style, face: c.clockFace, date: c.clockDate, agenda: c.agenda, pomodoro: c.pomodoro, cinema: c.cinema }),
  );
  const shown = await until(() => ntp.js(`!!document.querySelector('.page.ready .stage.style-agenda') && !document.querySelector('.ag-week') && document.getElementById('ag-note')?.value.startsWith('Buy milk')`), 10000);
  check(!!shown, 'the page shows it (Agenda, no week strip, the note)');
  const playing = await until(() => ntp.js(`!!document.querySelector('.backdrop video') && !document.querySelector('.backdrop video').paused`), 10000);
  check(!!playing, 'the live clip plays again after the restart');
  const favs = (await ntp.call('newtab.liveList')).favorites ?? [];
  check(favs.includes(favId), `the favorite survives a restart (${JSON.stringify(favs)})`);
  await set({ style: 'clock' });
  const glass = await until(() => ntp.js(`!!document.querySelector('.clock[data-face="glass"] .face-glass')`), 6000);
  check(!!glass, 'the clock face survives a restart (glass)');
  await ntp.shot('restart-clock-glass.png');
  check(ntp.errors.length === 0, 'no page errors after the restart', ntp.errors.slice(0, 5).join('; '));
}

sidebar.close();
ntp.close();
browser?.close();
console.log(failed ? `done: ${failed} FAILED` : 'done: all passed');
process.exit(failed ? 1 : 0);
