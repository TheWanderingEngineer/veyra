// Color palettes (THM-014) end to end, for tests/design/palette_e2e.ps1 (Windows) and palette_e2e_mac.sh:
//   node palette_cdp.mjs <port> <win|mac> <browserPid> [shotsDir]
// Drives a Veyra test build over its test-only CDP port (bridge commands from the sidebar page, never OS input).
// The palette strings are made by the settings page's own code (ui/src/lib/palette.ts, transpiled here), so the test
// stores exactly what the page would. For presets, a custom accent, a custom 3-stop gradient and a pale custom
// accent (moved for contrast), in the light and dark theme and across finishes, it checks:
//   - the browser accepts the string (settings.set) and refuses a forged one;
//   - the sidebar follows live (its <html> data-fx-pal and its computed accent);
//   - a veyra:// page paints its FIRST frame in the palette: a script registered with
//     Page.addScriptToEvaluateOnNewDocument reads the accent at the first animation frame (no Indigo first, then the
//     palette), and the served HTML already carries the attributes and links palette.css;
//   - the gradient reaches accent fills only when it is on, the default palette leaves tokens.css alone.
// Screenshots (when a folder is given): every preset in both themes on veyra://settings/#appearance, the window
// with a gradient palette (Windows: PrintWindow, via tests/tabs/tabsplus_shot.ps1).
// Prints "PASS|FAIL <what>" / "INFO" lines; exits 1 on any failure.
import { mkdirSync, readFileSync, writeFileSync } from 'node:fs';
import { createRequire } from 'node:module';
import { execFileSync } from 'node:child_process';
import { dirname, join } from 'node:path';
import { fileURLToPath } from 'node:url';

const [port, platform, browserPid, shotsDir] = process.argv.slice(2);
const mac = platform === 'mac';
const here = dirname(fileURLToPath(import.meta.url));
const root = join(here, '..', '..');
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
let failed = 0;
const check = (ok, what, detail = '') => {
  console.log(`${ok ? 'PASS' : 'FAIL'}  ${what}${detail ? ` (${detail})` : ''}`);
  if (!ok) failed++;
  return ok;
};
const info = (what) => console.log(`INFO  ${what}`);
if (shotsDir) mkdirSync(shotsDir, { recursive: true });

// ---------------------------------------------------------------- the settings page's palette code
const ts = createRequire(join(root, 'ui', 'package.json'))('typescript');
// It imports './themes' (THM-007): given as a data URL too (a data: URL module cannot resolve a path).
const tsJs = (file) =>
  ts.transpileModule(readFileSync(join(root, 'ui', 'src', 'lib', file), 'utf8'), { compilerOptions: { module: ts.ModuleKind.ESNext, target: ts.ScriptTarget.ES2022 } }).outputText;
const js = tsJs('palette.ts').replace("from './themes';", () => `from 'data:text/javascript;base64,${Buffer.from(tsJs('themes.ts')).toString('base64')}';`);
const P = await import(`data:text/javascript;base64,${Buffer.from(js).toString('base64')}`);

// ---------------------------------------------------------------- CDP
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
  const listeners = [];
  ws.onmessage = (m) => {
    const msg = JSON.parse(m.data);
    if (msg.method) for (const l of listeners) l(msg);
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
  return { ws, send, js, on: (fn) => listeners.push(fn) };
}
const until = async (fn, ms = 6000) => {
  for (let waited = 0; waited < ms; waited += 100) {
    try {
      const v = await fn();
      if (v) return v;
    } catch {
      /* Navigating. */
    }
    await sleep(100);
  }
  return false;
};

let sidebarTarget;
for (let i = 0; i < 150 && !sidebarTarget; i++) {
  sidebarTarget = (await targets()).find((x) => x.type === 'page' && x.url.startsWith('veyra://ui/'));
  if (!sidebarTarget) await sleep(300);
}
if (!sidebarTarget) {
  console.log('FAIL  sidebar target');
  process.exit(1);
}
const sb = await connect(sidebarTarget);
const call = (cmd, args = {}) =>
  sb.js(`new Promise((res) => window.cefQuery({ request: JSON.stringify({ v: 1, cmd: ${JSON.stringify(cmd)}, args: ${JSON.stringify(args)} }),
    persistent: false, onSuccess: (r) => { try { res(JSON.parse(r)); } catch { res(r); } }, onFailure: (c, m) => res({ error: c, message: m }) }))`);
await until(async () => typeof (await call('settings.getTheme')) === 'object', 15000);
const set = (key, value) => call('settings.set', { key, value });

