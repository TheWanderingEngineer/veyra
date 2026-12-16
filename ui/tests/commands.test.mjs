// Covers: OMN-011 (commands from the address bar: src/components/omnibox/commandMatch.ts), KEY-002 (key strings in
// the pages: src/lib/keys.ts; Settings > Keyboard shortcuts: src/pages/settings/shortcutsApi.ts)
//
// The command list is the real registry, read from the C++ sources like tests/intent.test.mjs does, padded to 200
// commands for the timing check; the Settings rows are the real sections.ts, read the way the sidebar reads them.
// Run with `npm test` (the TypeScript sources are transpiled in memory with the typescript package).
import assert from 'node:assert/strict';
import { readdirSync, readFileSync, statSync } from 'node:fs';
import { join } from 'node:path';
import { fileURLToPath } from 'node:url';
import { test } from 'node:test';
import ts from 'typescript';

const url = (path, replace = {}) => {
  let source = path.startsWith('data:') ? path : readFileSync(new URL(path, import.meta.url), 'utf8');
  for (const [from, to] of Object.entries(replace)) source = source.replaceAll(from, to);
  const js = ts.transpileModule(source, { compilerOptions: { module: ts.ModuleKind.ESNext, target: ts.ScriptTarget.ES2022 } }).outputText;
  return `data:text/javascript;base64,${Buffer.from(js).toString('base64')}`;
};
const textUrl = url('../src/lib/intent/text.ts');
const lexUrl = url('../src/lib/intent/lexicon.ts');
const engineUrl = url('../src/lib/intent/engine.ts', { "'./lexicon'": `'${lexUrl}'`, "'./text'": `'${textUrl}'` });
const fuzzyUrl = url('../src/lib/fuzzy.ts');
const engine = await import(engineUrl);
const cm = await import(
  url('../src/components/omnibox/commandMatch.ts', { "'../../lib/fuzzy'": `'${fuzzyUrl}'`, "'../../lib/intent/engine'": `'${engineUrl}'` }),
);
const keys = await import(url('../src/lib/keys.ts'));
const apiStub = `data:text/javascript;base64,${Buffer.from('export const api = {};').toString('base64')}`;
const sapi = await import(url('../src/pages/settings/shortcutsApi.ts', { "'./api'": `'${apiStub}'` }));
const { SECTIONS } = await import(url('../src/pages/settings/sections.ts'));
const sectionsSource = readFileSync(new URL('../src/pages/settings/sections.ts', import.meta.url), 'utf8');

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
        const re = /\.id\s*=\s*"([a-zA-Z0-9_.]+)",\s*\.title\s*=\s*"([^"]+)",\s*\.category\s*=\s*"([^"]*)"/g;
        for (const m of src.matchAll(re)) {
          if (out.some((c) => c.id === m[1])) continue; // a comment showing the form
          const rest = src.slice(m.index, m.index + 600).split('{.id')[0] ?? '';
          const kw = /\.keywords\s*=\s*"([^"]*)"/.exec(rest);
          const win = /\.win_keys\s*=\s*\{"([^"]+)"/.exec(rest);
          out.push({
            id: m[1],
            title: m[2],
            category: m[3],
            keywords: kw ? kw[1] : '',
            keys: win ? [{ spec: win[1], text: win[1], aria: win[1] }] : [],
            palette: !/\.palette\s*=\s*false/.test(rest),
          });
        }
      }
    }
  };
  walk(root);
  return out;
}
const COMMANDS = registry();
const DOCS = engine.sectionDocs(cm.parseSections(sectionsSource));
const listing = (extra = {}) => ({ platform: 'win', private: false, commands: COMMANDS, recent: [], ...extra });
const model = (extra) => cm.buildModel(listing(extra), DOCS);
const ids = (m) => m.rows.map((r) => r.id);

test('the registry and the Settings rows are read', () => {
  assert.ok(COMMANDS.length >= 80, `only ${COMMANDS.length} commands found`);
  for (const id of ['tab.closeDuplicates', 'page.copyCleanLink', 'site.clearData', 'page.openInPrivate', 'tab.toggleMute'])
    assert.ok(COMMANDS.some((c) => c.id === id), id);
});

