// Drives Shields v2 over the test-only CDP port (TST-003) for tests/shields/shields_v2_e2e.ps1.
//   node shields_cdp.mjs <cdpPort> <fixturePort> <shotsDir|"">
// Serves tests/shields/fixtures/ on 127.0.0.1:<fixturePort> (the browser maps *.test there with
// --host-resolver-rules) and checks, in a real tab: scriptlets (from a list and from custom rules) before the
// page's own scripts, procedural filters, generic class/id hiding (also for nodes added later), network blocking,
// $removeparam, the element picker (hover, click, wider/narrower, preview, hide, Esc, isolation from the page),
// undo from veyra://settings/#shields, the custom rules editor's per-line errors, and the content agent's timing on
// a page that adds 6000 nodes. Prints "PASS|FAIL <what>" lines and exits 1 on any failure. Input is CDP events
// into the pages only (no desktop input). Needs a global WebSocket (Node 22+, or Node 20 with
// --experimental-websocket).
import { mkdirSync, readFileSync, writeFileSync } from 'node:fs';
import http from 'node:http';

const [cdpPort, fixturePort, shotsDir] = process.argv.slice(2);
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
let failed = 0;
const check = (ok, what, detail = '') => {
  console.log(`${ok ? 'PASS' : 'FAIL'}  ${what}${!ok && detail ? ` (${detail})` : ''}`);
  if (!ok) failed++;
};
const info = (text) => console.log(`INFO  ${text}`);

// ---------------------------------------------------------------- fixture server
const page = readFileSync(new URL('./fixtures/news.html', import.meta.url));
const requests = [];
const server = http.createServer((req, res) => {
  requests.push({ host: String(req.headers.host || ''), url: req.url });
  if (req.url === '/favicon.ico') return res.writeHead(404).end();
  if (String(req.headers.host).startsWith('ads.')) {
    res.writeHead(200, { 'content-type': 'image/png' });
    return res.end(Buffer.from('iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR42mP8z8BQDwAEhQGAhKmMIQAAAABJRU5ErkJggg==', 'base64'));
  }
  res.writeHead(200, { 'content-type': 'text/html; charset=utf-8', 'cache-control': 'no-store' });
  res.end(page);
});
await new Promise((r) => server.listen(Number(fixturePort), '127.0.0.1', r));
const base = (host) => `http://${host}.shields.test:${fixturePort}`;

// ---------------------------------------------------------------- CDP
async function list() {
  return (await fetch(`http://127.0.0.1:${cdpPort}/json/list`)).json();
}
async function findTarget(pred, ms = 20000) {
  for (let waited = 0; waited < ms; waited += 250) {
    try {
      const t = (await list()).find(pred);
      if (t) return t;
    } catch {
      /* Not up yet. */
    }
    await sleep(250);
  }
  throw new Error('target not found');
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
  const q = (cmd, args = {}) =>
    js(`new Promise((res, rej) => window.cefQuery({ request: ${JSON.stringify(JSON.stringify({ v: 1, cmd, args }))},
      onSuccess: (r) => res(r ? JSON.parse(r) : null), onFailure: (c, m) => rej(new Error(c + ' ' + m)) }))`);
  const mouse = async (type, x, y) =>
    send('Input.dispatchMouseEvent', { type, x, y, button: type === 'mouseMoved' ? 'none' : 'left', clickCount: type === 'mouseMoved' ? 0 : 1 });
  const key = async (k, code, keyCode, text) => {
    await send('Input.dispatchKeyEvent', { type: text ? 'keyDown' : 'rawKeyDown', key: k, code, windowsVirtualKeyCode: keyCode, text });
    await send('Input.dispatchKeyEvent', { type: 'keyUp', key: k, code, windowsVirtualKeyCode: keyCode });
  };
  await send('Runtime.enable');
  await send('Page.enable');
  return { send, js, q, mouse, key, exceptions, close: () => ws.close() };
}
const until = async (fn, ms = 5000) => {
  for (let waited = 0; waited < ms; waited += 100) {
    try {
      if (await fn()) return true;
    } catch {
      /* Navigating. */
    }
    await sleep(100);
  }
  return false;
};
const shot = async (c, name) => {
  if (!shotsDir) return;
  mkdirSync(shotsDir, { recursive: true });
  const r = await c.send('Page.captureScreenshot', { format: 'png' });
  writeFileSync(`${shotsDir}/${name}.png`, Buffer.from(r.data, 'base64'));
};

