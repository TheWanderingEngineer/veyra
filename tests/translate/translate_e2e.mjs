// Veyra Translation end to end (TRN-001..TRN-011), driven over the test-only CDP port by translate_e2e.ps1 (Windows)
// and translate_e2e_mac.sh:
//   node translate_e2e.mjs <cdp port> <server base url> <server log> <out dir>
// 1. Downloads the ar<->en language files from the feed (the browser runs with --veyra-update-feed=<feed>).
// 2. Quick translate: double-clicks an Arabic word on the Arabic fixture (trusted input through CDP, inside the
//    browser only) and reads the bubble from its closed shadow root (DOM.getDocument with pierce): the word's
//    meaning in its sentence, the whole sentence, the engine badge. The same for an English word ("bank").
// 3. Page translation: Arabic page -> English and English page -> Arabic (lang/dir, links kept, code and
//    translate="no" untouched, the part below the fold only after scrolling), then "Show original" restores the
//    exact DOM. Prints the quality samples (5 sentences each way) and the timings.
// 4. AI provider against the loopback mocks: Anthropic (--veyra-translate-anthropic-url-test) with a test key in
//    the keystore, then an OpenAI-compatible server without a key; checks what was sent.
// Prints PASS/FAIL lines and RESULT; exit code 1 on any failure.
import { mkdirSync, readFileSync, writeFileSync } from 'node:fs';
import { createRequire } from 'node:module';
import { dirname, join } from 'node:path';
import { fileURLToPath } from 'node:url';

const [port, base, serverLog, outDir] = process.argv.slice(2);
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
mkdirSync(outDir, { recursive: true });
const TEST_KEY = 'sk-test-veyra-translate-0000';
// Palette strings as the settings page writes them (ui/src/lib/palette.ts, transpiled with ui's typescript).
const uiDir = join(dirname(fileURLToPath(import.meta.url)), '..', '..', 'ui');
const ts = createRequire(join(uiDir, 'package.json'))('typescript');
// palette.ts imports './themes' (THM-007): given as a data URL too (a data: URL module cannot resolve a path).
const tsJs = (file) =>
  ts.transpileModule(readFileSync(join(uiDir, 'src', 'lib', file), 'utf8'), { compilerOptions: { module: ts.ModuleKind.ESNext, target: ts.ScriptTarget.ES2022 } }).outputText;
const palJs = tsJs('palette.ts').replace("from './themes';", () => `from 'data:text/javascript;base64,${Buffer.from(tsJs('themes.ts')).toString('base64')}';`);
const PAL = await import(`data:text/javascript;base64,${Buffer.from(palJs).toString('base64')}`);
const PALETTES = Object.fromEntries(PAL.PRESETS.map((p) => [p.id, PAL.encodePalette(PAL.presetSource(p))]));

let failures = 0;
const check = (ok, what) => {
  if (!ok) failures++;
  console.log(`${ok ? 'PASS' : 'FAIL'}  ${what}`);
  return ok;
};
const info = (s) => console.log(`INFO  ${s}`);

