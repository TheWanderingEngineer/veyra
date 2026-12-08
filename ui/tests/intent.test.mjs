// Covers: UI-023 (intent search in Settings and the command palette: src/lib/intent/*), KEY-003
//
// The index is built the way the pages build it: every settings row from src/pages/settings/sections.ts, plus the
// command registry (palette; read here from the C++ sources that register the commands) or the Settings page's own
// actions (lexicon SETTINGS_ACTIONS). Then everyday phrasings, English and Arabic, must find their target.
// Run with `npm test` (the TypeScript sources are transpiled in memory with the typescript package).
import assert from 'node:assert/strict';
import { readdirSync, readFileSync, statSync } from 'node:fs';
import { join } from 'node:path';
import { fileURLToPath } from 'node:url';
import { test } from 'node:test';
import ts from 'typescript';

const url = (path, replace = {}) => {
  let source = readFileSync(new URL(path, import.meta.url), 'utf8');
  for (const [from, to] of Object.entries(replace)) source = source.replaceAll(from, to);
  const js = ts.transpileModule(source, { compilerOptions: { module: ts.ModuleKind.ESNext, target: ts.ScriptTarget.ES2022 } }).outputText;
  return `data:text/javascript;base64,${Buffer.from(js).toString('base64')}`;
};
const textUrl = url('../src/lib/intent/text.ts');
const lexUrl = url('../src/lib/intent/lexicon.ts');
const text = await import(textUrl);
const lex = await import(lexUrl);
const engine = await import(url('../src/lib/intent/engine.ts', { "'./lexicon'": `'${lexUrl}'`, "'./text'": `'${textUrl}'` }));
const { SECTIONS } = await import(url('../src/pages/settings/sections.ts'));

// The command registry: every `.id = "...", .title = "..."` (and its keywords) in the app's C++ sources.
function registry() {
  const root = fileURLToPath(new URL('../../app', import.meta.url));
  const out = [];
  const walk = (dir) => {
    for (const name of readdirSync(dir)) {
      const p = join(dir, name);
      if (statSync(p).isDirectory()) walk(p);
      else if (p.endsWith('.cc')) {
        const src = readFileSync(p, 'utf8');
        const re = /\.id\s*=\s*"([a-zA-Z0-9_.]+)",\s*\.title\s*=\s*"([^"]+)",\s*\.category\s*=\s*"([^"]*)"([^}]*)/g;
        for (const m of src.matchAll(re)) {
          const kw = /\.keywords\s*=\s*"([^"]*)"/.exec(m[4]);
          out.push({ id: m[1], title: m[2], category: m[3], keywords: kw ? kw[1] : '' });
        }
      }
    }
  };
  walk(root);
  return out;
}
const commands = registry();
const palette = engine.buildIndex([...engine.sectionDocs(SECTIONS), ...engine.commandDocs(commands)]);
const settings = engine.buildIndex([...engine.sectionDocs(SECTIONS), ...engine.commandDocs(lex.SETTINGS_ACTIONS)]);

test('the registry and the settings rows were found', () => {
  for (const id of ['page.zoomIn', 'downloads.open', 'translate.page', 'window.newPrivate', 'settings.themeDark']) {
    assert.ok(commands.some((c) => c.id === id), id);
  }
  assert.ok(palette.entries.length > 120, `${palette.entries.length} documents`);
});

test('every curated target exists (a renamed row or command would silently drop its phrases)', () => {
  const targets = new Set([...palette.byTarget.keys(), ...settings.byTarget.keys()]);
  for (const i of lex.INTENTS) for (const t of i.t) assert.ok(targets.has(t), t);
  for (const id of Object.keys(lex.LABELS)) assert.ok(palette.byTarget.has(`setting:${id}`), `label for unknown row ${id}`);
  for (const a of lex.SETTINGS_ACTIONS) assert.ok(commands.some((c) => c.id === a.id), `settings action ${a.id}`);
});

test('synonym groups do not collide (one word, one meaning)', () => {
  const seen = new Map();
  for (const group of lex.SYNONYMS) {
    for (const w of group) {
      for (const part of text.words(w)) {
        const s = text.stem(part);
        if (seen.has(s) && seen.get(s) !== group[0]) assert.fail(`"${w}" (${s}) is in "${seen.get(s)}" and "${group[0]}"`);
        seen.set(s, group[0]);
      }
    }
  }
});

test('folding and stemming', () => {
  assert.equal(text.fold('Résumé'), 'resume');
  assert.equal(text.fold('الإعدادات'), 'الاعدادات');
  assert.equal(text.stem('cookies'), text.stem('cookie'));
  assert.equal(text.stem('tracking'), 'track');
  assert.equal(text.stem('stopping'), 'stop');
  assert.equal(text.stem('التنزيلات'), text.stem('تنزيل'));
  assert.equal(text.stem(text.fold('والترجمة')), text.stem(text.fold('ترجمة')));
  assert.ok(text.within1('cookies', 'cokies'));
  assert.ok(text.within1('privacy', 'pirvacy'));
  assert.ok(!text.within1('privacy', 'piracy-x'));
  assert.deepEqual(engine.concepts('Please make the TEXT bigger'), ['text', 'big']);
  assert.deepEqual(engine.concepts('block pop-ups'), ['block', 'popup']);
});

