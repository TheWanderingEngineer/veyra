// Drives the sidebar footer of a Veyra test build over its test-only CDP port (TST-003) for
// tests/window/footer_e2e.ps1:  node footer_cdp.mjs <port> <shotsDir|""> <offline|online>
// offline: the browser runs with --veyra-test-network-offline (the network feature reports offline, the OS network
// state is never touched), so the sidebar shows the "Offline" pill (UI-042). At the default (264 px), a narrow
// (250 px) and the minimum (200 px) sidebar width and in the collapsed rail, the footer's visible parts (logo,
// profile button, Offline pill, Stash, ambient + mixer chevron, settings) must not overlap each other or leave the
// footer. Prints "PASS|FAIL <what>" lines and exits 1 on any failure.
import { mkdirSync, writeFileSync } from 'node:fs';

const [port, shotsDir, mode] = process.argv.slice(2);
const offline = mode === 'offline';
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
let failed = 0;
const check = (ok, what, detail = '') => {
  console.log(`${ok ? 'PASS' : 'FAIL'}  ${what}${detail ? ` (${detail})` : ''}`);
  if (!ok) failed++;
  return ok;
};

let target;
for (let i = 0; i < 150 && !target; i++) {
  try {
    const list = await (await fetch(`http://127.0.0.1:${port}/json/list`)).json();
    target = list.find((x) => x.type === 'page' && x.url.startsWith('veyra://ui/'));
  } catch {
    /* Not up yet. */
  }
  if (!target) await sleep(300);
}
if (!target) {
  console.log('FAIL  sidebar target');
  process.exit(1);
}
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
const until = async (expr, ms = 10000) => {
  for (let waited = 0; waited < ms; waited += 100) {
    try {
      if (await js(expr)) return true;
    } catch {
      /* Reloading. */
    }
    await sleep(100);
  }
  return false;
};
const bridge = (cmd, args = {}) =>
  js(`new Promise((res) => window.cefQuery({ request: JSON.stringify({ v: 1, cmd: ${JSON.stringify(cmd)}, args: ${JSON.stringify(args)} }),
    persistent: false, onSuccess: () => res(true), onFailure: (c, m) => res(c + ' ' + m) }))`);

check(await until(`${offline} === !!document.querySelector('.footer .offline')`), `pill ${offline ? 'shown' : 'absent'} (${mode})`);
check(await until(`!!document.querySelector('.footer [data-amb]:not([hidden])')`), 'ambient button shown');
check(await until(`!!document.querySelector('.footer .profile')`), 'profile button shown');

// The footer's visible parts, left to right (top to bottom in the rail).
const parts = () =>
  js(`(() => {
    const f = document.querySelector('.footer'), fr = f.getBoundingClientRect();
    const named = [['logo', f.querySelector(':scope > svg')], ['profile', f.querySelector('.profile')],
      ['offline', f.querySelector('.offline')], ...[...f.querySelectorAll('.actions > *')].map((e) =>
        [e.matches('[data-stash]') ? 'stash' : e.matches('.amb-x') ? 'mixer' : e.matches('[data-amb]') ? 'ambient' : 'settings', e])];
    const out = [];
    for (const [name, e] of named) {
      if (!e) continue;
      const r = e.getBoundingClientRect();
      if (r.width === 0 || r.height === 0 || getComputedStyle(e).display === 'none') continue;
      out.push({ name, l: r.left, r: r.right, t: r.top, b: r.bottom });
    }
    return { footer: { l: fr.left, r: fr.right, t: fr.top, b: fr.bottom }, parts: out,
      fit: f.querySelector('.offline')?.dataset.fit ?? '', word: f.querySelector('.offline .word')?.getBoundingClientRect().width ?? 0,
      width: innerWidth };
  })()`);

async function verify(label) {
  await sleep(700); // Resize, layout and the pill's ResizeObserver.
  const g = await parts();
  const overlaps = [];
  for (let i = 0; i < g.parts.length; i++) {
    for (let j = i + 1; j < g.parts.length; j++) {
      const a = g.parts[i], b = g.parts[j];
      // 0.5 px tolerance for subpixel edges.
      if (a.l < b.r - 0.5 && b.l < a.r - 0.5 && a.t < b.b - 0.5 && b.t < a.b - 0.5) overlaps.push(`${a.name}/${b.name}`);
    }
  }
  const outside = g.parts.filter((p) => p.l < g.footer.l - 0.5 || p.r > g.footer.r + 0.5).map((p) => p.name);
  const names = g.parts.map((p) => `${p.name}@${Math.round(p.l)}-${Math.round(p.r)}`).join(' ');
  check(overlaps.length === 0, `${label}: nothing overlaps`, overlaps.join(', ') || names);
  check(outside.length === 0, `${label}: everything inside the footer`, outside.join(', ') || `footer ${Math.round(g.footer.l)}-${Math.round(g.footer.r)}`);
  const pill = g.parts.find((p) => p.name === 'offline');
  if (offline) check(!!pill, `${label}: the pill is visible`, `fit ${g.fit}, word ${Math.round(g.word)} px`);
  else check(!pill, `${label}: no pill while online`);
  if (shotsDir) {
    mkdirSync(shotsDir, { recursive: true });
    const name = label.replace(/[^a-z0-9]+/gi, '-');
    const full = await send('Page.captureScreenshot', { format: 'png' });
    writeFileSync(`${shotsDir}/${name}.png`, Buffer.from(full.data, 'base64'));
    const pad = 6;
    const clip = { x: 0, y: Math.max(0, g.footer.t - pad), width: g.width, height: g.footer.b - g.footer.t + 2 * pad, scale: 3 };
    const zoom = await send('Page.captureScreenshot', { format: 'png', clip });
    writeFileSync(`${shotsDir}/${name}-footer.png`, Buffer.from(zoom.data, 'base64'));
  }
  return g;
}

const setWidth = (width) => bridge('sidebar.setWidth', { width });
check((await setWidth(264)) === true, `${mode}: width 264`);
const wide = await verify(`${mode} 264 default`);
if (offline) check(wide.fit === 'full' && wide.word > 20, 'offline 264: the full pill with the word', `fit ${wide.fit}`);
await setWidth(250);
await verify(`${mode} 250`);
await setWidth(200);
const narrow = await verify(`${mode} 200 minimum`);
if (offline) check(narrow.fit !== 'full', 'offline 200: the icon pill', `fit ${narrow.fit}`);
await setWidth(264);
check((await bridge('sidebar.setCollapsed', { collapsed: true })) === true, `${mode}: collapsed`);
await until(`document.documentElement.hasAttribute('data-rail')`);
await verify(`${mode} rail`);
await bridge('sidebar.setCollapsed', { collapsed: false });
await until(`!document.documentElement.hasAttribute('data-rail')`);
if (offline) {
  // Expanded again at the default width: the full pill again (the fit is re-measured on leaving the rail).
  const back = await verify('offline 264 after the rail');
  check(back.fit === 'full', 'offline 264 after the rail: the full pill again', `fit ${back.fit}`);
}

console.log(failed ? `FAIL  footer (${failed} failed)` : 'PASS  footer');
ws.close();
process.exit(failed ? 1 : 0);