async function open(find, ms = 20000) {
  for (let waited = 0; waited < ms; waited += 200) {
    try {
      const list = await (await fetch(`http://127.0.0.1:${port}/json/list`)).json();
      const t = list.filter((x) => x.type === 'page').find(find);
      if (t) {
        const ws = new WebSocket(t.webSocketDebuggerUrl);
        await new Promise((res, rej) => ((ws.onopen = res), (ws.onerror = rej)));
        let seq = 0;
        const pending = new Map();
        ws.onclose = () => {
          // The target went away (tab closed, renderer or browser crashed): fail what waits on it.
          for (const p of pending.values()) p.rej(new Error(`connection to ${t.url} closed`));
          pending.clear();
        };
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
            persistent: false, onSuccess: (r) => { try { res(JSON.parse(r)); } catch { res(r || true); } }, onFailure: (c, m) => res({ error: c, message: m }) }))`);
        return { send, js, bridge, close: () => ws.close(), url: t.url };
      }
    } catch {
      /* Not up yet. */
    }
    await sleep(200);
  }
  throw new Error('target not found');
}

async function until(fn, ms = 20000, step = 100) {
  for (let waited = 0; waited < ms; waited += step) {
    let v = null;
    try {
      v = await fn();
    } catch {}
    if (v) return v;
    await sleep(step);
  }
  return null;
}

const AR = /[؀-ۿ]/;
const LATIN = /[A-Za-z]/;
const serverLines = () => readFileSync(serverLog, 'utf8').split('\n').filter(Boolean).map((l) => JSON.parse(l));

const sidebar = await open((t) => t.url.startsWith('veyra://ui/'));
const tabIds = () => sidebar.js(`[...document.querySelectorAll('[data-key^="t"]')].map((e) => Number(e.dataset.key.slice(1)))`);

async function openTab(url) {
  const before = new Set(await tabIds());
  await sidebar.bridge('tabs.new', { url });
  const id = await until(async () => (await tabIds()).find((x) => !before.has(x)), 10000);
  const page = await open((t) => t.url === url);
  await until(() => page.js('document.readyState === "complete"'), 15000);
  await sleep(900); // the page script's language sample (load + 600 ms)
  return { id, page };
}

// The bubble, read from its closed shadow root: {state, ms, text per class}.
async function bubble(page) {
  const { root } = await page.send('DOM.getDocument', { depth: -1, pierce: true });
  let host = null;
  const find = (n) => {
    if (host) return;
    if (n.localName === 'veyra-translate') host = n;
    for (const c of n.children || []) find(c);
    for (const c of n.shadowRoots || []) find(c);
  };
  find(root);
  if (!host || !host.shadowRoots?.length) return null;
  const attrs = (n) => {
    const a = {};
    for (let i = 0; i < (n.attributes || []).length; i += 2) a[n.attributes[i]] = n.attributes[i + 1];
    return a;
  };
  const text = (n) => (n.nodeType === 3 ? n.nodeValue : (n.children || []).map(text).join(''));
  const out = { state: '', ms: 0, byClass: {} };
  const walk = (n) => {
    if (n.nodeType === 1) {
      const a = attrs(n);
      if (a['data-state']) {
        out.state = a['data-state'];
        out.ms = Number(a['data-ms'] || 0);
        out.card = { cls: a.class || '', style: a.style || '', finish: a['data-finish'] || '' };
      }
      for (const cls of (a.class || '').split(/\s+/).filter(Boolean)) (out.byClass[cls] ??= []).push(text(n));
      if (n.localName === 'mark') (out.byClass.mark ??= []).push(text(n));
    }
    for (const c of n.children || []) walk(c);
  };
  walk(host.shadowRoots[0]);
  return out;
}

async function doubleClickWord(page, selector, word) {
  const r = await page.js(`(() => {
    const p = document.querySelector(${JSON.stringify(selector)});
    const t = p.firstChild; const i = t.data.indexOf(${JSON.stringify(word)});
    const range = document.createRange(); range.setStart(t, i); range.setEnd(t, i + ${word.length});
    const b = range.getBoundingClientRect(); return { x: b.left + b.width / 2, y: b.top + b.height / 2 };
  })()`);
  const ev = (type, clickCount) =>
    page.send('Input.dispatchMouseEvent', { type, x: r.x, y: r.y, button: 'left', buttons: type === 'mousePressed' ? 1 : 0, clickCount });
  await page.send('Input.dispatchMouseEvent', { type: 'mouseMoved', x: r.x, y: r.y });
  await ev('mousePressed', 1);
  await ev('mouseReleased', 1);
  await ev('mousePressed', 2);
  await ev('mouseReleased', 2);
  return page.js('String(getSelection())');
}

async function selectAndRead(page, selector, word, expectState = 'done') {
  await page.send('Input.dispatchMouseEvent', { type: 'mousePressed', x: 5, y: 5, button: 'left', buttons: 1, clickCount: 1 });
  await page.send('Input.dispatchMouseEvent', { type: 'mouseReleased', x: 5, y: 5, button: 'left', clickCount: 1 });
  await sleep(150);
  const t0 = Date.now();
  const selected = await doubleClickWord(page, selector, word);
  const b = await until(async () => {
    const x = await bubble(page);
    return x && (x.state === expectState || x.state === 'error' || x.state === 'models') ? x : null;
  }, 30000, 50);
  return { selected, b, wall: Date.now() - t0 };
}

const shot = async (page, name) => {
  const r = await page.send('Page.captureScreenshot', { format: 'png' });
  writeFileSync(`${outDir}/translate-${name}.png`, Buffer.from(r.data, 'base64'));
};

// ------------------------------------------------------------------------------------------------- 1. models

const cfg = await sidebar.bridge('translate.getConfig');
check(cfg?.config?.selection?.from === 'en' && cfg?.config?.selection?.to === 'ar' && cfg?.config?.page?.target === 'ar',
  'defaults: selections en <-> ar, pages into Arabic');
check(cfg?.config?.engines?.ai?.enabled === false, 'the AI provider is off by default');
check(cfg?.models?.available === true, 'language files available from the feed');
let t0 = Date.now();
for (const id of ['aren', 'enar']) await sidebar.bridge('translate.downloadModel', { id });
const progress = [];
const ready = await until(async () => {
  const m = await sidebar.bridge('translate.models');
  const pairs = m.pairs.filter((p) => p.id === 'aren' || p.id === 'enar');
  progress.push(pairs.map((p) => `${p.id}:${p.state}:${Math.round((100 * p.received) / p.bytes)}%`).join(' '));
  return pairs.length === 2 && pairs.every((p) => p.state === 'ready') && m.engine.state === 'ready' ? m : null;
}, 600000, 500);
check(!!ready, `ar->en and en->ar downloaded and verified in ${((Date.now() - t0) / 1000).toFixed(1)} s`);
info(`download progress samples: ${[...new Set(progress)].slice(0, 6).join(' | ')}`);
const bad = await sidebar.bridge('translate.downloadModel', { id: 'xxyy' });
check(bad?.error === 400, 'an unknown language pair is refused');

// ------------------------------------------------------------------------------------------------- 2. bubble

const ar = await openTab(`${base}fixtures/ar.html`);
let r = await selectAndRead(ar.page, '#sel', 'الخبز');
info(`selected "${r.selected}", bubble ${r.b?.state} in ${r.b?.ms} ms (wall ${r.wall} ms incl. 250 ms delay)`);
check(r.b?.state === 'done', 'Arabic word: the bubble shows a translation');
const mean = r.b?.byClass.mean?.[0] || '';
const tr = r.b?.byClass.tr?.[0] || '';
info(`word "${r.b?.byClass.src?.[0]}" -> "${mean}"; alternatives ${JSON.stringify(r.b?.byClass.alt || [])}`);
info(`sentence -> "${tr}"; marked ${JSON.stringify(r.b?.byClass.mark || [])}`);
check(r.b?.byClass.src?.[0] === 'الخبز' && LATIN.test(mean) && !AR.test(mean), 'the word\'s meaning in context is English');
check(/bread/i.test(mean), `the meaning of الخبز in its sentence is "bread" (${mean})`);
check(LATIN.test(tr) && tr.length > 30, 'the whole sentence is translated too');
check((r.b?.byClass.mark || []).some((m) => /bread/i.test(m)), 'the word is marked in the translated sentence');
check(/device/i.test((r.b?.byClass.badge || []).join(' ')), 'engine badge: on device');
const selAfter = await ar.page.js('String(getSelection())');
check(String(selAfter).trim() === 'الخبز', 'the selection is kept while the bubble shows');
check(await ar.page.js('document.activeElement === document.body || document.activeElement === null'), 'the bubble took no focus');
await sleep(300); // the card's fade-in
await shot(ar.page, 'bubble-ar');
const bubbleMs = [r.b?.ms];
check(['Copy', 'Listen', 'Translate page'].every((b) => (r.b?.byClass.btn || []).includes(b)), `bubble buttons: ${JSON.stringify(r.b?.byClass.btn || [])}`);

r = await selectAndRead(ar.page, '#en', 'bank');
const meanEn = r.b?.byClass.mean?.[0] || '';
info(`"bank" in "${'the bank raised its interest rates'}" -> "${meanEn}"; sentence "${r.b?.byClass.tr?.[0]}" (${r.b?.ms} ms)`);
check(r.b?.state === 'done' && AR.test(meanEn), 'English word on the same page: translated into Arabic (both ways)');
check(/بنك|مصرف|البنك|المصرف/.test(meanEn), `"bank" means the financial bank in its sentence (${meanEn})`);
await sleep(300);
await shot(ar.page, 'bubble-en');
bubbleMs.push(r.b?.ms);
for (let i = 0; i < 3; i++) {
  r = await selectAndRead(ar.page, `#q${i + 1}`, ['السوق', 'التعليم', 'الحكومة'][i]);
  bubbleMs.push(r.b?.ms);
}
info(`bubble times (browser, ms): ${bubbleMs.join(', ')}`);

