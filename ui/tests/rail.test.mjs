// Covers: VT-002 (the collapsed tab panel's icon rail): the rail's "Expand sidebar" button (PanelChrome.svelte,
// rendered on the server side with the store stubbed), menus opened from the rail getting the panel's full width
// over the page (the sidebar.popup / sidebar.peek contract of ui/BRIDGE.md, as the development mock plays it;
// the browser process side is checked by the window self-test, app/core/window_selftest.cc), menus never shown cut
// down to the rail (styles/rail.css) and the tab menu following its row once the panel opened (TabMenu.svelte).
//
// Run with `npm test`. Components are compiled with svelte/compiler (server output) into node_modules/.cache.
import assert from 'node:assert/strict';
import { mkdirSync, readFileSync, writeFileSync } from 'node:fs';
import { test } from 'node:test';
import { compile } from 'svelte/compiler';
import { render } from 'svelte/server';
import ts from 'typescript';

const read = (path) => readFileSync(new URL(path, import.meta.url), 'utf8');
const transpile = (code) =>
  ts.transpileModule(code, {
    compilerOptions: { module: ts.ModuleKind.ESNext, target: ts.ScriptTarget.ES2022, verbatimModuleSyntax: true },
  }).outputText;
const dataUrl = (code) => `data:text/javascript;base64,${Buffer.from(code).toString('base64')}`;
const dir = new URL('../node_modules/.cache/veyra-tests/', import.meta.url);
mkdirSync(dir, { recursive: true });

/** A component compiled for the server, its imports replaced by |imports| (specifier -> URL). */
async function component(path, name, imports) {
  let src = read(path).replace(/<script lang="ts">([\s\S]*?)<\/script>/, (_m, code) => `<script>${transpile(code)}</script>`);
  for (const [from, to] of Object.entries(imports)) src = src.replaceAll(`'${from}'`, `'${to}'`);
  const { js } = compile(src, { generate: 'server', filename: name, runes: true });
  const file = new URL(`rail-${name}.mjs`, dir);
  writeFileSync(file, js.code);
  return (await import(file.href)).default;
}

// Windows shortcuts (Node 20 has no navigator; later versions report the host's platform).
if (typeof navigator === 'undefined' || /mac/i.test(navigator.platform)) {
  Object.defineProperty(globalThis, 'navigator', { value: { platform: 'Win32' }, configurable: true });
}
// The store and the panel helpers, stubbed.
globalThis.__railTest = { ui: { rail: true, layout: { width: 264 } }, sent: [] };
const store = dataUrl(`export const ui = globalThis.__railTest.ui;
export const send = (cmd, args) => (globalThis.__railTest.sent.push([cmd, args]), Promise.resolve(true));
export const onFeatureEvent = () => () => {};`);
const noop = dataUrl('export const startFrameColors = () => {}, grip = () => {}, gripKey = () => {}, hover = () => {}, focusOut = () => {}, startSidebarBasics = () => () => {}, startSyncTabs = () => () => {}, startReadingList = () => () => {}, startAgent = () => () => {}, startExtensionMenu = () => () => {};');
const icons = new URL('rail-icons.mjs', dir);
writeFileSync(icons, transpile(read('../src/lib/icons.ts')));
const Icon = await component('../src/components/Icon.svelte', 'Icon', { '../lib/icons': icons.href });
const iconFile = new URL('rail-Icon.mjs', dir).href;
void Icon;
const PanelChrome = await component('../src/components/PanelChrome.svelte', 'PanelChrome', {
  './Icon.svelte': iconFile,
  './synctabs/host': noop,
  './readinglist/host': noop,
  './agent/host.svelte': noop,
  './extensions/hook': noop,
  '../lib/panel': noop,
  '../lib/store.svelte': store,
  '../lib/sidebarBasics': noop,
  // Custom keys (KEY-002): the default ones here.
  '../lib/commandKeys.svelte': dataUrl('export const keysOf = (_id, fallback) => fallback;'),
});

test('the rail starts with a labelled "Expand sidebar" button, then the search button', () => {
  globalThis.__railTest.ui.rail = true;
  const out = render(PanelChrome, {}).body;
  const expand = out.indexOf('aria-label="Expand sidebar"');
  const search = out.indexOf('aria-label="Search or enter address"');
  assert.ok(expand > 0 && search > expand, out);
  const button = out.slice(out.lastIndexOf('<button', expand), out.indexOf('</button>', expand));
  assert.match(button, /class="icon-button rail-btn rail-expand/);
  assert.match(button, /title="Expand sidebar \(Ctrl\+Shift\+,\)"/);
  assert.match(button, /aria-keyshortcuts="Control\+Shift\+Comma"/);
  assert.match(button, /<svg class="icon"/); // A panel-with-arrow icon, not the old small chevron.
  assert.doesNotMatch(out, /class="grip[ "]/);
});

test('expanded: the resize handle instead of the rail buttons', () => {
  globalThis.__railTest.ui.rail = false;
  const out = render(PanelChrome, {}).body;
  assert.match(out, /class="grip[ "]/);
  assert.doesNotMatch(out, /Expand sidebar/);
  globalThis.__railTest.ui.rail = true;
});

test('the expand button and a double-click on empty rail space send sidebar.setCollapsed {collapsed: false}', () => {
  const src = read('../src/components/PanelChrome.svelte');
  assert.match(src, /const expand = \(\) => send\('sidebar\.setCollapsed', \{ collapsed: false \}\);/);
  assert.match(src, /class="icon-button rail-btn rail-expand"[\s\S]*?onclick=\{expand\}/);
  // Double-click: only in the rail, never on a control, a tab, a menu or the window's drag area.
  assert.match(src, /addEventListener\('dblclick', dbl\)/);
  assert.match(src, /if \(ui\.rail && !\(e\.target as Element\)\.closest\('button, input, a, \[data-key\], \[role="menu"\], \[role="dialog"\], \.spacer, \.lights'\)\) void expand\(\);/);
});

