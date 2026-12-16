// Covers: WS-002 (spaces in the sidebar: the state validated, names and badges, RTL names, the swipe that steps one
// space per gesture, the switcher and host wiring stay out of the eager chunk, the drop on a space button, the tab
// menu's "Move to space"), TAB-013 (the cleanup sheet: reply validation, sections, idle text; the setting row) and
// THM-008 (the tint uses the --group-* tokens only).
//
// Run with `npm test` (the TypeScript source is transpiled in memory with the typescript package).
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { test } from 'node:test';
import ts from 'typescript';

const load = async (path) => {
  const source = readFileSync(new URL(path, import.meta.url), 'utf8');
  const js = ts.transpileModule(source, {
    compilerOptions: { module: ts.ModuleKind.ESNext, target: ts.ScriptTarget.ES2022 },
  }).outputText;
  return import(`data:text/javascript;base64,${Buffer.from(js).toString('base64')}`);
};
const src = (path) => readFileSync(new URL(`../src/${path}`, import.meta.url), 'utf8');

const m = await load('../src/components/spaces/model.ts');
const HEX = (n) => n.toString(16).padStart(32, 'a');

test('parseSpaces keeps valid spaces, drops junk, and picks a known active one', () => {
  assert.equal(m.parseSpaces(null), null);
  assert.equal(m.parseSpaces({ spaces: [] }), null);
  assert.equal(m.parseSpaces({ spaces: 'x' }), null);
  const s = m.parseSpaces({
    active: HEX(2),
    spaces: [
      { id: 'default', name: 'Home', icon: '', color: 'blue', tabs: 3 },
      { id: HEX(2), name: '  Work  ', icon: '💼', color: 'green', tabs: 1.7 },
      { id: HEX(2), name: 'dupe', color: 'red' },
      { id: 'BAD', name: 'bad id' },
      { id: HEX(3), name: '', color: 'magenta', tabs: -4 },
      { id: HEX(4), name: 'custom', color: '#12ab9f' },
      7,
    ],
  });
  assert.equal(s.active, HEX(2));
  assert.deepEqual(
    s.spaces.map((x) => [x.id, x.name, x.color, x.tabs]),
    [
      ['default', 'Home', 'blue', 3],
      [HEX(2), 'Work', 'green', 1],
      [HEX(3), 'Space', 'grey', 0],
      [HEX(4), 'custom', '#12ab9f', 0],
    ],
  );
  assert.equal(m.parseSpaces({ active: 'gone', spaces: [{ id: 'default', name: 'Home' }] }).active, 'default');
  const many = Array.from({ length: 40 }, (_, i) => ({ id: HEX(i + 10), name: `S${i}` }));
  assert.equal(m.parseSpaces({ spaces: many }).spaces.length, m.MAX_SPACES);
  assert.equal(m.parseSpaces({ spaces: [{ id: 'default', name: 'x'.repeat(99) }] }).spaces[0].name.length, m.MAX_NAME);
});

test('names, icons and badges (emoji, letters, right-to-left names)', () => {
  const sp = (name, extra = {}) => ({ id: 'default', name, icon: '', color: 'blue', tabs: 0, ...extra });
  assert.equal(m.nextSpaceName([sp('Home')]), 'Space 2');
  assert.equal(m.nextSpaceName([sp('Home'), sp('space 3')]), 'Space 4');
  assert.equal(m.iconOf('  '), '');
  assert.equal(m.iconOf('🚀 rocket'), '🚀');
  assert.equal(m.iconOf('👩🏽‍💻'), '👩🏽‍💻'); // one grapheme, modifiers and joiners kept
  assert.equal(m.badgeOf(sp('work')), 'W');
  assert.equal(m.badgeOf(sp('عمل')), 'ع');
  assert.equal(m.badgeOf(sp('עבודה')), 'ע');
  assert.equal(m.badgeOf(sp('Work', { icon: '💼' })), '💼');
  assert.equal(m.colorCss('green'), 'var(--group-green, var(--group-grey))');
  assert.equal(m.colorCss('#12ab9f'), '#12ab9f');
  assert.equal(m.colorCss('x;y:z'), 'var(--group-xyz, var(--group-grey))');
});