test('parseSections reads sections.ts exactly (the sidebar loads its source, not the module)', () => {
  const parsed = cm.parseSections(sectionsSource);
  const expected = SECTIONS.map((s) => ({
    id: s.id,
    title: s.title,
    description: s.description,
    ...(s.entries?.length ? { entries: s.entries.map((e) => ({ id: e.id, text: e.text })) } : {}),
  }));
  assert.deepEqual(parsed, expected);
  assert.ok(parsed.some((s) => s.id === 'shortcuts'));
});

test('normal typing is never hijacked', () => {
  const m = model();
  for (const q of ['g', 'gi', 'github.com', 'localhost:3000', 'https://example.com', 'news.ycombinator.com', '/usr/bin', 'a:b', 'facebook', 'weather tomorrow', 'how to cook rice', 'svelte docs', 'reddit'])
    assert.deepEqual(ids(cm.matchActions(m, q)), [], q);
  // Commands only ever take up to three rows, and only on top when the text clearly names one.
  const loose = cm.matchActions(m, 'tab');
  assert.ok(loose.rows.length <= 3);
});

test('a strong match shows; clear command names go on top', () => {
  const m = model();
  const dupes = cm.matchActions(m, 'close duplicate tabs');
  assert.equal(dupes.rows[0].id, 'tab.closeDuplicates');
  assert.equal(dupes.top, true);
  const clean = cm.matchActions(m, 'copy clean link');
  assert.equal(clean.rows[0].id, 'page.copyCleanLink');
  assert.equal(clean.top, true);
  // One partial word: offered below the top suggestion, not above it.
  const mute = cm.matchActions(m, 'mute');
  assert.ok(ids(mute).includes('tab.toggleMute'));
  assert.equal(mute.forced, false);
});

test('synonyms: close dupes, kill tab, incognito, silence', () => {
  const m = model();
  assert.equal(cm.matchActions(m, 'close dupes').rows[0]?.id, 'tab.closeDuplicates');
  assert.ok(ids(cm.matchActions(m, 'kill tab')).includes('tab.close'));
  assert.ok(ids(cm.matchActions(m, 'incognito')).includes('window.newPrivate'));
  assert.ok(ids(cm.matchActions(m, 'silence tab')).includes('tab.toggleMute'));
  assert.ok(ids(cm.matchActions(m, 'copy url')).includes('page.copyLink'));
});

test('page and site actions', () => {
  const m = model();
  const want = {
    'pin tab': 'tab.togglePin',
    'duplicate tab': 'tab.duplicate',
    'translate page': 'translate.page',
    'reader view': 'readinglist.reader',
    'bookmark this': 'bookmarks.add',
    'open in private': 'page.openInPrivate',
    'clear cookies for this site': 'site.clearData',
  };
  for (const [q, id] of Object.entries(want)) assert.ok(ids(cm.matchActions(m, q)).includes(id), `${q} -> ${ids(cm.matchActions(m, q))}`);
});

test('Settings deep links', () => {
  const m = model();
  const pw = cm.matchActions(m, 'settings passwords');
  assert.equal(pw.rows[0]?.kind, 'setting');
  assert.match(pw.rows[0].id, /^passwords/);
  assert.equal(pw.top, true);
  const clear = cm.matchActions(m, 'clear browsing data');
  assert.ok(clear.rows.some((r) => r.key === 'setting:clear-history' || r.key === 'setting:clear-data'), ids(clear).join());
  const keysRow = cm.matchActions(m, 'keyboard shortcuts');
  assert.ok(keysRow.rows.some((r) => r.key === 'setting:shortcut-list'), ids(keysRow).join());
});

test('">" forces command mode: commands only, recent first', () => {
  const m = model({ recent: ['tab.duplicate', 'tab.togglePin'] });
  const all = cm.matchActions(m, '>');
  assert.equal(all.forced, true);
  assert.deepEqual(ids(all).slice(0, 2), ['tab.duplicate', 'tab.togglePin']);
  const q = cm.matchActions(m, '>dupl');
  assert.equal(q.forced, true);
  assert.ok(q.rows.every((r) => r.kind === 'command'));
  assert.ok(ids(q).includes('tab.closeDuplicates'));
  // Looser matching than without ">", but still a match.
  assert.ok(cm.matchActions(m, '>cdt').rows.length > 0);
  // An address after ">" is still looked up among commands (">" asked for them).
  assert.equal(cm.matchActions(m, '>github.com').forced, true);
});

