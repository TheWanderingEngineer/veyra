// Covers: SEC-020 ("Always use secure connections": the warning page reads only an http:// URL from its address).
//
// Run with `npm test`.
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

const { parseInsecureSite, COPY } = await load('../src/pages/insecure-site/model.ts');
const q = (url) => `?url=${encodeURIComponent(url)}`;

test('the warning page takes an http:// URL and names its host', () => {
  assert.deepEqual(parseInsecureSite(q('http://example.com/a?b=1#c')), { url: 'http://example.com/a?b=1#c', host: 'example.com' });
  assert.deepEqual(parseInsecureSite(q('http://example.com:8080/')), { url: 'http://example.com:8080/', host: 'example.com:8080' });
  // What the browser builds (app/features/httpsonly/core/https_only.cc: %20 for spaces, every reserved char escaped).
  assert.equal(parseInsecureSite('?url=http%3A%2F%2Fexample.com%2Fa%20b').url, 'http://example.com/a b');
});

test('anything else is refused', () => {
  for (const bad of ['https://example.com/', 'javascript:alert(1)', 'veyra://settings/', 'data:text/html,x', 'file:///c:/', 'not a url', '']) {
    assert.deepEqual(parseInsecureSite(q(bad)), { url: '', host: '' }, bad);
  }
  assert.deepEqual(parseInsecureSite(''), { url: '', host: '' });
  assert.deepEqual(parseInsecureSite(q(`http://example.com/${'a'.repeat(5000)}`)), { url: '', host: '' });
});

test('the wording the owner asked for', () => {
  assert.equal(COPY.heading, "This site doesn't support a secure connection");
  assert.equal(COPY.explanation, 'Your internet provider or others on the network can see and change this page.');
  assert.equal(COPY.proceed, 'Continue to site');
  assert.equal(COPY.back, 'Go back');
});