test('a swipe steps once per gesture, ignores vertical scrolling and follows RTL', () => {
  const s = new m.SwipeTracker(90, 180);
  let t = 0;
  const steps = [];
  for (let i = 0; i < 20; i++) steps.push(s.wheel(12, 1, (t += 8)));
  assert.deepEqual(steps.filter(Boolean), [1], 'one step, however long the fingers keep moving');
  t += 400; // quiet: a new gesture
  const back = [];
  for (let i = 0; i < 10; i++) back.push(s.wheel(-15, 0, (t += 8)));
  assert.deepEqual(back.filter(Boolean), [-1]);
  t += 400;
  const scroll = [];
  for (let i = 0; i < 10; i++) scroll.push(s.wheel(i === 0 ? 1 : 40, 60, (t += 8)));
  assert.deepEqual(scroll.filter(Boolean), [], 'a vertical scroll never steps');
  t += 400;
  const rtl = [];
  for (let i = 0; i < 10; i++) rtl.push(s.wheel(20, 0, (t += 8), true));
  assert.deepEqual(rtl.filter(Boolean), [-1], 'right to left: the other way');
  t += 400;
  s.wheel(30, 0, (t += 8));
  assert.equal(s.offset, 30);
  assert.equal(s.idle(t + 50), false);
  assert.equal(s.idle(t + 400), true, 'a short swipe eases back');
  assert.equal(s.offset, 0);
});

test('cleanup replies are validated; duplicates first, then the oldest unused tabs', () => {
  assert.equal(m.parseCleanup(null), null);
  assert.equal(m.parseCleanup({ tabs: 3 }), null);
  const l = m.parseCleanup({
    days: 7,
    tabs: [
      { id: 1, title: 'Old', url: 'https://a.test/', stale: true, idleDays: 9 },
      { id: 2, title: 'Older', url: 'https://b.test/', stale: true, idleDays: 40 },
      { id: 3, title: 'Copy', url: 'https://c.test/', duplicate: true, stale: true, idleDays: 8 },
      { id: 4.5, title: 'bad id' },
      { id: 5, title: 'x'.repeat(999), url: 'https://e.test/', duplicate: true, idleDays: -3 },
    ],
  });
  assert.equal(l.tabs.length, 4);
  assert.equal(l.tabs[3].title.length, 300);
  assert.equal(l.tabs[3].idleDays, 0);
  const s = m.cleanupSections(l);
  assert.deepEqual(
    s.map((x) => [x.title, x.tabs.map((t) => t.id)]),
    [
      ['Duplicate tabs', [3, 5]],
      ['Not used for 7 days', [2, 1]],
    ],
  );
  assert.deepEqual(m.cleanupSections({ days: 1, tabs: [] }), []);
  assert.equal(m.cleanupSections({ days: 1, tabs: [{ id: 1, stale: true, idleDays: 2 }] })[0].title, 'Not used for 1 day');
  assert.equal(m.parseCleanup({ tabs: [] }).days, 7);
  assert.equal(m.idleText(0), 'today');
  assert.equal(m.idleText(1), '1 day');
  assert.equal(m.idleText(9), '9 days');
  assert.equal(m.idleText(21), '3 weeks');
  assert.equal(m.idleText(95), '3 months');
});

