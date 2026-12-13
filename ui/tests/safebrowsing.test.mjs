// Covers: SAFE-003 (the dangerous-site warning page reads its address as text only) and SAFE-001 (the settings
// row's parser of safebrowsing.get replies, docs/bridge/safebrowsing.md, which treats every reply as untrusted).
//
// Run with `npm test`. The modules are transpiled with TypeScript; the bridge import is replaced by a stub.
import assert from 'node:assert/strict';
import { mkdirSync, readFileSync, writeFileSync } from 'node:fs';
import { test } from 'node:test';
import ts from 'typescript';

const dir = new URL('../node_modules/.cache/veyra-tests/', import.meta.url);
mkdirSync(dir, { recursive: true });
const load = async (path, name, replace = (s) => s) => {
  const src = replace(readFileSync(new URL(path, import.meta.url), 'utf8'));
  const js = ts.transpileModule(src, { compilerOptions: { target: ts.ScriptTarget.ES2022, module: ts.ModuleKind.ESNext } }).outputText;
  const file = new URL(name, dir);
  writeFileSync(file, js);
  return import(file.href);
};
const page = await load('../src/pages/dangerous/model.ts', 'safebrowsing-page.mjs');
const api = await load('../src/pages/settings/safebrowsingApi.ts', 'safebrowsing-api.mjs', (s) =>
  s.replace("import { api } from './api';", 'const api = { call: async (cmd, args) => globalThis.__sbCall(cmd, args) };'),
);

const q = (o) => '?' + new URLSearchParams(o).toString();

test('warning page: host, threat and wording from its address', () => {
  const info = page.parseWarningInfo(q({ url: 'https://login.evil.example/a?b=1', threat: 'phishing', match: 'host' }));
  assert.deepEqual(info, { url: 'https://login.evil.example/a?b=1', host: 'login.evil.example', threat: 'phishing', byUrl: false });
  const copy = page.copyFor(info);
  assert.equal(copy.heading, 'Dangerous site');
  assert.deepEqual(page.explanationParts(copy, info), { before: '', host: 'login.evil.example', after: ' is on a list of phishing sites.' });

  const mal = page.parseWarningInfo(q({ url: 'http://files.example:8080/x.zip', threat: 'malware', match: 'url' }));
  assert.equal(mal.threat, 'malware');
  assert.equal(mal.byUrl, true);
  const parts = page.explanationParts(page.copyFor(mal), mal);
  assert.equal(parts.before + parts.host + parts.after, 'This page on files.example is on a list of malware sites.');
});

test('warning page: bad addresses are dropped, unknown threats read as phishing', () => {
  for (const url of ['javascript:alert(1)', 'data:text/html,x', 'veyra://settings/', 'https://a.example/\n', 'x'.repeat(5000), '']) {
    const info = page.parseWarningInfo(q({ url, threat: 'other' }));
    assert.equal(info.url, '', url);
    assert.equal(info.host, '');
    assert.equal(info.threat, 'phishing');
  }
  const info = page.parseWarningInfo('');
  const parts = page.explanationParts(page.copyFor(info), info);
  assert.equal(parts.before, 'This site is on a list of phishing sites.');
});

test('settings: parseStatus validates every field', () => {
  const s = api.parseStatus({
    enabled: true,
    loaded: true,
    updating: false,
    lastCheck: 1_800_000_000_000,
    lists: [
      { id: 'phishing', name: 'Phishing sites', threat: 'phishing', homepage: 'https://gitlab.com/x', license: 'CC BY-SA 4.0', sources: 'OpenPhish', present: true, entries: 40123, updated: 1_800_000_000_000, error: '' },
      { id: 'malware', name: 'Malware sites', threat: 'evil', homepage: 'javascript:alert(1)', present: 'yes', entries: -5, updated: 'x', error: 7 },
      'junk',
    ],
  });
  assert.equal(s.enabled, true);
  assert.equal(s.lists.length, 2);
  assert.equal(s.lists[0].entries, 40123);
  assert.equal(s.lists[1].threat, 'phishing');
  assert.equal(s.lists[1].homepage, '');
  assert.equal(s.lists[1].present, false);
  assert.equal(s.lists[1].entries, 0);
  assert.equal(s.lists[1].updated, 0);
  assert.equal(s.lists[1].error, '');
  assert.deepEqual(api.parseStatus({}).lists, []);
  assert.throws(() => api.parseStatus(null));
  assert.throws(() => api.parseStatus([]));
});

test('settings: list lines and ages', () => {
  const now = 1_800_000_000_000;
  assert.equal(api.ago(now - 10_000, now), 'just now');
  assert.equal(api.ago(now - 5 * 60_000, now), '5 minutes ago');
  assert.equal(api.ago(now - 60 * 60_000, now), '1 hour ago');
  assert.equal(api.ago(now - 3 * 86_400_000, now), '3 days ago');
  const l = { present: true, entries: 1234, updated: now - 2 * 3_600_000, error: '' };
  assert.equal(api.listLine(l, now), '1,234 entries, updated 2 hours ago');
  assert.equal(api.listLine({ ...l, error: 'HTTP 503' }, now), '1,234 entries, updated 2 hours ago. Last update failed: HTTP 503');
  assert.equal(api.listLine({ ...l, present: false }, now), 'Not downloaded yet');
  assert.equal(api.listLine({ ...l, present: false, error: 'network error' }, now), 'Not downloaded yet (network error)');
});

test('settings: commands', async () => {
  const calls = [];
  globalThis.__sbCall = async (cmd, args) => {
    calls.push([cmd, args]);
    return { enabled: false, lists: [] };
  };
  assert.equal((await api.safeBrowsing.setEnabled(false)).enabled, false);
  await api.safeBrowsing.update();
  assert.deepEqual(calls, [['safebrowsing.set', { enabled: false }], ['safebrowsing.update', undefined]]);
});
