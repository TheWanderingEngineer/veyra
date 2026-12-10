// Covers: TAB-006 (tab context menu entries and which are disabled), PIN-001 (pinned tabs get their own menu:
// no list-order, group or bulk-close entries), BMK-001 (the menu's "Add to / Remove from favorites"), TAB-014
// ("Rename tab…", "Reset name" only for a renamed tab)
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

const { tabMenu, hasDuplicates, deleteGroupAsks } = await load('../src/components/tabMenuModel.ts');

const tab = (id, more = {}) => ({ id, url: `https://t${id}.test/`, pinned: false, muted: false, sleeping: false, group: null, ...more });
const labels = (menu) => menu.map((e) => (e ? e.label : '—'));
const entry = (menu, action) => menu.find((e) => e?.action === action);

test('a pinned tab has its own menu without list, group and bulk-close entries', () => {
  const p = tab(1, { pinned: true });
  const tabs = [p, tab(2, { pinned: true }), tab(3), tab(4)];
  const menu = tabMenu(p, tabs, 2, null);
  assert.deepEqual(labels(menu), [
    'Reload',
    'Duplicate',
    'Rename tab…',
    'Unpin',
    'Mute tab',
    '—',
    'Move to new window',
    'Sleep tab',
    'Never sleep this tab',
    'Make ghost tab',
    '—',
    'Add to favorites',
    'Copy link',
    '—',
    'Close',
  ]);
  for (const gone of ['newBelow', 'newGroup', 'addToGroup', 'removeFromGroup', 'sleepOthers', 'closeOthers', 'closeAbove', 'closeBelow', 'closeDuplicates']) {
    assert.equal(entry(menu, gone), undefined, gone);
  }
});

test('a regular tab: full menu, group entries only when they apply', () => {
  const t = tab(3);
  const tabs = [tab(1, { pinned: true }), tab(2), t, tab(4)];
  assert.deepEqual(labels(tabMenu(t, tabs, 0, null)), [
    'New tab below',
    'Reload',
    'Duplicate',
    'Rename tab…',
    'Pin',
    'Mute tab',
    '—',
    'Add to new group',
    'Move to new window',
    '—',
    'Sleep tab',
    'Sleep other tabs',
    'Never sleep this tab',
    'Make ghost tab',
    '—',
    'Add to favorites',
    'Copy link',
    '—',
    'Close',
    'Close other tabs',
    'Close tabs above',
    'Close tabs below',
    'Close duplicate tabs',
  ]);
  const grouped = tabMenu({ ...t, group: 7 }, tabs, 1, null);
  assert.ok(entry(grouped, 'addToGroup'));
  assert.ok(entry(grouped, 'removeFromGroup'));
});

test('entries that would do nothing are disabled', () => {
  // Only pinned tabs besides it: no "other" or "below" tab to close, nothing to sleep.
  const last = tab(3);
  const tabs = [tab(1, { pinned: true }), tab(2, { pinned: true }), last];
  const menu = tabMenu(last, tabs, 0, null);
  assert.equal(entry(menu, 'closeOthers').disabled, true);
  assert.equal(entry(menu, 'closeBelow').disabled, true);
  assert.equal(entry(menu, 'closeAbove').disabled, true); // Pinned tabs above only.
  assert.equal(entry(menu, 'sleepOthers').disabled, true);
  assert.equal(entry(menu, 'closeDuplicates').disabled, true);
  assert.equal(entry(menu, 'moveToNewWindow').disabled, false);

  // A tab below exists, others are asleep already.
  const first = tab(1);
  const two = [first, tab(2, { sleeping: true })];
  const m2 = tabMenu(first, two, 0, null);
  assert.equal(entry(m2, 'closeBelow').disabled, false);
  assert.equal(entry(m2, 'closeAbove').disabled, true);
  assert.equal(entry(tabMenu(two[1], two, 0, null), 'closeAbove').disabled, false);
  assert.equal(entry(m2, 'closeOthers').disabled, false);
  assert.equal(entry(m2, 'sleepOthers').disabled, true);

  // The only tab of the window.
  const only = tab(1);
  const m3 = tabMenu(only, [only], 0, null);
  assert.equal(entry(m3, 'moveToNewWindow').disabled, true);
  assert.equal(entry(m3, 'sleep').disabled, true);
  assert.equal(entry(tabMenu(tab(2, { sleeping: true }), two, 0, null), 'sleep').disabled, true);
});

