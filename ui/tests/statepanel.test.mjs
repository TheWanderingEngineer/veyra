// Covers: UI-009 (src/components/feedback/StatePanel.svelte: the shared empty / loading / error state, rendered on the
// server side here: roles, the delayed loading class, default titles and glyphs, the one action button)
//
// Run with `npm test`. The component is compiled with svelte/compiler (server output) into node_modules/.cache so
// its `svelte/internal/server` import resolves like in the app.
import assert from 'node:assert/strict';
import { mkdirSync, readFileSync, writeFileSync } from 'node:fs';
import { test } from 'node:test';
import { compile } from 'svelte/compiler';
import { render } from 'svelte/server';
import ts from 'typescript';

const src = readFileSync(new URL('../src/components/feedback/StatePanel.svelte', import.meta.url), 'utf8');
// svelte/compiler does not strip TypeScript: transpile the instance script first.
const plain = src.replace(/<script lang="ts">([\s\S]*?)<\/script>/, (_m, code) => {
  const js = ts.transpileModule(code, { compilerOptions: { target: ts.ScriptTarget.ES2022, verbatimModuleSyntax: true } }).outputText;
  return `<script>${js}</script>`;
});
const { js } = compile(plain, { generate: 'server', filename: 'StatePanel.svelte', runes: true });
const dir = new URL('../node_modules/.cache/veyra-tests/', import.meta.url);
mkdirSync(dir, { recursive: true });
const file = new URL('StatePanel.mjs', dir);
writeFileSync(file, js.code);
const { default: StatePanel } = await import(file.href);

const html = (props) => render(StatePanel, { props }).body;

test('loading: a status with the default title, hidden for its first 150 ms by the .loading class', () => {
  const out = html({ kind: 'loading' });
  assert.match(out, /class="state loading[^"]*"/);
  assert.match(out, /role="status"/);
  assert.match(out, /Loading…/);
  assert.match(out, /class="spinner/);
  assert.doesNotMatch(out, /<button/);
  const css = src.slice(src.indexOf('<style>'));
  assert.match(css, /\.loading\s*\{[^}]*animation:\s*appear 1ms 150ms backwards/);
});

test('error: an alert with the error glyph and one Try again button', () => {
  let ran = 0;
  const out = html({ kind: 'error', title: 'History could not be loaded', text: 'timeout', action: { label: 'Try again', run: () => ran++ } });
  assert.match(out, /role="alert"/);
  assert.match(out, /History could not be loaded/);
  assert.match(out, /<p class="text[^"]*">timeout<\/p>/);
  assert.equal(out.match(/<button/g)?.length, 1);
  assert.match(out, />Try again<\/button>/);
  assert.match(out, /d="M12 3\.5a8\.5/);
  assert.equal(ran, 0);
});

test('empty: no live role, a given glyph wins over the default tray, compact adds the row form', () => {
  const out = html({ glyph: 'M1 1h2', title: 'This folder is empty', compact: true });
  assert.doesNotMatch(out, /role=/);
  assert.match(out, /class="state empty[^"]*compact/);
  assert.match(out, /d="M1 1h2"/);
  assert.doesNotMatch(out, /<p class="text/);
});