test('recent commands rank first among equals', () => {
  const plain = cm.matchActions(model(), 'new');
  const recent = cm.matchActions(model({ recent: ['window.newPrivate'] }), 'new');
  assert.equal(recent.rows[0].id, 'window.newPrivate');
  assert.notDeepEqual(ids(plain), ids(recent));
});

test('hidden and private-window commands', () => {
  const m = model({ private: true });
  assert.ok(!ids(cm.matchActions(m, 'open in private')).includes('page.openInPrivate'));
  assert.ok(!ids(cm.matchActions(m, '>clear cookies for this site')).includes('site.clearData'));
  assert.ok(!ids(cm.matchActions(model(), '>focus address bar')).includes('location.focus'));
  assert.ok(!ids(cm.matchActions(model(), '>go to tab 1')).some((id) => /^tab\.select\d/.test(id)));
});

test('shortcut hints come with the rows', () => {
  const r = cm.matchActions(model(), 'close tab').rows.find((x) => x.id === 'tab.close');
  assert.equal(r?.keys, 'Ctrl+W');
});

test('under 16 ms per keystroke on a 200-command registry', () => {
  const big = [...COMMANDS];
  for (let i = 0; big.length < 200; i++)
    big.push({ id: `test.cmd${i}`, title: `Sample command number ${i} for tabs and pages`, category: 'Test', keywords: 'alpha beta gamma', keys: [], palette: true });
  // Each keystroke runs 5 times and counts its fastest run: the PC may be busy with other work (builds), which
  // stalls a run without saying anything about the matching itself.
  const best = (fn) => {
    let min = Infinity;
    for (let i = 0; i < 5; i++) {
      const t0 = performance.now();
      fn();
      min = Math.min(min, performance.now() - t0);
    }
    return min;
  };
  const builds = best(() => cm.prepare(cm.buildModel({ platform: 'win', private: false, commands: big, recent: [] }, DOCS)));
  const m = cm.buildModel({ platform: 'win', private: false, commands: big, recent: [] }, DOCS);
  cm.prepare(m);
  assert.equal(cm.buildModel({ platform: 'win', private: false, commands: big, recent: ['tab.new'] }, DOCS, m).index, m.index, 'index kept');
  const typed = ['close duplicate tabs', 'settings passwords', 'github.com/veyra', 'how do i make the text bigger', '>copy clean link', 'kill tab'];
  const times = [];
  for (let round = 0; round < 1; round++)
    for (const q of typed)
      for (let n = 1; n <= q.length; n++) {
        times.push(best(() => cm.matchActions(m, q.slice(0, n))));
      }
  times.sort((a, b) => a - b);
  const median = times[Math.floor(times.length / 2)];
  const worst = times[times.length - 1];
  console.log(`[commands] model + intent index ${builds.toFixed(1)} ms; ${times.length} keystrokes, ${m.targets.length} targets: median ${median.toFixed(3)} ms, p99 ${times[Math.floor(times.length * 0.99)].toFixed(3)} ms, worst ${worst.toFixed(3)} ms`);
  assert.ok(worst < 16, `worst ${worst} ms`);
  assert.ok(builds < 100, `model ${builds} ms`);
  assert.ok(median < 2, `median ${median} ms`);
});

