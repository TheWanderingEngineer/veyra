// Covers: WRK-001 (the sidebar "new" menu: its items and sections, the stored order and hidden items, Customize's
// moves within a section, the pref normalized like the browser does: app/features/workspace/core/workspace_menu.cc)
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

const m = await load('../src/components/workspace/menuModel.ts');
const ids = (entries) => entries.map((e) => (e.shown ? e.id : `!${e.id}`)).join(',');

test('the menu lists the owner\'s items: five workspace kinds, then Vault and Stash', () => {
  assert.deepEqual(
    m.MENU_ITEMS.map((d) => `${d.section}:${d.label}`),
    [
      'workspace:Kanban Board',
      'workspace:Canvas',
      'workspace:Mind Map',
      'workspace:Dashboard',
      'workspace:Pomodoro',
      'utilities:Vault',
      'utilities:Stash',
    ],
  );
  assert.equal(m.DEFAULT_MENU, 'kanban,canvas,mindmap,dashboard,pomodoro,vault,stash');
  assert.deepEqual(m.newTabKeys(true), { text: '⌘T', aria: 'Meta+T' });
  assert.deepEqual(m.newTabKeys(false), { text: 'Ctrl+T', aria: 'Control+T' });
});

test('the stored pref is normalized as the browser does', () => {
  assert.equal(ids(m.parseMenuPref('')), m.DEFAULT_MENU);
  assert.equal(ids(m.parseMenuPref(undefined)), m.DEFAULT_MENU);
  // The same case as tests/unit/workspace_test.cc NormalizesThePref.
  assert.equal(ids(m.parseMenuPref('pomodoro,!kanban,x,pomodoro,!!canvas,,stash')), 'pomodoro,!kanban,stash,canvas,mindmap,dashboard,vault');
  assert.equal(ids(m.parseMenuPref('!vault,!stash')), '!vault,!stash,kanban,canvas,mindmap,dashboard,pomodoro');
  assert.equal(ids(m.parseMenuPref(','.repeat(600) + 'kanban')), m.DEFAULT_MENU);
  const e = m.parseMenuPref('pomodoro,!kanban');
  assert.equal(m.menuPrefText(e), ids(e));
});

test('Customize moves an item only within its section and toggles it', () => {
  let e = m.parseMenuPref('vault,kanban,stash,canvas,mindmap,dashboard,pomodoro');
  assert.deepEqual(m.sectionEntries(e, 'utilities').map((x) => x.id), ['vault', 'stash']);
  // Kanban is first of its section: up does nothing; down swaps with Canvas although Stash sits between them.
  assert.equal(ids(m.moveEntry(e, 'kanban', -1)), ids(e));
  e = m.moveEntry(e, 'kanban', 1);
  assert.equal(ids(e), 'vault,canvas,stash,kanban,mindmap,dashboard,pomodoro');
  e = m.moveEntry(e, 'stash', -1);
  assert.equal(ids(e), 'stash,canvas,vault,kanban,mindmap,dashboard,pomodoro');
  assert.equal(ids(m.moveEntry(e, 'stash', -1)), ids(e));
  e = m.toggleEntry(e, 'canvas');
  assert.equal(ids(e), 'stash,!canvas,vault,kanban,mindmap,dashboard,pomodoro');
  e = m.toggleEntry(e, 'canvas');
  assert.equal(ids(e), 'stash,canvas,vault,kanban,mindmap,dashboard,pomodoro');
});

test('dragging places an item at an index of its section', () => {
  const e = m.parseMenuPref('');
  assert.equal(ids(m.placeEntry(e, 'pomodoro', 0)), 'pomodoro,kanban,canvas,mindmap,dashboard,vault,stash');
  assert.equal(ids(m.placeEntry(e, 'kanban', 99)), 'canvas,mindmap,dashboard,pomodoro,kanban,vault,stash');
  assert.equal(ids(m.placeEntry(e, 'stash', 0)), 'kanban,canvas,mindmap,dashboard,pomodoro,stash,vault');
  assert.equal(ids(m.placeEntry(e, 'mindmap', 2)), ids(e));
});

test('Recent and Recently deleted (WRK-007): workspace.list replies become rows, bad entries dropped', () => {
  const reply = {
    docs: [
      { id: '0123456789abcdef', kind: 'kanban', title: '  Board  ', modifiedMs: 5000, deletedMs: 9000 },
      { id: 'nope', kind: 'kanban', title: 'x', modifiedMs: 1 },
      { id: 'fedcba9876543210', kind: 'spreadsheet', title: 'x', modifiedMs: 1 },
      { id: '00000000000000aa', kind: 'mindmap', title: '', modifiedMs: 'x' },
    ],
  };
  assert.deepEqual(m.parseDocList(reply, false), [
    { id: '0123456789abcdef', kind: 'kanban', title: 'Board', at: 5000 },
    { id: '00000000000000aa', kind: 'mindmap', title: 'Mind map', at: 0 },
  ]);
  assert.equal(m.parseDocList(reply, true)[0].at, 9000);
  assert.equal(m.parseDocList(reply, false, 1).length, 1);
  assert.deepEqual(m.parseDocList(null, false), []);
  assert.deepEqual(m.parseDocList({ docs: 'x' }, false), []);
});

test('times are said simply', () => {
  const now = Date.UTC(2026, 11, 10, 12);
  assert.equal(m.timeAgo(0, now), '');
  assert.equal(m.timeAgo(now - 20_000, now), 'Just now');
  assert.equal(m.timeAgo(now + 5_000, now), 'Just now');
  assert.equal(m.timeAgo(now - 5 * 60_000, now), '5 min ago');
  assert.equal(m.timeAgo(now - 3 * 3_600_000, now), '3 h ago');
  assert.equal(m.timeAgo(now - 30 * 3_600_000, now), 'Yesterday');
  assert.equal(m.timeAgo(now - 4 * 86_400_000, now), '4 days ago');
  assert.match(m.timeAgo(now - 20 * 86_400_000, now, 'en-US'), /^Nov 20$/);
  assert.match(m.timeAgo(Date.UTC(2025, 2, 4, 12), now, 'en-US'), /^Mar 4, 2025$/);
});
