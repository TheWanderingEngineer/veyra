// First-run welcome (ONB-001) end to end, for tests/welcome/welcome_e2e.ps1 and welcome_e2e_mac.sh:
//   node welcome_cdp.mjs <port> <win|mac> <phase> [shotsDir]
// Phases (each a separate start of a Veyra test build; the wrapper passes --veyra-welcome-test where it says):
//   fresh     new profile, switch: the welcome page is the first window's tab; every step works (import panel,
//             light/dark and colors through the settings, Shields level, sync link, tips), keyboard reachable;
//             "Start browsing" marks it done and shows the new tab page.
//   again     the same profile restarted, switch: no welcome; Settings → About / the command opens it on demand.
//   plain     another new profile WITHOUT the switch (what a profile from before this version looks like): none.
//   existing  that profile restarted WITH the switch (= an update to this version): still none.
// Prints "PASS|FAIL <what>" / "INFO" lines; exits 1 on any failure.
import { mkdirSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';

const [port, platform, phase, shotsDir] = process.argv.slice(2);
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
let failed = 0;
const check = (ok, what, detail = '') => {
  console.log(`${ok ? 'PASS' : 'FAIL'}  [${phase}] ${what}${detail ? ` (${detail})` : ''}`);
  if (!ok) failed++;
  return ok;
};

async function targets() {
  try {
    return await (await fetch(`http://127.0.0.1:${port}/json/list`)).json();
  } catch {
    return [];
  }
}
async function connect(target) {
  const ws = new WebSocket(target.webSocketDebuggerUrl);
  await new Promise((res, rej) => ((ws.onopen = res), (ws.onerror = rej)));
  let seq = 0;
  const pending = new Map();
  ws.onmessage = (m) => {
    const msg = JSON.parse(m.data);
    if (msg.id && pending.has(msg.id)) {
      const p = pending.get(msg.id);
      pending.delete(msg.id);
      msg.error ? p.rej(new Error(JSON.stringify(msg.error))) : p.res(msg.result);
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
    if (r.exceptionDetails) throw new Error(JSON.stringify(r.exceptionDetails).slice(0, 300));
    return r.result.value;
  };
  return { send, js, close: () => ws.close() };
}
const until = async (fn, ms = 8000, step = 60) => {
  for (let waited = 0; waited < ms; waited += step) {
    try {
      const v = await fn();
      if (v) return v;
    } catch {
      /* Not yet. */
    }
    await sleep(step);
  }
  return false;
};
const queryJs = (cmd, args) => `new Promise((res) => window.cefQuery({ request: JSON.stringify({ v: 1, cmd: ${JSON.stringify(cmd)}, args: ${JSON.stringify(args)} }),
    persistent: false, onSuccess: (r) => { try { res(JSON.parse(r)); } catch { res(r); } }, onFailure: (c, m) => res({ error: c, message: m }) }))`;

const sbT = await until(async () => (await targets()).find((x) => x.type === 'page' && x.url.startsWith('veyra://ui/')), 45000, 300);
if (!sbT) {
  console.log('FAIL  sidebar target');
  process.exit(1);
}
const sb = await connect(sbT);
const sbCall = (cmd, args = {}) => sb.js(queryJs(cmd, args));
await until(async () => typeof (await sbCall('settings.getTheme')) === 'object', 15000, 200);
const welcomeTarget = () => until(async () => (await targets()).find((x) => x.type === 'page' && x.url.startsWith('veyra://welcome/')), 6000, 100);
const shot = async (o, name) => {
  if (!shotsDir) return;
  mkdirSync(shotsDir, { recursive: true });
  writeFileSync(join(shotsDir, `welcome_${name}_${platform}.png`), Buffer.from((await o.send('Page.captureScreenshot', { format: 'png' })).data, 'base64'));
};

if (phase === 'fresh') {
  const t = await welcomeTarget();
  check(!!t, 'a new profile opens the welcome page in its first window');
  const tabs = (await targets()).filter((x) => x.type === 'page' && !x.url.startsWith('veyra://ui/') && !x.url.startsWith('devtools'));
  check(tabs.length === 1, 'it replaces the start page (no extra tab)', tabs.map((x) => x.url).join(', '));
  if (t) {
    const w = await connect(t);
    const h1 = () => w.js("document.querySelector('h1')?.textContent ?? ''");
    const click = (text) => w.js(`(() => { const b = [...document.querySelectorAll('button')].find((x) => x.textContent.trim() === ${JSON.stringify(text)}); if (!b) return false; b.click(); return true; })()`);
    await until(async () => (await h1()) === 'Welcome to Veyra', 10000);
    check((await h1()) === 'Welcome to Veyra', 'step 1: welcome');
    await shot(w, 'start');
    // Keyboard: Tab reaches the main action.
    let reached = false;
    for (let i = 0; i < 12 && !reached; i++) {
      await w.send('Input.dispatchKeyEvent', { type: 'rawKeyDown', windowsVirtualKeyCode: 9, key: 'Tab', code: 'Tab' });
      await w.send('Input.dispatchKeyEvent', { type: 'keyUp', windowsVirtualKeyCode: 9, key: 'Tab', code: 'Tab' });
      reached = await w.js("document.activeElement?.textContent?.trim() === 'Get started'");
    }
    check(reached, 'Get started is reachable with Tab');
    await w.send('Input.dispatchKeyEvent', { type: 'rawKeyDown', windowsVirtualKeyCode: 13, key: 'Enter', code: 'Enter' });
    await w.send('Input.dispatchKeyEvent', { type: 'char', text: '\r', key: 'Enter' });
    await w.send('Input.dispatchKeyEvent', { type: 'keyUp', windowsVirtualKeyCode: 13, key: 'Enter', code: 'Enter' });
    check(!!(await until(async () => (await h1()) === 'Bring your things over', 4000)), 'step 2: import (Enter on Get started)');
    const empty = await until(() => w.js("document.querySelector('.imp')?.textContent.includes('No Chrome, Edge or Brave profile')"), 8000);
    check(!!empty, 'the import panel loads (lazily) and says when there is nothing to import');
    check(await w.js("[...document.querySelectorAll('.imp button')].some((b) => b.textContent.trim() === 'Show me how')"), 'the passwords guide is offered');
    await click('Next');
    check(!!(await until(async () => (await h1()) === 'Pick a look', 3000)), 'step 3: theme');
    const swatches = await w.js("document.querySelectorAll('.theme').length");
    check(swatches >= 6, 'six or more themes, from the palette list', String(swatches));
    await w.js("[...document.querySelectorAll('.vc-seg label')].find((l) => l.textContent.trim() === 'Dark').querySelector('input').click()");
    check(!!(await until(async () => (await sbCall('settings.getTheme')).theme === 'dark', 4000)), 'Dark goes through the settings');
    check(!!(await until(() => w.js("document.documentElement.dataset.theme === 'dark'"), 4000)), 'the page follows at once');
    await w.js("[...document.querySelectorAll('.theme')].find((b) => b.textContent.trim() === 'Ocean').click()");
    const all = await until(async () => {
      const a = await sbCall('settings.getAll');
      return JSON.stringify(a).includes('id=ocean') ? a : false;
    }, 4000);
    check(!!all, 'a color theme sets the palette');
    check(await w.js("document.querySelector('.theme.on')?.textContent.trim() === 'Ocean'"), 'the chosen theme is marked');
    await shot(w, 'theme');
    await click('Next');
    check(!!(await until(async () => (await h1()) === 'Private by default', 3000)), 'step 4: privacy at a glance');
    const text = await w.js("document.querySelector('.facts').textContent");
    check(/Secure DNS/.test(text) && /no usage data/.test(text), 'Shields, secure DNS and what is sent are shown');
    await w.js("[...document.querySelectorAll('.vc-seg label')].find((l) => l.textContent.trim() === 'Strict').querySelector('input').click()");
    check(!!(await until(async () => (await sbCall('shields.getSettings')).level === 'aggressive', 4000)), 'Strict sets the Shields level');
    await click('Next');
    check(!!(await until(async () => (await h1()) === 'Your devices, in sync', 3000)), 'step 5: sync');
    await click('Next');
    check(!!(await until(async () => (await h1()) === 'A few things worth knowing', 3000)), 'step 6: tips');
    const tips = await w.js("[...document.querySelectorAll('.tips dt')].map((d) => d.textContent)");
    check(tips.length === 5 && tips.includes('Quick Wheel') && tips.includes('Command palette'), 'the tips', tips.join(', '));
    await shot(w, 'tips');
    await click('Start browsing').catch(() => {}); // The page navigates away.
    check(!!(await until(async () => (await targets()).some((x) => x.url.startsWith('veyra://newtab/')) && !(await targets()).some((x) => x.url.startsWith('veyra://welcome/')), 5000)), 'Start browsing shows the new tab page');
    w.close();
  }
} else if (phase === 'again') {
  await sleep(2500);
  check(!(await targets()).some((x) => x.url.startsWith('veyra://welcome/')), 'never shown again after it was done');
  await sbCall('commands.run', { id: 'welcome.open' });
  const t = await welcomeTarget();
  check(!!t, '"Show the welcome tour" opens it on demand');
  if (t) {
    const w = await connect(t);
    await until(() => w.js("document.querySelector('h1')?.textContent === 'Welcome to Veyra'"), 8000);
    await w.js("[...document.querySelectorAll('button')].find((b) => b.textContent.trim() === 'Skip all').click()").catch(() => {}); // The page navigates away: the reply may not come.
    check(!!(await until(async () => !(await targets()).some((x) => x.url.startsWith('veyra://welcome/')), 5000)), 'Skip all leaves it');
    w.close();
  }
} else {
  await sleep(3000);
  check(!(await targets()).some((x) => x.url.startsWith('veyra://welcome/')), phase === 'plain' ? 'no welcome without the test switch' : 'no welcome for a profile that existed before');
}

sb.close();
console.log(failed ? `FAILED ${failed}` : 'ALL PASSED');
process.exit(failed ? 1 : 0);