// The accent (and the accent image) as the document resolves them: a probe element.
const PROBE = `(() => { const p = document.createElement('i');
  p.style.cssText = 'position:absolute;color:var(--accent);background-image:var(--accent-image,none);border-top:1px solid var(--bg)';
  document.documentElement.append(p); const cs = getComputedStyle(p);
  const r = { accent: cs.color, image: cs.backgroundImage, bg: cs.borderTopColor, pal: document.documentElement.getAttribute('data-fx-pal'),
    finish: document.documentElement.dataset.finish || '', theme: matchMedia('(prefers-color-scheme: dark)').matches ? 'dark' : 'light' };
  p.remove(); return r; })()`;
const rgb = (hex) => `rgb(${parseInt(hex.slice(1, 3), 16)}, ${parseInt(hex.slice(3, 5), 16)}, ${parseInt(hex.slice(5, 7), 16)})`;
const DEFAULT = { light: rgb('#4b3fd1'), dark: rgb('#a49bff') };

// ---------------------------------------------------------------- a page tab with the first-frame probe
await call('nav.go', { text: 'veyra://history/' });
let page = null;
await until(async () => {
  const t = (await targets()).find((x) => x.type === 'page' && x.url.startsWith('veyra://history'));
  if (t) page = await connect(t);
  return !!t;
}, 10000);
check(!!page, 'a veyra:// page is open');
await page.send('Page.enable');
await page.send('Page.addScriptToEvaluateOnNewDocument', {
  source: `if (location.protocol === 'veyra:') requestAnimationFrame(() => { window.__first = ${PROBE}; });`,
});
let visit = 0;
async function firstFrame(path = 'veyra://history/') {
  const url = `${path}?v=${++visit}`;
  await call('nav.go', { text: url });
  return until(async () => (await page.js(`location.search === '?v=${visit}' && window.__first`)) || null, 8000);
}

// ---------------------------------------------------------------- the palettes
const preset = (id) => P.presetSource(P.PRESETS.find((p) => p.id === id));
const CASES = [
  { name: 'Indigo (default)', src: preset('veyra') },
  { name: 'Ocean', src: preset('ocean') },
  { name: 'Graphite', src: preset('graphite') },
  { name: 'Aurora (gradient)', src: preset('aurora') },
  { name: 'Sunset (gradient)', src: preset('sunset') },
  { name: 'custom accent', src: P.customSource('#0d9488', { intensity: 70 }) },
  {
    name: 'custom 3-stop gradient',
    src: P.customSource('#e11d48', { stops: ['#e11d48', '#7c3aed', '#0ea5e9'], angle: 200, accentGradient: true, surfaceGradient: true, intensity: 80 }),
  },
  { name: 'pale custom accent (moved for AA)', src: P.customSource('#ffe066', { intensity: 50 }) },
];
const FINISHES = ['matte', 'glossy', 'frosted', 'satin', 'paper', 'aurora'];

const bad = await set('appearance.palette', 'pal=#000000;pad=#ffffff;la=#000000;da=#ffffff;x=1');
check(bad?.error === 400, `a forged palette string is refused (${bad?.message})`);
const inj = await set('appearance.palette', 'la=#000000;da=#ffffff;pal=#000000;pad=#ffffff;pbl=#ffffff" onload="x');
check(inj?.error === 400, 'markup in a palette value is refused');