test('the spaces UI stays out of the sidebar eager chunk', () => {
  // TabList.svelte / App.svelte do not import it; only the lazy PanelChrome starts the host with a dynamic import.
  for (const f of ['App.svelte', 'components/TabList.svelte', 'lib/store.svelte.ts']) assert.doesNotMatch(src(f), /spaces\//, f);
  assert.match(src('components/PanelChrome.svelte'), /import\('\.\/spaces\/host'\)/);
  const host = src('components/spaces/host.ts');
  for (const c of ['Switcher', 'SpaceEditor', 'CleanupPanel']) assert.match(host, new RegExp(`import\\('\\./${c}\\.svelte'\\)`), c);
  assert.match(host, /if \(ui\.private\) return/, 'no spaces in private windows');
  assert.match(host, /'spaces\.state'/);
  assert.match(host, /'spaces\.cleanup'/);
  assert.match(host, /'veyra:space-drop'/);
  // Runtime helpers a lazy component uses land in the eager chunk's shared Svelte runtime: no <select value={…}>
  // (its helper is about 250 bytes; the sidebar had 10 left).
  for (const f of ['Switcher.svelte', 'SpaceEditor.svelte', 'CleanupPanel.svelte']) {
    assert.doesNotMatch(src(`components/spaces/${f}`), /<select[^>]*\svalue=\{/, f);
    assert.doesNotMatch(src(`components/spaces/${f}`), /bind:value|bind:checked|use:/, f);
  }
});

test('dropping tabs on a space button, and the tab menu entries', () => {
  const drag = src('lib/tabDrag.ts');
  assert.match(drag, /\[data-space-id\]:not\(\[aria-current\]\)/, 'the shown space is no drop target');
  assert.match(drag, /veyra:space-drop/);
  assert.match(src('components/spaces/Switcher.svelte'), /data-space-id=\{s\.id\}/);
  const menu = src('components/TabMenu.svelte');
  assert.match(menu, /label: 'Move to space'/);
  assert.match(menu, /spaces\.spaces\.length < 2\) return \[\]/); // One space: the menu stays as it was.
  assert.match(menu, /spaceEntry\(\{ ids: \[id\] \}\)/, 'one tab');
  assert.match(menu, /spaceEntry\(\{ ids: all \}\)/, 'the selection');
  assert.match(menu, /spaceEntry\(\{ group: g\.id \}\)/, 'a group');
});

test('switcher: keyboard reachable, one tab stop, names readable, tint from tokens', () => {
  const sw = src('components/spaces/Switcher.svelte');
  assert.match(sw, /role="toolbar"/);
  assert.match(sw, /tabindex=\{s\.id === focusId \? 0 : -1\}/);
  assert.match(sw, /aria-current=\{on \? 'true' : undefined\}/);
  assert.match(sw, /'ArrowRight'/);
  assert.match(sw, /'Home'/);
  assert.match(sw, /'ContextMenu'/);
  assert.match(sw, /dir="auto"/, 'RTL badges');
  assert.match(sw, /\.space-tint/);
  // No raw colours in the spaces UI: tokens only (THM-008); the custom group colour arrives as data.
  for (const f of ['Switcher.svelte', 'SpaceEditor.svelte', 'CleanupPanel.svelte']) {
    const css = src(`components/spaces/${f}`).split('<style>')[1];
    assert.doesNotMatch(css, /#[0-9a-f]{3,6}\b|rgb\(/i, f);
  }
  assert.match(src('components/spaces/SpaceEditor.svelte'), /dir="auto"/);
  assert.match(src('components/spaces/CleanupPanel.svelte'), /class="title" dir="auto"/);
});

test('settings: "Close tabs not used for" is off by default and offers the browser\'s choices', () => {
  const s = src('pages/settings/TabsSection.svelte');
  for (const v of ['off', '1d', '3d', '7d', '14d', '30d']) assert.match(s, new RegExp(`value: '${v}'`));
  assert.match(s, /prefs\.set\('tabs\.autoClose', v\)/);
  assert.match(src('pages/settings/sections.ts'), /id: 'auto-close'/);
  const core = readFileSync(new URL('../../app/features/spaces/core/tab_tidy.h', import.meta.url), 'utf8');
  assert.match(core, /kAutoCloseChoices[^;]*"off", "1d", "3d", "7d", "14d", "30d"/s);
  assert.match(readFileSync(new URL('../../app/features/spaces/spaces_feature.cc', import.meta.url), 'utf8'), /kAutoCloseOff/);
  assert.match(src('pages/settings/syncApi.ts'), /\{ id: 'spaces', label: 'Spaces' \}/);
});