// TRN-006 (0.2.9): the headline is the word's dictionary form, without clitics; the sentence keeps the in-context
// words marked. The owner's report: "understanding" -> "فهمك", "write" -> "والكتابة", "Quiet" -> "الهادئة".
const HEADWORDS = [
  ['understanding', (m) => !/ك$|كم$/.test(m), 'no "your" suffix'],
  ['write', (m) => !/^(و|ف)?(ال|لل|بال)/.test(m) && !/^و/.test(m), 'no و / ال'],
  ['Quiet', (m) => !/^ال/.test(m) && !/ة$/.test(m), 'masculine, indefinite'],
];
for (const [word, ok, what] of HEADWORDS) {
  r = await selectAndRead(ar.page, '#hw', word);
  const m = r.b?.byClass.mean?.[0] || '';
  info(`"${word}" -> headline "${m}", alternatives ${JSON.stringify(r.b?.byClass.alt || [])}, marked ${JSON.stringify(r.b?.byClass.mark || [])}`);
  check(r.b?.state === 'done' && AR.test(m) && ok(m), `"${word}": the headline is the dictionary form, ${what} (${m})`);
  check((r.b?.byClass.mark || []).length > 0 && AR.test(r.b?.byClass.tr?.[0] || ''), `"${word}": the sentence below keeps the in-context words marked`);
}
await sleep(300);
await shot(ar.page, 'bubble-headword');
r = await selectAndRead(ar.page, '#q1', 'والفواكه');
const fruit = r.b?.byClass.mean?.[0] || '';
info(`"والفواكه" -> headline "${fruit}", alternatives ${JSON.stringify(r.b?.byClass.alt || [])}`);
check(r.b?.state === 'done' && LATIN.test(fruit) && !/^(and|the|so)\b/i.test(fruit) && /fruit/i.test(fruit), `Arabic word with و + ال: the headline is the word alone (${fruit})`);