let n = 0;
for (const c of CASES) {
  const spec = P.encodePalette(c.src);
  const { attrs, adjusted } = P.derivePalette(c.src);
  const stored = await set('appearance.palette', spec);
  check(stored?.value === spec, `${c.name}: stored (${spec.length} bytes)`);
  if (c.name.startsWith('pale')) check(adjusted.light, 'pale custom accent: the page would say it moved the color for contrast');
  for (const theme of ['light', 'dark']) {
    const finish = c.name.startsWith('custom 3') ? null : FINISHES[n++ % FINISHES.length];
    await set('appearance.theme', theme);
    for (const f of finish ? [finish] : FINISHES) {
      await set('appearance.finish', f);
      const want = spec ? rgb(theme === 'dark' ? attrs.pad : attrs.pal) : DEFAULT[theme];
      const live = await until(async () => {
        const s = await sb.js(PROBE);
        return s.accent === want && s.finish === f && s.pal === (spec ? attrs.pal : null) ? s : null;
      });
      check(!!live, `${c.name}, ${theme}, ${f}: the sidebar follows`, live ? live.accent : (await sb.js(PROBE)).accent);
      const first = await firstFrame();
      // macOS (Alloy tabs): prefers-color-scheme is the system's, not Veyra's theme (SetChromeColorScheme does not
      // reach them), so a page's first frame can be in the other scheme until theme.ts sets data-theme: either face
      // of the palette is right there, and the settled page must have the theme's.
      const faces = spec ? [attrs.pal, attrs.pad].map(rgb) : [DEFAULT.light, DEFAULT.dark];
      const firstOk = !!first && first.finish === f && (mac && first.theme !== theme ? faces.includes(first.accent) : first.accent === want && first.theme === theme);
      check(firstOk, `${c.name}, ${theme}, ${f}: a page's first frame is already in the palette`,
        first ? `${first.accent}, want ${want} (scheme ${first.theme})` : 'no frame');
      if (mac && first && first.theme !== theme) {
        const settled = await until(async () => (await page.js(PROBE)).accent === want, 3000);
        check(settled, `${c.name}, ${theme}, ${f}: macOS: the page settles in the theme's face (its first frame had the system's ${first.theme} scheme)`);
      }
      const gradient = !!spec && attrs.pgx === 1;
      if (first) check(/gradient/.test(first.image) === gradient, `${c.name}, ${theme}, ${f}: accent fills ${gradient ? 'take' : 'do not take'} the gradient`, first.image.slice(0, 60));
    }
  }
}

// The served HTML carries the attributes and the stylesheet (first paint without any script).
await set('appearance.palette', P.encodePalette(preset('aurora')));
// (The document's response body over CDP's Network domain: pages may not fetch veyra:// URLs themselves.)
await page.send('Network.enable');
let docId = null;
page.on((m) => {
  if (m.method === 'Network.responseReceived' && m.params.type === 'Document' && m.params.response.url.startsWith('veyra://history')) {
    docId = m.params.requestId;
  }
});
await firstFrame();
await until(async () => docId, 5000);
const body = docId ? await page.send('Network.getResponseBody', { requestId: docId }).catch(() => null) : null;
const html = body?.body || '';
check(/data-fx-pal="#0f766e"/.test(html) && /href="\/palette\.css"/.test(html), 'served HTML: data-fx-p* on <html> and palette.css linked', html.slice(0, 100));

// ---------------------------------------------------------------- screenshots
if (shotsDir) {
  await call('nav.go', { text: 'veyra://settings/#appearance' });
  await sleep(1200);
  const t = (await targets()).find((x) => x.type === 'page' && x.url.startsWith('veyra://settings'));
  const st = t ? await connect(t) : null;
  if (st) {
    await st.js(`document.getElementById('palette')?.scrollIntoView({ block: 'start' })`);
    await set('appearance.finish', 'matte');
    for (const theme of ['light', 'dark']) {
      await set('appearance.theme', theme);
      for (const p of P.PRESETS) {
        await set('appearance.palette', P.encodePalette(P.presetSource(p)));
        await sleep(450);
        const r = await st.send('Page.captureScreenshot', { format: 'png' });
        writeFileSync(join(shotsDir, `palette-${p.id}-${theme}.png`), Buffer.from(r.data, 'base64'));
      }
    }
    const custom = P.customSource('#e11d48', { stops: ['#e11d48', '#7c3aed', '#0ea5e9'], angle: 200, accentGradient: true, surfaceGradient: true, intensity: 80 });
    await set('appearance.palette', P.encodePalette(custom));
    await sleep(450);
    const r = await st.send('Page.captureScreenshot', { format: 'png' });
    writeFileSync(join(shotsDir, 'palette-custom-gradient-dark.png'), Buffer.from(r.data, 'base64'));
    if (!mac) {
      for (const [theme, f] of [['dark', 'glossy'], ['light', 'frosted']]) {
        await set('appearance.theme', theme);
        await set('appearance.finish', f);
        await sleep(700);
        try {
          execFileSync('powershell', ['-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', join(root, 'tests', 'tabs', 'tabsplus_shot.ps1'), browserPid,
            join(shotsDir, `palette-window-${theme}-${f}.png`)], { stdio: 'ignore' });
        } catch {
          info('window shot failed');
        }
      }
    }
    info(`screenshots in ${shotsDir}`);
  }
}

await set('appearance.palette', '');
const back = await until(async () => {
  const s = await sb.js(PROBE);
  return s.pal === null ? s : null;
});
check(!!back, 'back to the default: the sidebar drops every palette attribute');
console.log(failed ? `RESULT FAIL (${failed})` : 'RESULT PASS');
process.exit(failed ? 1 : 0);