const top = (index, q, n = 3) => engine.searchIntents(index, q, n).map((h) => h.target);

// [query, target, within the first n (default 3), index (default palette)]
const CASES = [
  // The brief's examples
  ['make text bigger', 'cmd:page.zoomIn', 1],
  ['stop sites tracking me', 'setting:shields-level', 2],
  ['stop sites tracking me', 'setting:third-party-cookies', 3],
  ['dark mode', 'setting:theme', 2],
  ['dark mode', 'cmd:settings.themeDark', 2],
  ['clear cookies for this site', 'setting:clear-data', 1],
  ['block pop ups', 'setting:site-settings', 2],
  ['where are my downloads', 'cmd:downloads.open', 1],
  ['translate this page', 'cmd:translate.page', 1],
  // English variations
  ['bigger text', 'cmd:page.zoomIn', 1],
  ['increase font size', 'cmd:page.zoomIn', 1],
  ['larger font please', 'cmd:page.zoomIn', 1],
  ['make text smaller', 'cmd:page.zoomOut', 1],
  ['zoom out', 'cmd:page.zoomOut', 1],
  ['reset zoom', 'cmd:page.zoomReset', 1],
  ['night mode', 'setting:theme', 2],
  ['light theme', 'setting:theme', 2],
  ['block trackers', 'setting:shields-level', 2],
  ['ad blocker', 'setting:shields-level', 1],
  ['remove ads', 'setting:shields-level', 1],
  ['delete cookies', 'setting:clear-data', 1],
  ['clear cache', 'setting:clear-data', 1],
  ['block popups', 'setting:site-settings', 2],
  ['stop popups', 'setting:site-settings', 2],
  ['show downloads', 'cmd:downloads.open', 1],
  ['change download folder', 'setting:download-folder', 1],
  ['where files are saved', 'setting:download-folder', 2],
  ['ask where to save', 'setting:download-ask', 2],
  ['translate selected text', 'cmd:translate.selection', 2],
  ['saved passwords', 'setting:passwords-list', 1],
  ['generate a strong password', 'setting:passwords-generator', 1],
  ['import passwords from chrome', 'setting:passwords-import', 1],
  ['export passwords', 'setting:passwords-export', 2],
  ['browsing history', 'cmd:history.open', 2],
  ['clear history', 'setting:clear-history', 1],
  ['manage bookmarks', 'cmd:bookmarks.manager', 1],
  ['show bookmarks bar', 'setting:bookmarks-bar', 2],
  ['change search engine', 'setting:search-engine', 1],
  ['use duckduckgo', 'setting:search-engine', 1],
  ['make veyra my default browser', 'setting:default-state', 1],
  ['continue where i left off', 'setting:startup-mode', 1],
  ['restore tabs on start', 'setting:startup-mode', 2],
  ['rain sounds', 'setting:ambient-button', 2],
  ['white noise', 'setting:ambient-button', 3],
  ['turn off clicking sounds', 'setting:sounds-enabled', 1],
  ['check for updates', 'setting:updates-status', 1],
  ['what version is this', 'setting:version', 1],
  ['save memory', 'setting:memory-sleep', 1],
  ['use less ram', 'setting:memory-sleep', 1],
  ['screen flickering', 'setting:system-gpu', 1],
  ['manage extensions', 'cmd:extensions.manage', 1],
  ['incognito', 'cmd:window.newPrivate', 1],
  ['reopen closed tab', 'cmd:session.reopenClosed', 1],
  ['full screen', 'cmd:window.fullscreen', 1],
  ['print this page', 'cmd:page.print', 1],
  ['find in page', 'cmd:page.find', 1],
  ['dns over https', 'setting:secure-dns', 1],
  ['hide my ip', 'setting:webrtc', 1],
  ['block third party cookies', 'setting:third-party-cookies', 1],
  ['camera permission', 'setting:site-settings', 1],
  ['allow notifications', 'setting:site-settings', 1],
  ['sync my devices', 'setting:sync', 2],
  ['add a profile', 'setting:profile-list', 1],
  ['hide the sidebar', 'cmd:sidebar.toggle', 1],
  ['read later', 'cmd:readinglist.show', 1],
  ['reader view', 'cmd:readinglist.reader', 1],
  ['distraction free', 'cmd:window.focusMode', 1],
  ['keyboard shortcuts', 'cmd:palette.shortcuts', 1],
  ['inspect element', 'cmd:devtools.toggle', 1],
  ['open links in new tab', 'setting:link-click', 2],
  ['24 hour clock', 'setting:ntp-clock', 1],
  ['sleeping tabs', 'setting:memory-sleep', 1],
  ['password generator', 'setting:passwords-generator', 1],
  // Typos and word forms
  ['clear cokies', 'setting:clear-data', 1],
  ['blocking trackers', 'setting:shields-level', 2],
  ['translation', 'cmd:translate.page', 3],
  // Arabic
  ['تكبير الخط', 'cmd:page.zoomIn', 1],
  ['كبر النص', 'cmd:page.zoomIn', 1],
  ['تصغير الخط', 'cmd:page.zoomOut', 1],
  ['الوضع الليلي', 'setting:theme', 2],
  ['الوضع الداكن', 'setting:theme', 2],
  ['منع التتبع', 'setting:shields-level', 2],
  ['منع المواقع من تتبعي', 'setting:shields-level', 2],
  ['حظر الإعلانات', 'setting:shields-level', 1],
  ['حذف ملفات تعريف الارتباط', 'setting:clear-data', 1],
  ['مسح الكوكيز', 'setting:clear-data', 1],
  ['منع النوافذ المنبثقة', 'setting:site-settings', 2],
  ['أين التنزيلات', 'cmd:downloads.open', 1],
  ['التحميلات', 'cmd:downloads.open', 2],
  ['ترجمة الصفحة', 'cmd:translate.page', 1],
  ['كلمات المرور', 'setting:passwords-list', 2],
  ['سجل التصفح', 'cmd:history.open', 1],
  ['مسح السجل', 'setting:clear-history', 1],
  ['الإشارات المرجعية', 'cmd:bookmarks.manager', 2],
  ['محرك البحث', 'setting:search-engine', 1],
  ['المتصفح الافتراضي', 'setting:default-state', 1],
  ['تحديث المتصفح', 'setting:updates-status', 1],
  ['نافذة خاصة', 'cmd:window.newPrivate', 1],
  ['ملء الشاشة', 'cmd:window.fullscreen', 1],
  ['وضع القراءة', 'cmd:readinglist.reader', 1],
  ['الإضافات', 'cmd:extensions.manage', 1],
  ['مجلد التنزيلات', 'setting:download-folder', 1],
  // 0.2.9 features
  ['block popup ads', 'setting:shields-popups', 1],
  ['undo tab', 'cmd:tab.undo', 1],
  ['temporary tab', 'setting:ghost-duration', 2],
  ['universal clipboard', 'setting:sync', 1],
  ['cpu usage', 'setting:memory-usage', 1],
  ['add filter list', 'setting:shields-userlists', 1],
  // Workspace tabs (WRK-001)
  ['kanban', 'cmd:workspace.newKanban', 1],
  ['whiteboard', 'cmd:workspace.newCanvas', 1],
  ['mind map', 'cmd:workspace.newMindmap', 1],
  ['pomodoro timer', 'cmd:workspace.newPomodoro', 1],
  ['focus timer', 'cmd:workspace.newPomodoro', 1],
  ['new dashboard', 'cmd:workspace.newDashboard', 1],
  ['مؤقت التركيز', 'cmd:workspace.newPomodoro', 1],
  // The Settings page: its own actions and rows only
  ['where are my downloads', 'cmd:downloads.open', 1, 'settings'],
  ['dark mode', 'setting:theme', 1, 'settings'],
  ['make text bigger', 'setting:group-title-size', 3, 'settings'],
  ['stop sites tracking me', 'setting:shields-level', 2, 'settings'],
  ['translate this page', 'setting:translate-pages', 1, 'settings'],
  ['الوضع الليلي', 'setting:theme', 1, 'settings'],
];

