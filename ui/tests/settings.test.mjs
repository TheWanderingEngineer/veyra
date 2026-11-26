// Covers: UI-020, UI-022 (veyra://settings/: the routes of the settings document, the section registry, deep links
// and search). Regression: a click on a navigation entry (<a href="#privacy">) fires popstate in Chromium, and the
// router remounted the whole page on it, so the click reset the page instead of opening the section.
//
// Run with `npm test`. route.ts and sections.ts are transpiled with TypeScript; the lazy section imports are never
// called here.
import assert from 'node:assert/strict';
import { mkdirSync, readFileSync, writeFileSync } from 'node:fs';
import { test } from 'node:test';
import ts from 'typescript';

const dir = new URL('../node_modules/.cache/veyra-tests/', import.meta.url);
mkdirSync(dir, { recursive: true });
async function load(name) {
  const src = readFileSync(new URL(`../src/pages/settings/${name}.ts`, import.meta.url), 'utf8');
  const js = ts.transpileModule(src, { compilerOptions: { target: ts.ScriptTarget.ES2022, module: ts.ModuleKind.ESNext, verbatimModuleSyntax: true } }).outputText;
  const file = new URL(`settings-${name}.mjs`, dir);
  writeFileSync(file, js);
  return import(file.href);
}
const { needsRemount, routeOf } = await load('route');
const { SECTIONS, matchIds, resolveHash, searchWords } = await load('sections');

test('router: hash navigations never remount the settings page (the nav click bug)', () => {
  const settings = { route: 'settings', pathname: '/' };
  assert.equal(needsRemount(null, '/'), true, 'first mount');
  // location.pathname stays "/" for veyra://settings/#privacy, #shields, ...: popstate from a hash change.
  assert.equal(needsRemount(settings, '/'), false);
  assert.equal(needsRemount({ route: 'settings', pathname: '/' }, '/'), false);
  // Real route changes still switch pages.
  assert.equal(needsRemount(settings, '/site/'), true);
  const site = { route: 'site', pathname: '/site/' };
  assert.equal(needsRemount(site, '/'), true);
  assert.equal(needsRemount(site, '/site/'), false);
  assert.equal(needsRemount(site, '/site/https://a.example'), true);
  assert.equal(routeOf('/site/https://a.example'), 'site');
  assert.equal(routeOf('/'), 'settings');
});

test('main.ts routes through needsRemount', () => {
  const main = readFileSync(new URL('../src/pages/settings/main.ts', import.meta.url), 'utf8');
  assert.match(main, /if \(!needsRemount\(mounted, pathname\)\) return;/);
});

test('registry: unique section and entry ids, icons, lazy components', () => {
  const ids = new Set();
  for (const s of SECTIONS) {
    for (const id of [s.id, ...(s.entries ?? []).map((e) => e.id)]) {
      assert.ok(/^[a-z0-9-]{1,40}$/.test(id), `id ${id}`); // palette.openSettings accepts [a-z0-9-]{0,40}
      assert.ok(!ids.has(id), `duplicate id ${id}`);
      ids.add(id);
    }
    assert.ok(s.title && s.description && s.icon, s.id);
    assert.equal(typeof s.load, 'function');
  }
  // Every deep link used elsewhere in Veyra (app/, sidebar menus, palette) opens its own section.
  for (const id of ['profiles', 'appearance', 'search', 'default', 'startup', 'newtab', 'privacy', 'shields', 'downloads', 'memory', 'updates', 'system', 'about']) {
    assert.equal(resolveHash(`#${id}`).section.id, id);
    assert.equal(resolveHash(`#${id}`).anchor, null);
  }
});

test('deep links: rows open their section and scroll to the row; unknown hashes open the first section', () => {
  assert.deepEqual(
    [resolveHash('#webrtc').section.id, resolveHash('#webrtc').anchor],
    ['privacy', 'webrtc'],
  );
  assert.equal(resolveHash('#clear-history').section.id, 'privacy');
  assert.equal(resolveHash('#system-gpu').section.id, 'system');
  assert.equal(resolveHash('#theme').section.id, 'appearance');
  assert.equal(resolveHash('').section.id, SECTIONS[0].id);
  assert.equal(resolveHash('#nope').section.id, SECTIONS[0].id);
  assert.equal(resolveHash('#%E0%A4').section.id, SECTIONS[0].id); // malformed escape
});

test('search: words match entries with their section title; rows of other entries stay hidden', () => {
  assert.deepEqual(searchWords('  Third  COOKIES '), ['third', 'cookies']);
  const all = matchIds([]);
  assert.ok(SECTIONS.every((s) => all.has(s.id)), 'no words: everything');
  const cookies = matchIds(searchWords('cookie'));
  assert.ok(cookies.has('privacy') && cookies.has('third-party-cookies') && cookies.has('clear-data'));
  assert.ok(!cookies.has('webrtc') && !cookies.has('history-retention'));
  const gpu = matchIds(searchWords('gpu'));
  assert.deepEqual([...gpu].sort(), ['system', 'system-gpu']);
  // A section title matches all of its entries.
  const privacy = matchIds(searchWords('privacy security'));
  assert.ok(privacy.has('webrtc') && privacy.has('history-retention'));
  assert.equal(matchIds(searchWords('zzzz')).size, 0);
  // Autoplay lives in the site settings (entry: site-settings).
  assert.ok(matchIds(searchWords('autoplay')).has('site-settings'));
  // macOS: keep running after the last window closes (On startup; the row hides itself elsewhere).
  const keep = matchIds(searchWords('last window'));
  assert.ok(keep.has('startup') && keep.has('startup-keep-running') && !keep.has('startup-mode'));
});
