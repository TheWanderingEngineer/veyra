// Covers: UI-050 and every sidebar popover: one dismissal mechanism (src/lib/dismiss.ts) - what the browser process
// is told (sidebar.popup), the sidebar.dismiss event closing everything, Esc closing the most recent one.
//
// Run with `npm test` (the TypeScript source is transpiled in memory; the store and the document are stubs).
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { test } from 'node:test';
import ts from 'typescript';

const sent = [];
const featureListeners = new Map();
const keyListeners = [];
globalThis.__dismissStore = {
  send: (cmd, args) => (sent.push([cmd, args]), Promise.resolve(true)),
  onFeatureEvent: (name, fn) => (featureListeners.set(name, fn), () => featureListeners.delete(name)),
};
globalThis.document = { addEventListener: (type, fn) => type === 'keydown' && keyListeners.push(fn) };

const stub = `export const send = (...a) => globalThis.__dismissStore.send(...a);
export const onFeatureEvent = (...a) => globalThis.__dismissStore.onFeatureEvent(...a);`;
const source = readFileSync(new URL('../src/lib/dismiss.ts', import.meta.url), 'utf8').replace(
  "from './store.svelte'",
  `from 'data:text/javascript;base64,${Buffer.from(stub).toString('base64')}'`,
);
const js = ts.transpileModule(source, {
  compilerOptions: { module: ts.ModuleKind.ESNext, target: ts.ScriptTarget.ES2022 },
}).outputText;
const m = await import(`data:text/javascript;base64,${Buffer.from(js).toString('base64')}`);

const flush = () => new Promise((r) => setTimeout(r, 0));
const key = (k) => {
  const e = { key: k, defaultPrevented: false, preventDefault() { this.defaultPrevented = true; } };
  for (const fn of keyListeners) fn(e);
  return e;
};

test('reports open/closed once per change, after the current task', async () => {
  sent.length = 0;
  const off = m.dismissible(() => {});
  assert.deepEqual(sent, []); // Not synchronously: a menu replacing another reports once.
  await flush();
  assert.deepEqual(sent, [['sidebar.popup', { open: true }]]);
  // Another one opening while one is open: nothing new to say.
  const off2 = m.dismissible(() => {});
  await flush();
  assert.equal(sent.length, 1);
  off();
  off2();
  await flush();
  assert.deepEqual(sent.at(-1), ['sidebar.popup', { open: false }]);
  // Close + open in the same task: no flapping.
  const off3 = m.dismissible(() => {});
  await flush();
  sent.length = 0;
  off3();
  const off4 = m.dismissible(() => {});
  await flush();
  assert.deepEqual(sent, []);
  off4();
  await flush();
});

test('sidebar.dismiss closes every open menu, newest first, and nothing twice', async () => {
  const closed = [];
  const offs = [];
  offs.push(m.dismissible(() => (closed.push('a'), offs[0]())));
  offs.push(m.dismissible(() => (closed.push('b'), offs[1]())));
  await flush();
  sent.length = 0;
  featureListeners.get('sidebar.dismiss')({ reason: 'press' });
  assert.deepEqual(closed, ['b', 'a']);
  await flush();
  // The browser process stopped listening when it sent the event: no {open:false} echo needed.
  assert.deepEqual(sent, []);
  featureListeners.get('sidebar.dismiss')({ reason: 'press' });
  assert.deepEqual(closed, ['b', 'a']);
  // The next menu is reported again.
  const off = m.dismissible(() => {});
  await flush();
  assert.deepEqual(sent, [['sidebar.popup', { open: true }]]);
  off();
  await flush();
});

test('Esc closes the most recent menu unless a menu handled it', async () => {
  const closed = [];
  const offA = m.dismissible(() => closed.push('a'));
  const offB = m.dismissible(() => closed.push('b'));
  const handled = { key: 'Escape', defaultPrevented: true, preventDefault() {} };
  for (const fn of keyListeners) fn(handled);
  assert.deepEqual(closed, []);
  assert.equal(key('Enter').defaultPrevented, false);
  assert.equal(key('Escape').defaultPrevented, true);
  assert.deepEqual(closed, ['b']);
  key('Escape');
  assert.deepEqual(closed, ['b', 'a']);
  assert.equal(key('Escape').defaultPrevented, false); // Nothing open any more.
  offA();
  offB();
  await flush();
});

test('dismissAll closes everything', async () => {
  let n = 0;
  m.dismissible(() => n++);
  m.dismissible(() => n++);
  m.dismissAll();
  assert.equal(n, 2);
  m.dismissAll();
  assert.equal(n, 2);
  await flush();
});

test('observeMenus hears one open or close per task (UI sounds, SFX-001)', async () => {
  const heard = [];
  m.observeMenus((opened) => heard.push(opened));
  const off = m.dismissible(() => {});
  await flush();
  assert.deepEqual(heard, [true]);
  // Close + open in the same task (a menu replacing another): it counts as opening.
  off();
  const off2 = m.dismissible(() => {});
  await flush();
  assert.deepEqual(heard, [true, true]);
  off2();
  await flush();
  assert.deepEqual(heard, [true, true, false]);
  // Esc and sidebar.dismiss close too; with nothing open nothing is heard.
  m.dismissible(() => {});
  await flush();
  key('Escape');
  await flush();
  m.dismissible(() => {});
  m.dismissible(() => {});
  await flush();
  featureListeners.get('sidebar.dismiss')({ reason: 'press' });
  await flush();
  m.dismissAll();
  await flush();
  assert.deepEqual(heard, [true, true, false, true, false, true, false]);
  m.observeMenus(() => {});
});