test('"Never sleep this tab" is a toggle; "Sleep other tabs" counts only tabs that may sleep (MEM-009)', () => {
  const t = tab(1);
  const awake = tab(2, { keepAwake: true });
  let menu = tabMenu(t, [t, awake], 0, null);
  assert.equal(entry(menu, 'keepAwake').checked, false);
  assert.equal(entry(menu, 'sleepOthers').disabled, true); // The only other tab never sleeps.
  menu = tabMenu(awake, [t, awake], 0, null);
  assert.equal(entry(menu, 'keepAwake').checked, true);
  assert.equal(entry(menu, 'keepAwake').label, 'Never sleep this tab');
  assert.equal(entry(menu, 'sleep').disabled, false); // An explicit "Sleep tab" still works.
  // Pinned tabs have it too.
  const pin = tab(3, { pinned: true, keepAwake: true });
  assert.equal(entry(tabMenu(pin, [pin, t], 0, null), 'keepAwake').checked, true);
});

test('labels follow the tab state', () => {
  const t = tab(1, { muted: true, pinned: true });
  const menu = tabMenu(t, [t, tab(2)], 0, null);
  assert.equal(entry(menu, 'mute').label, 'Unmute tab');
  assert.equal(entry(menu, 'pin').label, 'Unpin');
});

test('favorites entry: from the lookup when known, else by scheme', () => {
  const t = tab(1);
  const tabs = [t, tab(2)];
  assert.deepEqual(entry(tabMenu(t, tabs, 0, null), 'favorite'), { action: 'favorite', label: 'Add to favorites', disabled: false });
  assert.equal(entry(tabMenu({ ...t, url: 'veyra://newtab/' }, tabs, 0, null), 'favorite').disabled, true);
  const fav = entry(tabMenu(t, tabs, 0, { bookmarkable: true, ids: [5, 6] }), 'favorite');
  assert.deepEqual(fav, { action: 'favorite', label: 'Remove from favorites', disabled: false });
  assert.equal(entry(tabMenu(t, tabs, 0, { bookmarkable: false, ids: [] }), 'favorite').disabled, true);
  // veyra:// internal pages can be favorites when the browser says so.
  assert.equal(entry(tabMenu({ ...t, url: 'veyra://history/' }, tabs, 0, { bookmarkable: true, ids: [] }), 'favorite').disabled, false);
});

test('duplicates: same URL without #fragment, at least one copy not pinned', () => {
  assert.equal(hasDuplicates([tab(1), tab(2)]), false);
  assert.equal(hasDuplicates([tab(1, { url: 'https://a.test/#x' }), tab(2, { url: 'https://a.test/' })]), true);
  assert.equal(hasDuplicates([tab(1, { url: 'https://a.test/', pinned: true }), tab(2, { url: 'https://a.test/', pinned: true })]), false);
  assert.equal(hasDuplicates([tab(1, { url: 'https://a.test/', pinned: true }), tab(2, { url: 'https://a.test/' })]), true);
  assert.equal(hasDuplicates([tab(1, { url: '' }), tab(2, { url: '' })]), false);
});

test('"Delete group" asks first above three tabs, or when the group holds every tab (GRP-005)', () => {
  const g = (n, others = 1) => [...Array.from({ length: n }, (_, i) => tab(i + 1, { group: 9 })), ...Array.from({ length: others }, (_, i) => tab(100 + i))];
  assert.equal(deleteGroupAsks(9, g(1)), false);
  assert.equal(deleteGroupAsks(9, g(3)), false);
  assert.equal(deleteGroupAsks(9, g(4)), true);
  // The whole window: closing the group closes it, so it asks even for one tab.
  assert.equal(deleteGroupAsks(9, g(1, 0)), true);
  assert.equal(deleteGroupAsks(9, g(2, 0)), true);
});

test('a renamed tab offers "Reset name" right after "Rename tab…" (TAB-014)', () => {
  const t = tab(2, { renamed: true });
  const tabs = [tab(1), t];
  const menu = labels(tabMenu(t, tabs, 0, null));
  assert.deepEqual(menu.slice(2, 6), ['Duplicate', 'Rename tab…', 'Reset name', 'Pin']);
  const pinned = labels(tabMenu({ ...t, pinned: true }, tabs, 0, null));
  assert.deepEqual(pinned.slice(1, 5), ['Duplicate', 'Rename tab…', 'Reset name', 'Unpin']);
  assert.equal(entry(tabMenu(tab(1), tabs, 0, null), 'resetName'), undefined);
});