// The card follows Veyra's look: the theme, the palette's accent and card color, the finish.
const look = [
  ['dark', 'frosted', 'ocean'],
  ['light', 'paper', 'rose'],
  ['dark', 'glossy', 'aurora'],
];
for (const [theme, finish, palette] of look) {
  await sidebar.bridge('settings.set', { key: 'appearance.theme', value: theme });
  await sidebar.bridge('settings.set', { key: 'appearance.finish', value: finish });
  await sidebar.bridge('settings.set', { key: 'appearance.palette', value: PALETTES[palette] });
  await sleep(300);
  r = await selectAndRead(ar.page, '#sel', 'الخبز');
  const c = r.b?.card || {};
  const accent = (PALETTES[palette].match(new RegExp(`(?:^|;)${theme === 'dark' ? 'pad' : 'pal'}=(#[0-9a-f]{6})`)) || [])[1];
  check(c.finish === finish && /\bdark\b/.test(c.cls) === (theme === 'dark') && !!accent && c.style.includes(accent),
    `the card follows ${theme} + ${finish} + ${palette} (finish ${c.finish}, accent ${accent} in "${c.style.slice(0, 80)}")`);
  await sleep(300);
  await shot(ar.page, `bubble-look-${theme}-${finish}-${palette}`);
}
await sidebar.bridge('settings.set', { key: 'appearance.palette', value: '' });
await sidebar.bridge('settings.set', { key: 'appearance.finish', value: 'matte' });
await sidebar.bridge('settings.set', { key: 'appearance.theme', value: 'system' });