test('rail.css: the expand button comes first, every control is 40 px wide, menus never show cut down to the rail', () => {
  const css = read('../src/styles/rail.css');
  assert.match(css, /:root\[data-rail\] \.rail-expand \{[^}]*order: -1;/);
  assert.match(css, /:root\[data-rail\] :is\(\.nav, \.footer\) \.icon-button,\s*:root\[data-rail\] \.rail-btn \{\s*width: 40px;/);
  assert.match(css, /:root\[data-rail\] \.scroller \.tabs \{\s*grid-template-columns: 1fr;/);
  // While the view is rail-narrow (before the panel opened over the page): invisible but focusable.
  assert.match(css, /@media \(max-width: 120px\) \{\s*:root \.sidebar :is\(\[role='menu'\], \[role='dialog'\], \[role='listbox'\]\) \{\s*opacity: 0;\s*pointer-events: none;/);
  assert.doesNotMatch(css, /visibility: hidden/);
  // Then the items take no clicks for a moment (a double-click on a rail button picks nothing); the menu itself does.
  assert.match(css, /@keyframes rail-menu-hold \{\s*from,\s*to \{\s*pointer-events: none;/);
  assert.match(css, /:root\[data-peek\] \.sidebar :is\(\[role='menu'\], \[role='dialog'\], \[role='listbox'\]\) > \* \{\s*animation: rail-menu-hold 350ms;/);
  assert.match(read('../src/components/PanelChrome.svelte'), /toggleAttribute\('data-peek', ui\.layout\.collapsed && ui\.layout\.peek\)/);
});

test('the tab menu opened from the rail moves next to its row once the panel opened over the page', () => {
  const src = read('../src/components/TabMenu.svelte');
  assert.match(src, /const fromRail = ui\.rail;/);
  assert.match(src, /fromRail && !ui\.rail \? document\.querySelector<HTMLElement>\(`\.scroller \[data-key="\$\{kind\[0\]\}\$\{id\}"\]`\)/);
  assert.match(src, /onresize=\{place\}/);
});

// The development mock plays the browser process's side of the contract (ui/BRIDGE.md: sidebar.popup).
globalThis.location = { search: '?rail' };
globalThis.document = { body: { style: {} } };
globalThis.window = globalThis;
const stubs = {
  './profiles-mock': dataUrl('export const mockProfiles = () => [], onMockProfilesChanged = () => {}, profilesMock = () => null;'),
  './passwordsMock': dataUrl('export const passwordsMock = () => null;'),
  './shieldsMock': dataUrl('export const shieldsMock = () => null, shieldsSettings = () => ({});'),
  './updateMock': dataUrl('export const updateMock = () => ({});'),
  '../components/synctabs/synctabsMock': dataUrl('export const synctabsMock = () => ({});'),
};
let mockSrc = transpile(read('../src/lib/mock.ts'));
for (const [from, to] of Object.entries(stubs)) mockSrc = mockSrc.replaceAll(`'${from}'`, `'${to}'`);
const { createMockCefQuery } = await import(dataUrl(mockSrc));

const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const query = createMockCefQuery();
const layouts = [];
query({
  request: JSON.stringify({ v: 1, cmd: 'events.subscribe', args: {} }),
  persistent: true,
  onSuccess: (r) => {
    const e = JSON.parse(r);
    if (e.event === 'layout') layouts.push(e.data);
  },
  onFailure: () => {},
});
const cmd = (name, args) =>
  new Promise((res, rej) => query({ request: JSON.stringify({ v: 1, cmd: name, args }), onSuccess: res, onFailure: (c, m) => rej(new Error(`${c} ${m}`)) }));
const last = () => layouts.at(-1);
/** Waits (up to 1 s) until |n| layout events arrived; the mock answers and emits from timers. */
const events = async (n) => {
  for (let i = 0; i < 100 && layouts.length < n; i++) await sleep(10);
  assert.equal(layouts.length, n);
};

test('mock: a menu opened from the rail opens the panel over the page until shortly after it closes', async () => {
  await events(1);
  assert.deepEqual(last(), { collapsed: true, peek: false, expandOnHover: false, width: 264, inset: 0 }); // ?rail
  assert.equal(document.body.style.width, '52px');
  await cmd('sidebar.popup', { open: true });
  await events(2);
  assert.equal(last().peek, true);
  assert.equal(document.body.style.width, '264px');
  // The pointer leaves while the menu is open: the panel stays.
  await cmd('sidebar.peek', { open: false });
  // The menu closes and another opens right away (main menu -> a sheet): no flapping.
  await cmd('sidebar.popup', { open: false });
  await sleep(50);
  await cmd('sidebar.popup', { open: true });
  await sleep(200);
  assert.equal(layouts.length, 2);
  // The last one closes: the rail comes back shortly after.
  await cmd('sidebar.popup', { open: false });
  assert.equal(last().peek, true);
  await events(3);
  assert.equal(last().peek, false);
  assert.equal(document.body.style.width, '52px');
});

test('mock: the expand button command expands; a menu in the expanded panel changes nothing', async () => {
  await cmd('sidebar.setCollapsed', { collapsed: false });
  await events(4);
  assert.deepEqual([last().collapsed, last().peek], [false, false]);
  const before = layouts.length;
  await cmd('sidebar.popup', { open: true });
  await cmd('sidebar.popup', { open: false });
  await sleep(200);
  assert.equal(layouts.length, before);
  await assert.rejects(cmd('sidebar.peek', { open: true }), /not collapsed/);
});