const side = await connect(await findTarget((t) => t.url.startsWith('veyra://ui/')));
check(await until(() => side.js('typeof window.cefQuery === "function"'), 15000), 'sidebar bridge is up');

// Waits for the Shields engines (the first start compiles the lists).
check(
  await until(async () => (await side.q('shields.getSettings')).lists.length > 0, 60000),
  'Shields settings answer',
);

/** Opens |url| in a new tab and connects to it. */
async function openTab(url) {
  const before = new Set((await list()).map((t) => t.id));
  await side.q('tabs.new', { url });
  const t = await findTarget((t) => t.type === 'page' && !before.has(t.id) && t.url.startsWith(url.split('?')[0].replace(/\/$/, '')));
  const c = await connect(t);
  await until(() => c.js('document.readyState === "complete"'), 15000);
  return c;
}
const visible = (c, id) =>
  c.js(`(() => { const e = document.getElementById(${JSON.stringify(id)}); if (!e) return 'missing';
    const s = getComputedStyle(e); return s.display !== 'none' && s.visibility !== 'hidden'; })()`);

// ---------------------------------------------------------------- 1. lists: scriptlets, cosmetic, network
let news = await openTab(`${base('news')}/?veyra_ref=1&keep=2`);
await until(() => news.js('window.dynamicAdded === true'), 5000);
await sleep(600); // the agent's cosmetic data and the 100 ms observer flush
const startTab = await side.q('shields.get');
info(`tab ${startTab.tabId} host ${startTab.host} blocked ${startTab.blocked}`);
check(await news.js('window.flagAtStart === true'), 'list scriptlet (set-constant) ran before the page scripts');
check(await news.js('window.loaderThrew === true'), 'list scriptlet (abort-on-property-read) ran before the page scripts');
check((await visible(news, 'static')) === false, 'site hide rule (##.veyra-site-ad)');
check((await visible(news, 'news')) === true, 'unrelated content stays visible');
check((await visible(news, 'sponsored')) === false, 'procedural :has-text');
check((await visible(news, 'wrap')) === false, 'procedural :upward');
check(await news.js(`getComputedStyle(document.getElementById('sticky')).position === 'static'`), 'action :style');
check(await news.js(`!document.getElementById('removeme')`), 'action :remove()');
check((await visible(news, 'label')) === false, 'procedural :matches-css');
check((await visible(news, 'generic')) === false, 'generic class rule (##.generic-banner-xyz)');
check((await visible(news, 'generic-id-xyz')) === false, 'generic id rule (###generic-id-xyz)');
check((await visible(news, 'sponsored-late')) === false, 'procedural rule on a node added later');
check((await visible(news, 'generic-late')) === false, 'generic class rule on a node added later');
check((await visible(news, 'static-late')) === false, 'site rule on a node added later');
check(await news.js(`location.search === '?keep=2'`), '$removeparam rewrote the page URL', await news.js('location.search'));
check(
  requests.some((r) => r.host.startsWith('news.') && r.url === '/?keep=2') &&
    !requests.some((r) => r.host.startsWith('news.') && r.url.includes('veyra_ref')),
  '$removeparam: the server never saw the parameter',
  JSON.stringify(requests.filter((r) => r.host.startsWith('news.'))),
);
check(!requests.some((r) => r.host.startsWith('ads.')), 'network rule blocked ads.adnet.test (third party)');
check((await side.q('shields.get')).blocked >= 1, 'the blocked counter counts it');
check(news.exceptions.length === 0, 'no page script errors', news.exceptions.join(' | '));
await shot(news, '01-fixture-filtered');