// ------------------------------------------------------------------------------------------------- 3. pages

async function translatePage(tab, want, rtl) {
  const original = await tab.page.js('document.querySelector("main").innerHTML');
  const title = await tab.page.js('document.title');
  t0 = Date.now();
  const st = await sidebar.bridge('translate.translatePage', { tabId: tab.id });
  const first = await until(() => tab.page.js(`(() => { const p = document.querySelector('main p'); return p && ${want}.test(p.textContent); })()`), 60000, 20);
  const tFirst = Date.now() - t0;
  const visible = await until(() => tab.page.js(`[...document.querySelectorAll('main p')].filter((p) => p.getBoundingClientRect().top < innerHeight && p.id !== 'keep').every((p) => ${want}.test(p.textContent))`), 90000, 20);
  const tVisible = Date.now() - t0;
  return { original, title, st, first, visible, tFirst, tVisible };
}

const arRun = await translatePage(ar, LATIN, false);
check(arRun.st?.status === 'translating' || arRun.st?.status === 'done', `Arabic page: translation started (${arRun.st?.status}, ${arRun.st?.fromName} -> ${arRun.st?.toName})${arRun.st?.status ? '' : ' ' + JSON.stringify(arRun.st)}`);
check(!!arRun.visible, `Arabic page -> English: first paragraph ${arRun.tFirst} ms, everything visible ${arRun.tVisible} ms`);
const arSamples = await ar.page.js(`[1,2,3,4,5].map((i) => document.getElementById('q' + i).textContent)`);
check(await ar.page.js(`[...document.querySelectorAll('#q1,#q2')].every((p) => p.getAttribute('dir') === 'ltr' && p.getAttribute('lang') === 'en')`), 'translated paragraphs are lang="en" dir="ltr"');
check(LATIN.test(await ar.page.js('document.title')), `the title is translated (${await ar.page.js('document.title')})`);
await shot(ar.page, 'page-ar-en');
await sidebar.bridge('translate.showOriginal', { tabId: ar.id });
const back = await until(async () => (await ar.page.js('document.querySelector("main").innerHTML')) === arRun.original, 5000, 20);
check(!!back, 'Show original restores the exact page');
check((await ar.page.js('document.title')) === arRun.title, 'and its title');

