// Covers: TAB-016 (the "tabs.undo" event the undo toast reads), TAB-017 (ghost tab durations, the hover card's
// closing time, the menu's ghost entries; a ghost tab is never sent to another device), TAB-018 (the wire field the
// sidebar parses for ghosts; a shortened title keeps the full one in pageTitle)
//
// Run with `npm test` (the TypeScript source is transpiled in memory with the typescript package).
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { test } from 'node:test';
import ts from 'typescript';

const load = async (path) => {
  let source = readFileSync(new URL(path, import.meta.url), 'utf8');
  // protocol.ts re-exports the version from a sibling module: not needed here.
  source = source.replace(/^export \{ PROTOCOL_VERSION \}.*$/m, '');
  const js = ts.transpileModule(source, {
    compilerOptions: { module: ts.ModuleKind.ESNext, target: ts.ScriptTarget.ES2022 },
  }).outputText;
  return import(`data:text/javascript;base64,${Buffer.from(js).toString('base64')}`);
};

const { GHOST_DURATIONS, closesIn, ghostLine, parseUndo } = await load('../src/components/ghostModel.ts');
const { tabMenu } = await load('../src/components/tabMenuModel.ts');
const { parseEvent } = await load('../src/lib/protocol.ts');

const tab = (id, more = {}) => ({ id, url: `https://t${id}.test/`, pinned: false, muted: false, sleeping: false, group: null, ...more });
const entry = (menu, action) => menu.find((e) => e?.action === action);

test('the ghost durations match the C++ list and the setting', () => {
  const cc = readFileSync(new URL('../../app/core/tabs/ghost_tabs.h', import.meta.url), 'utf8');
  const ids = [...cc.matchAll(/\{"(\w+)", ([\d* ]+), "([^"]+)"\}/g)].map((m) => [m[1], eval(m[2]), m[3]]);
  assert.deepEqual(
    GHOST_DURATIONS.map((d) => [d.id, d.minutes, d.label]),
    ids,
  );
  assert.equal(GHOST_DURATIONS.length, 8);
});

test('the hover card says when a ghost tab closes', () => {
  const now = 1_000_000_000_000;
  assert.equal(closesIn(now + 30_000, now), 'soon');
  assert.equal(closesIn(now + 25 * 60_000, now), 'in 25 minutes');
  assert.equal(closesIn(now + 70 * 60_000, now), 'in about an hour');
  assert.equal(closesIn(now + 5 * 3_600_000, now), 'in about 5 hours');
  assert.equal(closesIn(now + 3 * 86_400_000, now), 'in 3 days');
  assert.equal(closesIn(now - 5, now), 'soon');
  assert.equal(ghostLine(0, now), '');
  assert.equal(ghostLine(undefined, now), '');
  assert.equal(ghostLine(now + 3 * 3_600_000, now), 'Ghost tab · closes in about 3 hours unless used');
});

test('the undo event is checked', () => {
  assert.equal(parseUndo({}), null);
  assert.equal(parseUndo({ canUndo: 'yes' }), null);
  assert.deepEqual(parseUndo({ canUndo: true, text: 'Tab closed', label: 'Undo close tab', toast: true, toastMs: 8000 }), {
    canUndo: true,
    text: 'Tab closed',
    label: 'Undo close tab',
    toast: true,
    toastMs: 8000,
  });
  // Odd durations fall back to 8 s; long texts are cut.
  const n = parseUndo({ canUndo: true, text: 'x'.repeat(200), toast: 1, toastMs: 1e9 });
  assert.equal(n.text.length, 80);
  assert.equal(n.toast, false);
  assert.equal(n.toastMs, 8000);
});

test('the tab menu offers ghost entries; a ghost tab is not sent to another device', () => {
  const plain = tab(1);
  const tabs = [plain, tab(2)];
  let menu = tabMenu(plain, tabs, 0, null, true);
  assert.equal(entry(menu, 'ghost').label, 'Make ghost tab');
  assert.equal(entry(menu, 'ghost').disabled, false);
  assert.equal(entry(menu, 'ghostTime'), undefined);
  assert.ok(!entry(menu, 'sendToDevice').disabled);
  // In a mirrored group (canGhost false) it cannot become one.
  menu = tabMenu(plain, tabs, 0, null, true, false, false);
  assert.equal(entry(menu, 'ghost').disabled, true);

  const ghost = tab(3, { ghost: 1_800_000_000_000 });
  menu = tabMenu(ghost, [ghost, plain], 0, null, true);
  assert.equal(entry(menu, 'ghost').label, 'Keep this tab');
  assert.equal(entry(menu, 'ghostTime').label, 'Close after…');
  assert.equal(entry(menu, 'sendToDevice').disabled, true);
  // Right after the sleep entries (and "Never sleep this tab", MEM-009).
  const at = menu.findIndex((e) => e?.action === 'sleepOthers');
  assert.deepEqual([menu[at + 1].action, menu[at + 2].action], ['keepAwake', 'ghost']);
  // A pinned ghost tab: after "Sleep tab".
  const pin = tab(4, { pinned: true, ghost: 5 });
  menu = tabMenu(pin, [pin, plain], 0, null);
  const s = menu.findIndex((e) => e?.action === 'sleep');
  assert.deepEqual([menu[s + 1].action, menu[s + 2].action, menu[s + 3].action], ['keepAwake', 'ghost', 'ghostTime']);
});

test('the state event carries the ghost closing time and the full page title', () => {
  const e = parseEvent(
    JSON.stringify({
      event: 'state',
      data: {
        tabs: [
          { id: 1, title: 'Inbox', pageTitle: 'Inbox (3) - me@example.com - Gmail', url: 'https://mail.google.com/', loading: false, favicon: null, ghost: 1_800_000_000_000 },
          { id: 2, title: 'b', url: 'https://b.test/', loading: false, favicon: null, ghost: true },
          { id: 3, title: 'c', url: 'https://c.test/', loading: false, favicon: null, ghost: -4 },
        ],
        activeId: 1,
        nav: { canGoBack: false, canGoForward: false, loading: false, url: '', secure: false },
      },
    }),
  );
  assert.ok(e, 'state parses');
  const [a, b, c] = e.data.tabs;
  assert.equal(a.ghost, 1_800_000_000_000);
  assert.equal(a.pageTitle, 'Inbox (3) - me@example.com - Gmail');
  assert.equal(b.ghost, 0);
  assert.equal(c.ghost, 0);
});