test(`${CASES.length} phrases find their targets`, () => {
  assert.ok(CASES.length >= 80);
  const failures = [];
  for (const [q, target, n = 3, where = 'palette'] of CASES) {
    const got = top(where === 'settings' ? settings : palette, q, n);
    if (!got.includes(target)) failures.push(`${where}: "${q}" -> ${target} not in [${got.join(', ')}]`);
  }
  assert.deepEqual(failures, []);
});

test('the Settings page never offers actions it cannot run', () => {
  for (const q of ['make text bigger', 'translate this page', 'incognito', 'print this page']) {
    for (const h of engine.searchIntents(settings, q)) {
      assert.ok(!h.target.startsWith('cmd:') || lex.SETTINGS_ACTIONS.some((a) => `cmd:${a.id}` === h.target), `${q}: ${h.target}`);
    }
  }
});

test('nonsense and empty queries find nothing; hits are well formed', () => {
  assert.deepEqual(top(palette, ''), []);
  assert.deepEqual(top(palette, 'the of and'), []);
  assert.deepEqual(top(palette, 'zxqvbn plorf'), []);
  const hits = engine.searchIntents(palette, 'dark mode');
  assert.ok(hits.every((h) => h.label && h.detail && h.score > 0));
  for (let i = 1; i < hits.length; i++) assert.ok(hits[i - 1].score >= hits[i].score);
});

test('a row added later is found by its own words (no curation needed)', () => {
  const extra = [{ id: 'x', title: 'Gestures', description: 'Mouse gestures.', entries: [{ id: 'gesture-swipe', text: 'Swipe back forward trackpad gesture' }] }];
  const index = engine.buildIndex([...engine.sectionDocs([...SECTIONS, ...extra]), ...engine.commandDocs(commands)]);
  assert.equal(top(index, 'trackpad swipe', 1)[0], 'setting:gesture-swipe');
  assert.equal(engine.searchIntents(index, 'trackpad swipe', 1)[0].label, 'Gestures');
});