const en = await openTab(`${base}fixtures/en.html`);
// TRN-001: an English page with pages going into Arabic: the sidebar's translate button offers it.
const offer = await until(() => sidebar.js(`(() => { const b = document.querySelector('.nav .trn:not([hidden]) button'); return b ? b.getAttribute('aria-label') : null; })()`), 8000, 100);
check(!!offer && /English/.test(offer), `the sidebar offers to translate the English page (${offer})`);
const enSources = await en.page.js(`[2,3,4,5,6].map((i) => document.getElementById('p' + i).textContent)`);
const enRun = await translatePage(en, AR, true);
check(!!enRun.visible, `English page -> Arabic: first paragraph ${enRun.tFirst} ms, everything visible ${enRun.tVisible} ms`);
const enSamples = await en.page.js(`[2,3,4,5,6].map((i) => document.getElementById('p' + i).textContent)`);
check(await en.page.js(`['p1','p2','h'].every((id) => { const e = document.getElementById(id); return e.getAttribute('dir') === 'rtl' && e.getAttribute('lang') === 'ar'; })`), 'translated blocks are lang="ar" dir="rtl"');
check(await en.page.js(`(() => { const a = document.getElementById('link'); return !!a && a.closest('#p1') && a.getAttribute('href') === 'https://example.com/bread' && /[\\u0600-\\u06FF]/.test(a.textContent); })()`), 'the link is the same element (href kept) with translated text');
check(await en.page.js(`!!document.querySelector('#p1 b') && /[\\u0600-\\u06FF]/.test(document.querySelector('#p1 b').textContent)`), 'bold text stays bold, translated');
check(await en.page.js(`document.getElementById('code').textContent === 'const answer = 42; // code stays as it is'`), 'code is not translated');
check(await en.page.js(`document.querySelector('#keep [translate=no]').textContent === 'Veyra Browser'`), 'translate="no" is respected');
check(await en.page.js(`!/[\\u0600-\\u06FF]/.test(document.getElementById('below').textContent)`), 'the part far below the fold waits');
await en.page.js('window.scrollTo(0, document.body.scrollHeight)');
check(!!(await until(() => en.page.js(`/[\\u0600-\\u06FF]/.test(document.getElementById('below').textContent)`), 30000, 50)), 'and is translated when scrolled to');
await en.page.js('window.scrollTo(0, 0)');
await sleep(200);
await shot(en.page, 'page-en-ar');
const enState = await sidebar.bridge('translate.tabState', { tabId: en.id });
check(enState?.active === true && enState?.engine === 'local' && enState?.remote === false, `sidebar state: translated on this device (${enState?.done}/${enState?.total})`);
await sidebar.bridge('translate.showOriginal', { tabId: en.id });
if (!check(!!(await until(async () => (await en.page.js('document.querySelector("main").innerHTML')) === enRun.original, 5000, 20)), 'Show original restores the English page exactly')) {
  const now = await en.page.js('document.querySelector("main").innerHTML');
  let i = 0;
  while (i < now.length && now[i] === enRun.original[i]) i++;
  info(`first difference at ${i}: was ${JSON.stringify(enRun.original.slice(Math.max(0, i - 80), i + 120))}, is ${JSON.stringify(now.slice(Math.max(0, i - 80), i + 120))}`);
}

// The same page again: from the session cache.
t0 = Date.now();
await sidebar.bridge('translate.translatePage', { tabId: en.id });
await until(() => en.page.js(`/[\\u0600-\\u06FF]/.test(document.getElementById('p6').textContent)`), 30000, 10);
info(`translated again from the session cache in ${Date.now() - t0} ms`);
await sidebar.bridge('translate.showOriginal', { tabId: en.id });

console.log('\nQUALITY Ar->En (on device):');
const arOrig = ['ذهبت إلى السوق صباح اليوم لشراء الخضار والفواكه الطازجة.', 'يعتبر التعليم من أهم العوامل التي تساهم في تطور المجتمعات.',
  'أعلنت الحكومة عن خطة جديدة لدعم الشركات الصغيرة والمتوسطة.', 'لا تنسَ أن تغلق النوافذ قبل أن تغادر المنزل، فالطقس سيكون عاصفاً الليلة.',
  'كان الكتاب ممتعاً جداً لدرجة أنني لم أستطع التوقف عن قراءته.'];
arSamples.forEach((s, i) => console.log(`  ${arOrig[i]}\n    -> ${s}`));
console.log('QUALITY En->Ar (on device):');
enSamples.forEach((s, i) => console.log(`  ${enSources[i]}\n    -> ${s}`));

// ------------------------------------------------------------------------------------------------- 4. AI

