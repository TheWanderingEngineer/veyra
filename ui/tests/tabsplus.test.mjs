// Covers: TAB-011 (selecting several tabs: Ctrl/Cmd-click, Shift-click ranges, Shift+Up/Down, pruning; the menu of
// a selection), TAB-008 (when the hover card shows and hides: first delay, instant between tabs, warm period, press
// dismisses), TAB-012 (how two URLs are compared for "already open" / "Close duplicate tabs"), TAB-006 ("Close tabs
// above")
//
// Run with `npm test` (the TypeScript sources are transpiled in memory with the typescript package).
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { test } from 'node:test';
import ts from 'typescript';

const load = async (path) => {
  // protocol.ts re-exports the version from a sibling module: not needed here.
  const source = readFileSync(new URL(path, import.meta.url), 'utf8').replace(/^export \{ PROTOCOL_VERSION \}.*$/m, '');
  const js = ts.transpileModule(source, {
    compilerOptions: { module: ts.ModuleKind.ESNext, target: ts.ScriptTarget.ES2022 },
  }).outputText;
  return import(`data:text/javascript;base64,${Buffer.from(js).toString('base64')}`);
};

const sel = await load('../src/lib/tabSelection.ts');
const hover = await load('../src/lib/hoverDelay.ts');
const { selectionMenu, page, hasDuplicates } = await load('../src/components/tabMenuModel.ts');

const order = [1, 2, 3, 4, 5, 6];

test('Ctrl/Cmd-click: the active tab and the clicked one, then toggles; never a single tab', () => {
  let s = sel.toggle(sel.EMPTY, 4, 2, order);
  assert.deepEqual(s, { ids: [2, 4], anchor: 4 });
  s = sel.toggle(s, 6, 2, order);
  assert.deepEqual(s.ids, [2, 4, 6]);
  s = sel.toggle(s, 2, 2, order);
  assert.deepEqual(s.ids, [4, 6]);
  // Down to one tab: no selection.
  s = sel.toggle(s, 6, 2, order);
  assert.deepEqual(s.ids, []);
  // Ctrl-click on the active tab alone selects nothing.
  assert.deepEqual(sel.toggle(sel.EMPTY, 2, 2, order).ids, []);
});

test('Shift-click: the range from the anchor (else the active tab); Ctrl+Shift adds it', () => {
  let s = sel.range(sel.EMPTY, 5, 2, order);
  assert.deepEqual(s.ids, [2, 3, 4, 5]);
  assert.equal(s.anchor, 2);
  // The anchor stays: another Shift-click spans from it again (upwards too).
  s = sel.range(s, 1, 2, order);
  assert.deepEqual(s.ids, [1, 2]);
  // Ctrl-click sets the anchor; Ctrl+Shift-click adds a range to the selection.
  s = sel.toggle(sel.EMPTY, 5, 1, order);
  assert.deepEqual(s.ids, [1, 5]);
  s = sel.range(s, 6, 1, order, true);
  assert.deepEqual(s.ids, [1, 5, 6]);
  // A tab the list does not show (collapsed group) is never picked.
  assert.deepEqual(sel.range(sel.EMPTY, 6, 1, [1, 2, 6]).ids, [1, 2, 6]);
  assert.deepEqual(sel.range(sel.EMPTY, 9, 1, order), sel.EMPTY);
});

test('Shift+Up/Down extend from the focused tab; closed tabs drop out', () => {
  let s = sel.extend(sel.EMPTY, 3, 4, 1, order);
  assert.deepEqual(s.ids, [3, 4]);
  s = sel.extend(s, 4, 5, 1, order);
  assert.deepEqual(s.ids, [3, 4, 5]);
  s = sel.extend(s, 5, 4, 1, order);
  assert.deepEqual(s.ids, [3, 4]);
  assert.deepEqual(sel.prune({ ids: [3, 4, 5], anchor: 3 }, [1, 3, 5]), { ids: [3, 5], anchor: 3 });
  assert.deepEqual(sel.prune({ ids: [3, 4], anchor: 4 }, [1, 3]), { ids: [], anchor: null });
  const same = { ids: [1, 2], anchor: 1 };
  assert.equal(sel.prune(same, order), same);
});

test('the selection menu counts the tabs and adapts to their state', () => {
  const t = (id, more = {}) => ({ id, url: `https://t${id}.test/`, pinned: false, muted: false, sleeping: false, group: null, ...more });
  const all = [t(1, { pinned: true }), t(2), t(3, { group: 7 }), t(4, { url: 'veyra://newtab/' }), t(5)];
  const labels = (m) => m.map((e) => (e ? e.label : '—'));
  const menu = selectionMenu([all[1], all[2], all[3]], all, 1, 2);
  assert.deepEqual(labels(menu), [
    'Reload 3 tabs',
    'Pin 3 tabs',
    'Mute 3 tabs',
    '—',
    'Add 3 tabs to new group',
    'Add to group…',
    'Remove from group',
    'Move 3 tabs to new window',
    '—',
    'Sleep 3 tabs',
    'Bookmark 2 tabs',
    '—',
    'Clear selection',
    'Close 3 tabs',
  ]);
  // All pinned and muted: the other way; no group entries to use.
  const pm = selectionMenu([t(1, { pinned: true, muted: true }), t(2, { pinned: true, muted: true })], all, 0);
  const by = (m, a) => m.find((e) => e?.action === a);
  assert.equal(by(pm, 'pinMany').label, 'Unpin 2 tabs');
  assert.equal(by(pm, 'muteMany').label, 'Unmute 2 tabs');
  assert.equal(by(pm, 'newGroupMany').disabled, true);
  assert.equal(by(pm, 'addToGroupMany'), undefined);
  // Every tab of the window: nothing would stay in it.
  assert.equal(by(selectionMenu(all, all, 1, 2), 'moveManyToNewWindow').disabled, true);
  // Only sleeping tabs and the active one of a fully selected window: nothing to put to sleep.
  const two = [t(1), t(2, { sleeping: true })];
  assert.equal(by(selectionMenu(two, two, 0, 1), 'sleepMany').disabled, true);
  assert.equal(by(selectionMenu([t(9, { url: 'veyra://history/' }), t(8, { url: 'file:///x' })], all, 0), 'bookmarkMany').disabled, true);
});