test('keys: key strings and key events per platform', () => {
  assert.equal(keys.normSpec('Ctrl+Shift+T'), 'ctrl+shift+t');
  assert.equal(keys.normSpec('Shift+Cmd+P'), 'shift+cmd+p');
  assert.equal(keys.normSpec('Shift+Alt+Ctrl+PageUp'), 'ctrl+alt+shift+pageup');
  assert.equal(keys.normSpec('F6'), 'f6');
  for (const bad of ['', 'Ctrl+', 'Foo+T', 'Ctrl+Ctrl+T', '+']) assert.equal(keys.normSpec(bad), '', bad);
  const ev = (keyCode, m = {}) => ({ keyCode, ctrlKey: false, altKey: false, shiftKey: false, metaKey: false, ...m });
  assert.equal(keys.eventSpec(ev(84, { ctrlKey: true, shiftKey: true })), 'ctrl+shift+t');
  assert.equal(keys.eventSpec(ev(117)), 'f6');
  assert.equal(keys.eventSpec(ev(188, { ctrlKey: true })), 'ctrl+,');
  assert.equal(keys.eventSpec(ev(51, { metaKey: true, altKey: true })), 'alt+cmd+3');
  assert.equal(keys.eventSpec(ev(16, { shiftKey: true })), '');
  assert.ok(keys.matchesAny(ev(80, { ctrlKey: true, shiftKey: true }), ['Ctrl+Shift+P']));
  assert.ok(!keys.matchesAny(ev(80, { ctrlKey: true }), ['Ctrl+Shift+P']));
  assert.ok(!keys.matchesAny(ev(80, { ctrlKey: true, shiftKey: true, altKey: true }), ['Ctrl+Shift+P']));
  assert.ok(keys.matchesAny(ev(65, { metaKey: true, shiftKey: true }), ['Ctrl+Shift+A', 'Shift+Cmd+A']));
  assert.ok(keys.matchesAny(ev(33, { ctrlKey: true, altKey: true }), ['Ctrl+Alt+PageUp']));
  assert.ok(!keys.matchesAny(ev(65), []));
});

test('shortcuts settings: replies are validated', () => {
  const list = sapi.parseList({
    platform: 'mac',
    commands: [
      { id: 'tab.new', title: 'New tab', category: 'Tabs', keys: [{ spec: 'Cmd+T', text: '⌘T', aria: 'Meta+T' }], defaults: [{ spec: 'Cmd+T', text: '⌘T', aria: 'Meta+T' }], custom: false },
      { id: 'x', title: 'X', keys: [{ text: 'no spec' }, 'junk'], custom: true, palette: false },
      { title: 'no id' },
      'junk',
    ],
  });
  assert.equal(list.platform, 'mac');
  assert.equal(list.commands.length, 2);
  assert.deepEqual(list.commands[1].keys, []);
  assert.equal(list.commands[1].category, 'Other');
  assert.equal(list.commands[1].palette, false);
  assert.throws(() => sapi.parseList(null));
  assert.equal(sapi.parseCheck({ cancelled: true }), null);
  const c = sapi.parseCheck({ spec: 'Ctrl+K', text: 'Ctrl+K', aria: 'Control+K', problem: 'bogus', conflict: { id: 'tab.new', title: 'New tab' } });
  assert.equal(c.problem, 'unsupported');
  assert.deepEqual(c.conflict, { id: 'tab.new', title: 'New tab' });
  assert.match(sapi.problemText({ ...c, problem: 'reserved', text: 'Alt+Tab', reason: 'the system switches apps with it' }, false), /Alt\+Tab is reserved: the system switches apps/);
  assert.match(sapi.problemText({ ...c, problem: 'needsModifier' }, true), /⌘ or ⌃/);
  assert.match(sapi.problemText({ ...c, problem: 'needsModifier' }, false), /Ctrl or Alt/);
});

test('shortcuts settings: search groups by category', () => {
  const k = (spec) => ({ spec, text: spec, aria: spec });
  const cmds = [
    { id: 'a', title: 'New tab', category: 'Tabs', keywords: 'open', keys: [k('Ctrl+T')], defaults: [], custom: false, palette: true },
    { id: 'b', title: 'Close tab', category: 'Tabs', keywords: '', keys: [k('Ctrl+W')], defaults: [], custom: false, palette: true },
    { id: 'c', title: 'History', category: 'Pages', keywords: 'visited', keys: [k('Ctrl+H')], defaults: [], custom: false, palette: true },
  ];
  assert.deepEqual(sapi.groupShortcuts(cmds, '').map((g) => [g.category, g.rows.length]), [['Tabs', 2], ['Pages', 1]]);
  assert.deepEqual(sapi.groupShortcuts(cmds, 'ctrl+w').flatMap((g) => g.rows.map((r) => r.id)), ['b']);
  assert.deepEqual(sapi.groupShortcuts(cmds, 'visited').flatMap((g) => g.rows.map((r) => r.id)), ['c']);
  assert.deepEqual(sapi.groupShortcuts(cmds, 'zzz'), []);
});