const setKey = await sidebar.bridge('translate.setKey', { provider: 'anthropic', key: TEST_KEY });
check(setKey?.keys?.anthropic === true, 'API key saved (keystore); settings only say that one exists');
const raw = JSON.stringify(await sidebar.bridge('translate.getConfig'));
check(!raw.includes(TEST_KEY), 'the key never comes back to the page');
await sidebar.bridge('translate.setConfig', { patch: { engines: { order: ['ai', 'local'], ai: { enabled: true, provider: 'anthropic' } } } });
r = await selectAndRead(ar.page, '#sel', 'الخبز');
let log = serverLines().filter((l) => l.path === '/anthropic/v1/messages');
const last = log.at(-1) || {};
check(r.b?.state === 'done' && r.b?.byClass.mean?.[0] === 'aidict', `Anthropic (mock): the headline is the provider's dictionary headword (${r.b?.byClass.mean?.[0]})`);
check(r.b?.byClass.pos?.[0] === 'noun', `with its part of speech (${r.b?.byClass.pos?.[0]})`);
check((r.b?.byClass.alt || [])[0] === '[AI] الخبز', `the in-sentence meaning becomes the first alternative (${JSON.stringify(r.b?.byClass.alt)})`);
check((r.b?.byClass.alt || []).length === 2, 'with up to two alternatives');
check((r.b?.byClass.tr?.[0] || '').startsWith('[AI] ') && /الطازج/.test(r.b?.byClass.tr?.[0] || ''), `the sentence's translation stays below the headline (${r.b?.byClass.tr?.[0]})`);
check(/claude/i.test((r.b?.byClass.badge || []).join(' ')) && !!r.b?.byClass.remote, `badge names the provider and says the text left the device (${(r.b?.byClass.badge || []).join(' ')})`);
check(last.auth === 'x-api-key' && last.keyOk && last.version === '2026-10-21' && last.model === 'claude-sonnet-5-5' && last.format === 'json_schema' && !last.cookie,
  `request: x-api-key, anthropic-version ${last.version}, model ${last.model}, structured output, no cookies`);
check(/"selected_words":"الخبز"/.test(last.user || '') && /الطازج/.test(last.user || ''), 'the word goes with its sentence (context)');
const test = await sidebar.bridge('translate.testAi');
check(typeof test?.translation === 'string' && test.translation.startsWith('[AI]'), `Settings "Test" works (${test?.ms} ms)`);
const aiPage = await translatePage(en, /\[AI\]/, true);
check(!!aiPage.visible, 'page translation through the provider (batches of segments)');
log = serverLines().filter((l) => l.path === '/anthropic/v1/messages');
check(log.some((l) => /"segments":\[/.test(l.user)), 'segments are sent as JSON data with their inline tags');
await sidebar.bridge('translate.showOriginal', { tabId: en.id });

await sidebar.bridge('translate.setConfig', { patch: { engines: { ai: { provider: 'openai', openaiBase: `${base}openai/v1`, openaiModel: 'mock-model' } } } });
r = await selectAndRead(ar.page, '#sel', 'الخبز');
const o = serverLines().filter((l) => l.path === '/openai/v1/chat/completions').at(-1) || {};
check(r.b?.state === 'done' && (r.b?.byClass.mean?.[0] || '').startsWith('[AI]'), 'OpenAI-compatible server on this computer: works without a key');
check(o.model === 'mock-model' && o.format === 'json_object' && o.auth === '', `request: model ${o.model}, JSON mode, no key sent`);
check(!r.b?.byClass.remote, 'a server on this computer is not shown as leaving the device');

await sidebar.bridge('translate.clearKey', { provider: 'anthropic' });
await sidebar.bridge('translate.setConfig', { patch: { engines: { order: ['local', 'ai'], ai: { enabled: false } } } });

const settings = await openTab('veyra://settings/#translation');
await sleep(800);
await shot(settings.page, 'settings');
check(await settings.page.js(`!!document.getElementById('translate-models')`), 'Settings -> Translation shows its sections');

console.log(`\nRESULT: ${failures ? 'FAIL' : 'PASS'} (${failures} failures)`);
process.exit(failures ? 1 : 0);
