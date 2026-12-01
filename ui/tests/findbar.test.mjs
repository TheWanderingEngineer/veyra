// Covers: PG-002 (the find bar page of Alloy-style tabs, src/pages/findbar/model.ts: state events, Enter /
// Shift+Enter, the counter's spoken label, when the browser's text replaces the field's)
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

const { parseState, keyAction, counterLabel, takesText, buttonTitles } = await load('../src/pages/findbar/model.ts');

const event = (over = {}) => ({
  seq: 3,
  tab: 7,
  text: 'veyra',
  counter: '2/5',
  warn: false,
  focus: false,
  theme: 'dark',
  finish: 'glossy',
  params: { sheen: 40, bad: 'x' },
  private: true,
  mac: true,
  ...over,
});

test('parseState reads a findbar.state event', () => {
  const s = parseState(event());
  assert.deepEqual(s, {
    seq: 3,
    tab: 7,
    text: 'veyra',
    counter: '2/5',
    warn: false,
    focus: false,
    theme: 'dark',
    finish: 'glossy',
    params: { sheen: 40 },
    private: true,
    mac: true,
  });
  assert.equal(parseState(event({ counter: '' })).counter, '');
  assert.equal(parseState(event({ counter: '0/0', warn: true })).warn, true);
  // Defaults for missing optional fields.
  const bare = parseState({ seq: 1, tab: 1, text: '', counter: '' });
  assert.equal(bare.theme, 'system');
  assert.equal(bare.finish, 'matte');
  assert.equal(bare.focus, false);
  assert.equal(bare.private, false);
});

test('parseState refuses malformed events', () => {
  assert.equal(parseState(null), null);
  assert.equal(parseState([]), null);
  assert.equal(parseState(event({ seq: '1' })), null);
  assert.equal(parseState(event({ tab: null })), null);
  assert.equal(parseState(event({ text: 5 })), null);
  assert.equal(parseState(event({ counter: '3 of 5' })), null);
  assert.equal(parseState(event({ counter: '<b>1</b>/2' })), null);
});

test('Enter steps forward, Shift+Enter back, other keys do nothing', () => {
  const k = (key, mods = {}) => keyAction({ key, shiftKey: false, altKey: false, ctrlKey: false, metaKey: false, ...mods });
  assert.deepEqual(k('Enter'), { forward: true });
  assert.deepEqual(k('Enter', { shiftKey: true }), { forward: false });
  assert.equal(k('Enter', { metaKey: true }), null);  // Browser shortcuts keep theirs.
  assert.equal(k('Enter', { ctrlKey: true }), null);
  assert.equal(k('Enter', { altKey: true }), null);
  assert.equal(k('Enter', { isComposing: true }), null);  // An IME confirms its text.
  assert.equal(k('g', { metaKey: true }), null);  // Cmd+G: the window's command.
  assert.equal(k('a'), null);
  assert.equal(k('Escape'), null);  // The browser closes the bar.
});

test('counterLabel speaks the counter', () => {
  assert.equal(counterLabel('3/12'), 'Match 3 of 12');
  assert.equal(counterLabel('0/0'), 'No matches');
  assert.equal(counterLabel(''), '');
  assert.equal(counterLabel('x'), '');
});

test("the browser's text replaces the field only when it should", () => {
  const s = parseState(event());
  assert.equal(takesText(s, null, false), true);  // First state.
  assert.equal(takesText(s, 3, true), true);  // Another tab.
  assert.equal(takesText(s, 7, false), true);  // The field is not being edited.
  assert.equal(takesText(s, 7, true), false);  // Typing: a late reply must not undo keystrokes.
  assert.equal(takesText(parseState(event({ focus: true })), 7, true), true);  // Cmd+F with a selection.
});

test('button titles name the shortcuts of the platform', () => {
  assert.match(buttonTitles(true).next, /⌘G/);
  assert.match(buttonTitles(true).previous, /⇧⌘G/);
  assert.match(buttonTitles(false).previous, /Shift\+Enter/);
  assert.equal(buttonTitles(false).close, 'Close (Esc)');
});