// Another site: site rules do not apply, the generic rule is excepted there.
const other = await openTab(`${base('other')}/`);
await sleep(600);
check((await visible(other, 'static')) === true, 'site rule does not apply on another site');
check((await visible(other, 'generic')) === true, 'generic rule excepted on other.shields.test (#@#)');
check(await other.js('window.flagAtStart === undefined'), 'site scriptlet does not run on another site');
const otherTab = await side.q('shields.get');
other.close();
await side.q('tabs.close', { id: otherTab.tabId }).catch(() => {});
/** Brings the fixture tab to the front (keyboard input goes to the focused tab only). */
const front = async () => {
  await side.q('tabs.activate', { id: startTab.tabId });
  await until(() => news.js('document.hasFocus()'), 3000);
};

// ---------------------------------------------------------------- 2. custom rules (settings bridge)
const settings = await openTab('veyra://settings/#shields');
check(await until(() => settings.js(`!!document.getElementById('sh-rules')`), 10000), 'Settings > Shields shows the custom rules editor');
let rules = await settings.q('shields.setCustomRules', {
  text: '! test\nnews.shields.test##+js(set-constant, veyraCustomFlag, 42)\nnews.shields.test###after\nbad.test##div[\n',
});
check(rules.errors.length === 1 && rules.errors[0].line === 4, 'setCustomRules reports the invalid line', JSON.stringify(rules.errors));
// The editor: type an invalid rule, the error list appears.
await settings.js(`(() => { const t = document.getElementById('sh-rules'); t.focus(); t.setSelectionRange(t.value.length, t.value.length); })()`);
await settings.send('Input.insertText', { text: '||ok.example^\nexample.com##[[[\n' });
check(
  await until(() => settings.js(`[...document.querySelectorAll('#sh-rules-errors li')].some((li) => li.textContent.includes('Line 6'))`), 4000),
  'the editor lists per-line errors while typing',
);
await shot(settings, '02-custom-rules-editor');
// Back to the saved text (the bridge set it above).
await settings.js(`(() => { const b = [...document.querySelectorAll('button')].find((b) => b.textContent.trim() === 'Discard changes'); b && b.click(); })()`);

// The fixture tab again: custom scriptlet and custom hide rule after a reload.
await front();
await news.send('Page.reload', { ignoreCache: true });
await sleep(500);
await until(() => news.js('document.readyState === "complete"'), 10000);
await sleep(400);
check(await news.js('window.customAtStart === 42'), 'custom-rule scriptlet ran before the page scripts', String(await news.js('window.customAtStart')));
check((await visible(news, 'after')) === false, 'custom hide rule (###after)');
await settings.q('shields.setCustomRules', { text: '' });

// ---------------------------------------------------------------- 3. element picker
await news.send('Page.reload', { ignoreCache: true });
await sleep(500);
await until(() => news.js('document.readyState === "complete"'), 10000);
await sleep(500);
await news.send('Emulation.setDeviceMetricsOverride', { width: 1100, height: 900, deviceScaleFactor: 1, mobile: false }).catch(() => {});
await news.js(`document.getElementById('promo').scrollIntoView({ block: 'center' })`);
const box = await news.js(`(() => { const b = document.getElementById('veyra-inner').getBoundingClientRect(); return { x: b.x + b.width / 2, y: b.y + b.height / 2 }; })()`);
const before = await news.js('JSON.stringify(window.pageEvents)');

// 3a. Esc cancels.
await front();
let r =await side.q('shields.startPicker', { tabId: startTab.tabId });
check(await until(() => news.js(`!!document.querySelector('veyra-picker')`), 3000), 'the picker opens (shields.startPicker)');
await news.key('Escape', 'Escape', 27);
check(await until(() => news.js(`!document.querySelector('veyra-picker')`), 2000), 'Esc closes the picker');

