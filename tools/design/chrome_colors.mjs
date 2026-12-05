// The colors the sidebar reports to the native window (frame.colors), for every finish in the light and the dark
// theme, in a normal and in a private window (tools/design/shots.ps1 -Script chrome_colors.mjs):
//   node chrome_colors.mjs <cdp port> <demo base url> <out dir> <tag>
// These are the values of the native tables that the window paints before the sidebar has reported: kLightBg,
// kDarkBg, kPrivate* and kFinishBgs in app/core/veyra_window_frame.cc, and the expectations of
// app/core/window_selftest.cc. Run this after changing --bg, --text-primary, private.css or a finish's --fx-bg-top
// or grain in ui/public/finish.css, and copy the printed values. The measurement is the code of
// ui/src/lib/panel.ts (startFrameColors) run in the sidebar itself: the computed background of <body> mixed with
// the mean gray of the finish's grain layer, and the computed text color. "matte-plain" is Matte with grain and
// tint at 0, i.e. the theme's own --bg (the constants kLightBg / kDarkBg and the theme checks of the self-test).
// "card" is --surface and --border-strong over it: the find bar's native frame (app/core/find_bar.cc) and the
// palette window's first paint (app/core/palette_window.cc).
import { mkdirSync, writeFileSync } from 'node:fs';

const [port, , outDir, tag = 'chrome-colors'] = process.argv.slice(2);
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const targets = async () => (await fetch(`http://127.0.0.1:${port}/json/list`)).json();

async function open(find, ms = 15000) {
  for (let waited = 0; waited < ms; waited += 200) {
    try {
      const t = (await targets()).filter((x) => x.type === 'page').find(find);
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

// The same computation as ui/src/lib/panel.ts.
const MEASURE = `(() => {
  const ctx = document.createElement('canvas').getContext('2d', { willReadFrequently: true });
  const hex = (css, grain = 0) => {
    ctx.clearRect(0, 0, 1, 1);
    ctx.fillStyle = css;
    ctx.fillRect(0, 0, 1, 1);
    ctx.globalAlpha = Math.min(0.3, Math.max(0, grain));
    ctx.fillStyle = '#808080';
    ctx.fillRect(0, 0, 1, 1);
    ctx.globalAlpha = 1;
    const [r, g, b] = ctx.getImageData(0, 0, 1, 1).data;
    return '#' + [r, g, b].map((n) => (n ?? 0).toString(16).padStart(2, '0')).join('');
  };
  const style = getComputedStyle(document.body);
  const grain = getComputedStyle(document.body, '::after').content === 'none' ? 0 : parseFloat(style.getPropertyValue('--fx-grain')) || 0;
  const root = document.documentElement;
  // The card of the find bar and of the command palette: --surface, and --border-strong drawn over it.
  const probe = document.body.appendChild(document.createElement('i'));
  probe.style.cssText = 'background: var(--surface); color: var(--border-strong)';
  const ps = getComputedStyle(probe);
  const surface = hex(ps.backgroundColor);
  ctx.fillStyle = ps.backgroundColor;
  ctx.fillRect(0, 0, 1, 1);
  ctx.fillStyle = ps.color;
  ctx.fillRect(0, 0, 1, 1);
  const edge = '#' + [...ctx.getImageData(0, 0, 1, 1).data].slice(0, 3).map((n) => n.toString(16).padStart(2, '0')).join('');
  probe.remove();
  return { background: hex(style.backgroundColor, grain), text: hex(style.color), grain, surface, edge,
           finish: root.dataset.finish || '', scheme: getComputedStyle(root).colorScheme, private: root.hasAttribute('data-private') };
})()`;

const FINISHES = ['matte-plain', 'matte', 'glossy', 'frosted', 'satin', 'paper', 'aurora'];
const main = await open((t) => t.url.startsWith('veyra://ui/'));
const before = new Set((await targets()).map((t) => t.id));
await main.bridge('window.newPrivate', {});
await sleep(2500);
const priv = await open((t) => !before.has(t.id) && t.url.startsWith('veyra://ui/'));

const rows = [];
for (const name of FINISHES) {
  const finish = name === 'matte-plain' ? 'matte' : name;
  await main.bridge('settings.set', { key: 'appearance.finish', value: finish });
  for (const key of ['appearance.matte.grain', 'appearance.matte.tint']) {
    if (name === 'matte-plain') await main.bridge('settings.set', { key, value: 0 });
    else await main.bridge('settings.reset', { key });
  }
  for (const theme of ['light', 'dark']) {
    await main.bridge('settings.set', { key: 'appearance.theme', value: theme });
    // The finish's style sheet loads and the parameters reach both windows on their own time: two equal readings.
    let a = null;
    let b = null;
    for (let i = 0; i < 40; i++) {
      await sleep(250);
      const now = [await main.js(MEASURE), await priv.js(MEASURE)];
      const ok = now.every((m) => m.finish === finish && m.scheme.includes(theme));
      if (ok && a && JSON.stringify(a) === JSON.stringify(now)) {
        b = now;
        break;
      }
      a = ok ? now : null;
    }
    if (!b) {
      console.log(`FAIL  ${name} ${theme}: did not settle`);
      continue;
    }
    rows.push({ finish: name, theme, normal: b[0], private: b[1] });
    if (name === 'matte-plain') console.log(`card         ${theme.padEnd(5)} normal ${b[0].surface} edge ${b[0].edge}   private ${b[1].surface} edge ${b[1].edge}`);
    console.log(`${name.padEnd(12)} ${theme.padEnd(5)} normal ${b[0].background} / ${b[0].text} (grain ${b[0].grain})   private ${b[1].background} / ${b[1].text} (grain ${b[1].grain})`);
  }
}
mkdirSync(outDir, { recursive: true });
writeFileSync(`${outDir}/${tag}.json`, JSON.stringify(rows, null, 1));
await priv.bridge('window.close', {});
priv.close();
main.close();