test('pages compare without fragment, case of scheme and host, default port and a trailing slash', () => {
  assert.equal(page('HTTPS://Example.COM:443/a/?q=1#top'), 'https://example.com/a?q=1');
  assert.equal(page('http://example.com:80'), 'http://example.com');
  assert.equal(page('https://example.com/'), page('https://example.com'));
  assert.equal(page('https://User@Example.com/Path/'), 'https://User@example.com/Path');
  assert.notEqual(page('https://example.com/a'), page('https://example.com/A')); // The path's case counts.
  assert.notEqual(page('https://example.com/?a=1'), page('https://example.com/?a=2'));
  assert.notEqual(page('http://example.com/'), page('https://example.com/'));
  assert.equal(page('veyra://newtab/'), 'veyra://newtab');
  assert.equal(page('about:blank'), 'about:blank');
  const t = (id, url) => ({ id, url, pinned: false, muted: false, sleeping: false, group: null });
  assert.equal(hasDuplicates([t(1, 'https://a.test'), t(2, 'https://A.test/')]), true);
});

test('the state and layout events carry the picture number and focus mode (optional fields)', async () => {
  const { parseEvent } = await load('../src/lib/protocol.ts');
  const nav = { canGoBack: false, canGoForward: false, loading: false, url: '', secure: false };
  const tab = { id: 1, title: 'A', url: 'https://a.test/', loading: false, favicon: null };
  const state = (extra) => parseEvent(JSON.stringify({ event: 'state', data: { tabs: [{ ...tab, ...extra }], activeId: 1, nav } }));
  assert.equal(state({ thumb: 7 }).data.tabs[0].thumb, 7);
  assert.equal(state({}).data.tabs[0].thumb, 0);
  assert.equal(state({ thumb: 'x' }).data.tabs[0].thumb, 0);
  const layout = (extra) =>
    parseEvent(JSON.stringify({ event: 'layout', data: { collapsed: false, peek: false, expandOnHover: false, width: 264, inset: 0, ...extra } }));
  assert.equal(layout({ zen: true }).data.zen, true);
  assert.equal(layout({}).data.zen, false);
  assert.equal(layout({ zen: 1 }).data.zen, false);
});

/** A manual clock: timers fire only when advance() passes their due time. */
function fakeClock() {
  let now = 0;
  let next = 1;
  const timers = new Map();
  return {
    set(fn, ms) {
      const id = next++;
      timers.set(id, { fn, at: now + ms });
      return id;
    },
    clear(id) {
      timers.delete(id);
    },
    now: () => now,
    advance(ms) {
      const end = now + ms;
      for (;;) {
        const due = [...timers.entries()].filter(([, t]) => t.at <= end).sort((a, b) => a[1].at - b[1].at)[0];
        if (!due) break;
        timers.delete(due[0]);
        now = due[1].at;
        due[1].fn();
      }
      now = end;
    },
  };
}

test('hover card: waits on the first tab, follows at once, hides after leaving, stays warm a moment', () => {
  const clock = fakeClock();
  const log = [];
  const h = hover.createHoverIntent((id) => log.push(`show ${id}`), () => log.push('hide'), clock);
  h.enter(1);
  clock.advance(hover.SHOW_DELAY - 1);
  assert.deepEqual(log, []);
  // Passing over another tab restarts the wait.
  h.enter(2);
  clock.advance(hover.SHOW_DELAY - 1);
  assert.deepEqual(log, []);
  clock.advance(1);
  assert.deepEqual(log, ['show 2']);
  // While shown: the next tab right away (the gap between rows does not hide it).
  h.leave();
  clock.advance(hover.HIDE_DELAY / 2);
  h.enter(3);
  clock.advance(hover.SWITCH_DELAY);
  assert.deepEqual(log, ['show 2', 'show 3']);
  assert.equal(h.shown, 3);
  // Leaving the list hides it; back within WARM_MS shows at once.
  h.leave();
  clock.advance(hover.HIDE_DELAY);
  assert.deepEqual(log.at(-1), 'hide');
  clock.advance(hover.WARM_MS / 2);
  h.enter(4);
  clock.advance(hover.SWITCH_DELAY);
  assert.equal(h.shown, 4);
  // A press hides it at once and the next card waits the full delay.
  h.dismiss();
  assert.equal(h.shown, null);
  h.enter(5);
  clock.advance(hover.SWITCH_DELAY);
  assert.equal(h.shown, null);
  clock.advance(hover.SHOW_DELAY);
  assert.equal(h.shown, 5);
  // Leaving before the delay ends shows nothing.
  h.dismiss();
  h.enter(6);
  h.leave();
  clock.advance(hover.SHOW_DELAY * 2);
  assert.equal(h.shown, null);
});
