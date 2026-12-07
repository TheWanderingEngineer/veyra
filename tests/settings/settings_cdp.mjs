// Drives veyra://settings/ over the test-only CDP port (TST-003) for tests/settings/settings_e2e.ps1.
//   node settings_cdp.mjs <port> <shotsDir|"">
// Prints "PASS|FAIL <what>" lines and exits 1 on any failure. Input is CDP events into the page only (no desktop
// input). Needs a global WebSocket (Node 22+, or Node 20 with --experimental-websocket).
import { mkdirSync, writeFileSync } from 'node:fs';

const [port, shotsDir] = process.argv.slice(2);
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
let failed = 0;
const check = (ok, what, detail = '') => {
  console.log(`${ok ? 'PASS' : 'FAIL'}  ${what}${!ok && detail ? ` (${detail})` : ''}`);
  if (!ok) failed++;
};

async function target() {
  for (let i = 0; i < 100; i++) {
    try {
      const list = await (await fetch(`http://127.0.0.1:${port}/json/list`)).json();
      const t = list.find((t) => t.type === 'page' && t.url.startsWith('veyra://settings'));
      if (t) return t;
    } catch {
      /* Not up yet. */
    }
    await sleep(300);
  }
  throw new Error('no veyra://settings target');
}

const t = await target();
const ws = new WebSocket(t.webSocketDebuggerUrl);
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
  } else if (msg.method === 'Runtime.consoleAPICalled' && msg.params.type === 'error') {
    exceptions.push(msg.params.args.map((a) => a.value ?? a.description).join(' '));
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
const click = async (selector) => {
  const box = await js(`(() => { const e = document.querySelector(${JSON.stringify(selector)}); if (!e) return null;
    e.scrollIntoView({ block: 'nearest', inline: 'nearest' }); const b = e.getBoundingClientRect();
    return { x: b.x + b.width / 2, y: b.y + b.height / 2 }; })()`);
  if (!box) return false;
  for (const type of ['mouseMoved', 'mousePressed', 'mouseReleased']) {
    await send('Input.dispatchMouseEvent', { type, x: box.x, y: box.y, button: 'left', clickCount: 1 });
  }
  return true;
};
const key = async (k, code = k, keyCode = 0) => {
  for (const type of ['rawKeyDown', 'keyUp']) {
    await send('Input.dispatchKeyEvent', { type, key: k, code, windowsVirtualKeyCode: keyCode });
  }
};
const until = async (expr, ms = 4000) => {
  for (let waited = 0; waited < ms; waited += 100) {
    if (await js(expr)) return true;
    await sleep(100);
  }
  return false;
};
const shot = async (name) => {
  if (!shotsDir) return;
  mkdirSync(shotsDir, { recursive: true });
  const r = await send('Page.captureScreenshot', { format: 'png' });
  writeFileSync(`${shotsDir}/${name}.png`, Buffer.from(r.data, 'base64'));
};

await send('Runtime.enable');
await send('Page.enable');
await send('Emulation.setDeviceMetricsOverride', { width: 1280, height: 860, deviceScaleFactor: 1, mobile: false });
check(await until(`!!document.querySelector('nav a.item[aria-current="page"]')`, 10000), 'settings page loaded with an active section');

// 1. Every navigation entry opens its section, in the same page instance (the nav click bug: popstate remounted it).
await js(`document.getElementById('settings-main').dataset.e2e = 'kept'; 1`);
const ids = await js(`[...document.querySelectorAll('nav a.item')].map((a) => a.getAttribute('href').slice(1))`);
check(ids.length >= 13, `navigation lists the sections (${ids.length})`);
for (const id of ids) {
  await click(`nav a.item[href="#${id}"]`);
  const ok = await until(`location.hash === '#${id}' && document.querySelector('main section.page')?.id === '${id}'
    && document.querySelector('nav a[aria-current="page"]')?.getAttribute('href') === '#${id}'
    && !document.querySelector('main section.page .state.loading')`);
  const kept = await js(`document.getElementById('settings-main')?.dataset.e2e === 'kept'`);
  check(ok && kept, `nav click opens #${id}`, `hash ${await js('location.hash')}, kept ${kept}`);
  await shot(`section-${id}`);
}

// 2. Back and Forward move between sections.
await js(`history.back(); 1`);
check(await until(`document.querySelector('main section.page')?.id === '${ids.at(-2)}'`), 'Back returns to the previous section');
await js(`history.forward(); 1`);
check(await until(`document.querySelector('main section.page')?.id === '${ids.at(-1)}'`), 'Forward opens it again');

// 3. Deep links to a row: its section opens with the row scrolled into view and highlighted.
for (const [hash, section] of [['webrtc', 'privacy'], ['system-gpu', 'system'], ['shields', 'shields']]) {
  await js(`location.hash = '#${hash}'; 1`);
  const ok = await until(`(() => { const e = document.getElementById('${hash}');
    const b = e?.getBoundingClientRect();
    return document.querySelector('main section.page')?.id === '${section}' && !!b && b.top >= 0
      && ('${hash}' === '${section}' ? scrollY === 0 : b.bottom <= innerHeight && e.classList.contains('flash')); })()`);
  check(ok, `deep link #${hash} opens ${section}`);
}

// 3b. Finish (THM-013): the Appearance row offers six finishes, each previewed by finish.css itself, and switches
// them live (the setting round-trips through the browser; the page has finish.css and Glossy's background layer).
// The selected finish's sliders restyle the page at once, are stored, and Reset to defaults restores them.
await js(`location.hash = '#finish'; 1`);
check(await until(`document.querySelector('main section.page')?.id === 'appearance' && document.querySelectorAll('#finish input[name="finish"]').length === 6`), 'deep link #finish opens Appearance with six finishes');
check(
  await js(`[...document.querySelectorAll('#finish .fx-pv')].every((p) => getComputedStyle(p).getPropertyValue('--fx-r').trim() !== '' && p.dataset.finish === p.closest('label').querySelector('input').value)`),
  'every finish has a preview drawn by its own tokens',
);
await click('#finish input[value="glossy"]');
check(
  await until(`document.documentElement.dataset.finish === 'glossy' && !!document.getElementById('veyra-finish') && getComputedStyle(document.body, '::before').content !== 'none' && document.querySelector('#finish input[value="glossy"]').checked && document.documentElement.getAttribute('data-fx-sheen') === '70'`, 6000),
  'Glossy applies live (attribute, parameters, stylesheet, background layer)',
);
check(await until(`document.querySelectorAll('#finish-adjust input[type="range"]').length === 5`), 'Glossy has its five adjustments');
const sheen = '#fx-glossy-sheen';
await js(`document.querySelector('${sheen}').focus(); 1`);
await key('ArrowRight', 'ArrowRight', 39);
check(await until(`document.documentElement.getAttribute('data-fx-sheen') === '71' && document.querySelector('${sheen}').value === '71'`), 'a slider restyles the page at once');
check(await until(`!document.querySelector('#finish-adjust .button').disabled`, 3000), 'Reset to defaults is offered once a value changed');
await shot('finish-glossy');
await sleep(250); // The row settles after the write (the button and the slider rerender).
await click('#finish-adjust .button');
check(
  await until(`document.documentElement.getAttribute('data-fx-sheen') === '70' && document.querySelector('${sheen}').value === '70' && document.querySelector('#finish-adjust .button').disabled`, 6000),
  'Reset to defaults restores the stored defaults',
  await js(`JSON.stringify({ attr: document.documentElement.getAttribute('data-fx-sheen'), value: document.querySelector('${sheen}')?.value, disabled: document.querySelector('#finish-adjust .button')?.disabled, active: document.activeElement?.id || document.activeElement?.tagName })`),
);
await click('#finish input[value="matte"]');
check(await until(`document.documentElement.dataset.finish === 'matte' && getComputedStyle(document.body, '::before').content === 'none' && document.documentElement.getAttribute('data-fx-grain') === '30' && !document.documentElement.hasAttribute('data-fx-sheen')`, 6000), 'Matte applies live again with its own parameters');

// 4. Search: matching sections and rows only, highlighted; Escape clears.
await js(`(() => { const i = document.getElementById('settings-search'); i.focus(); i.value = 'hardware'; i.dispatchEvent(new Event('input', { bubbles: true })); })()`);
check(
  await until(`[...document.querySelectorAll('main section.result')].map((s) => s.id).join() === 'result-system' && !!document.getElementById('system-gpu') && !document.getElementById('system-backups')`),
  'search "hardware" shows only the hardware acceleration row',
  await js(`JSON.stringify({ results: [...document.querySelectorAll('main section.result')].map((s) => s.id), gpu: !!document.getElementById('system-gpu'), backups: !!document.getElementById('system-backups') })`),
);
check(await until(`(CSS.highlights.get('st-match')?.size ?? 0) > 0`), 'search matches are highlighted');
await shot('search-hardware');
await js(`document.getElementById('settings-search').focus(); 1`);
await key('Escape', 'Escape', 27);
check(await until(`document.getElementById('settings-search').value === '' && !!document.querySelector('main section.page')`), 'Escape clears the search');

// 5. Keyboard: arrow keys move along the navigation, Enter opens.
await js(`document.querySelector('nav a[aria-current="page"]').focus(); 1`);
const before = await js(`document.activeElement.getAttribute('href')`);
await key('ArrowDown', 'ArrowDown', 40);
const after = await js(`document.activeElement.getAttribute('href')`);
check(before !== after && after?.startsWith('#'), `ArrowDown moves focus in the navigation (${before} -> ${after})`);
await key('Enter', 'Enter', 13);
check(await until(`location.hash === '${after}'`), 'Enter opens the focused section');

// 6. Site settings route and back (veyra://settings/site/), with the autoplay default.
await js(`location.hash = '#site-settings'; 1`);
await until(`!!document.querySelector('#site-settings button')`);
await sleep(500); // The deep link scrolls the row into view and the section fades in: click where the button ends up.
await click('#site-settings button');
check(await until(`location.pathname === '/site/' && !!document.getElementById('def-autoplay')`, 6000), 'All sites opens site settings with the autoplay default');
await click('header .back');
check(await until(`location.pathname === '/' && document.querySelector('main section.page')?.id === 'privacy'`, 6000), 'Back to settings opens Privacy');

// 7. Narrow window: the navigation is a bar on top and still works.
await send('Emulation.setDeviceMetricsOverride', { width: 600, height: 860, deviceScaleFactor: 1, mobile: false });
await sleep(300);
check(await js(`getComputedStyle(document.querySelector('nav ul')).flexDirection === 'row'`), 'narrow: navigation becomes a horizontal bar');
await click('nav a.item[href="#downloads"]');
check(await until(`document.querySelector('main section.page')?.id === 'downloads'`), 'narrow: a bar entry opens its section');
await shot('narrow-downloads');
await send('Emulation.clearDeviceMetricsOverride');

check(exceptions.length === 0, 'no script errors', exceptions.join(' | ').slice(0, 400));
ws.close();
console.log(failed ? `RESULT: FAIL (${failed})` : 'RESULT: PASS');
process.exit(failed ? 1 : 0);