// 3b. Hover, click, wider, narrower, preview, hide.
await side.q('shields.startPicker', { tabId: startTab.tabId });
check(await until(() => news.js(`!!document.querySelector('veyra-picker')`), 3000), 'the picker opens again');
await news.mouse('mouseMoved', box.x, box.y);
await sleep(150);
await shot(news, '03-picker-hover');
await news.mouse('mousePressed', box.x, box.y);
await news.mouse('mouseReleased', box.x, box.y);
await sleep(150);
check((await visible(news, 'veyra-inner')) === true, 'selecting does not hide yet');
// Focus: textarea -> close (x) -> Wider -> Narrower -> Preview -> Cancel -> Hide.
await news.key('Tab', 'Tab', 9);
await news.key('Tab', 'Tab', 9); // Wider
await news.key('Enter', 'Enter', 13); // Wider: the .veyra-box
await news.key('Enter', 'Enter', 13); // Wider again: section.veyra-section
await news.key('Tab', 'Tab', 9); // Narrower
await news.key('Enter', 'Enter', 13); // back to .veyra-box
await news.key('Tab', 'Tab', 9); // Preview
await news.key(' ', 'Space', 32, ' ');
await sleep(150);
check((await visible(news, 'promo')) === false, 'Preview hides the selection for now');
check((await visible(news, 'veyra-section')) === true, 'Wider then Narrower selected the box, not its section');
await shot(news, '04-picker-preview');
await news.key('p', 'KeyP', 80, 'p'); // preview off
await sleep(100);
check((await visible(news, 'promo')) === true, 'Preview off shows it again');
await news.key('Tab', 'Tab', 9); // Cancel
await news.key('Tab', 'Tab', 9); // Hide
await news.key('Enter', 'Enter', 13);
check(await until(async () => (await visible(news, 'promo')) === false, 3000), 'Hide hides the element');
check(await news.js(`!document.querySelector('veyra-picker')`), 'the picker closed after Hide');
const after = await news.js('JSON.stringify(window.pageEvents)');
check(after === before, 'the page saw none of the picker\'s mouse and key events', `${before} -> ${after}`);
rules = await side.q('shields.getRules');
const picked = rules.pickerRules.find((p) => p.site === 'news.shields.test');
check(!!picked && (picked.selector === '#promo' || picked.selector.includes('veyra-box')), 'the site rule was saved', JSON.stringify(rules.pickerRules));
await shot(news, '05-picker-hidden');

// The rule applies after a reload.
await news.send('Page.reload', { ignoreCache: true });
await sleep(500);
await until(() => news.js('document.readyState === "complete"'), 10000);
await sleep(500);
check((await visible(news, 'promo')) === false, 'the picked rule hides it after a reload');

// ---------------------------------------------------------------- 4. undo from Settings > Shields
await settings.send('Page.reload');
await until(() => settings.js(`!!document.getElementById('shields-hidden')`), 10000);
const listed = await settings.js(`document.body.innerText.includes(${JSON.stringify(picked?.selector ?? '?')})`);
check(listed, 'Settings > Shields lists the hidden element under its site');
await settings.js(`document.getElementById('shields-hidden').scrollIntoView()`);
await shot(settings, '06-hidden-elements');
await settings.js(`(() => { const b = [...document.querySelectorAll('button')].find((b) => b.textContent.trim() === 'Undo'); if (b) b.click(); })()`);
check(await until(async () => (await side.q('shields.getRules')).pickerRules.length === 0, 3000), 'Undo removes the rule');
check(await until(async () => (await visible(news, 'promo')) === true, 3000), 'Undo shows the element again in the open tab');

// ---------------------------------------------------------------- 5. mutation timing on a heavy page
await news.js('window.stress()');
await side.q('shields.testPerf', { tabId: startTab.tabId });
await sleep(400);
const perf = JSON.parse((await side.q('shields.testPerf', { tabId: startTab.tabId })).perf || '{}');
info(`agent timing: ${JSON.stringify(perf)}`);
check(typeof perf.batches === 'number' && perf.batches > 0, 'the agent reports its mutation batches');
check((await visible(news, 'news')) === true && (await news.js(`[...document.querySelectorAll('#dynamic .card')].every((e) => getComputedStyle(e).display === 'none')`)),
  'every "Sponsored" card added under load is hidden');

for (const c of [news, settings, side]) c.close();
server.close();
console.log(failed ? `RESULT FAIL (${failed})` : 'RESULT PASS');
process.exit(failed ? 1 : 0);
