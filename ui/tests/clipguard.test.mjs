// Covers: SAFE-004 (the "Clipboard commands" settings row's parser of clipguard.get replies, docs/bridge/clipguard.md,
// which treats every reply as untrusted).
//
// Run with `npm test`. The module is transpiled with TypeScript; the bridge import is replaced by a stub.
import assert from 'node:assert/strict';
import { mkdirSync, readFileSync, writeFileSync } from 'node:fs';
import { test } from 'node:test';
import ts from 'typescript';

const dir = new URL('../node_modules/.cache/veyra-tests/', import.meta.url);
mkdirSync(dir, { recursive: true });
const src = readFileSync(new URL('../src/pages/settings/clipguardApi.ts', import.meta.url), 'utf8').replace(
  "import { api } from './api';",
  'const api = { call: async (cmd, args) => globalThis.__cgCall(cmd, args) };',
);
const js = ts.transpileModule(src, { compilerOptions: { target: ts.ScriptTarget.ES2022, module: ts.ModuleKind.ESNext } }).outputText;
const file = new URL('clipguard-api.mjs', dir);
writeFileSync(file, js);
const api = await import(file.href);

test('parseStatus: setting and allowed sites', () => {
  assert.deepEqual(api.parseStatus({ enabled: true, allowedSites: ['bun.sh', 'get.scoop.sh'] }), {
    enabled: true,
    allowedSites: ['bun.sh', 'get.scoop.sh'],
  });
  assert.deepEqual(api.parseStatus({ enabled: false, allowedSites: [] }), { enabled: false, allowedSites: [] });
});

test('parseStatus: bad entries are dropped, a missing setting reads as on', () => {
  const s = api.parseStatus({
    allowedSites: ['ok.example', 'ok.example', 'Bad.Example', '<img src=x>', 'a b', 7, null, 'x'.repeat(300), '[::1]'],
  });
  assert.equal(s.enabled, true);
  assert.deepEqual(s.allowedSites, ['ok.example', '[::1]']);
  assert.deepEqual(api.parseStatus({ enabled: true, allowedSites: 'nope' }).allowedSites, []);
  assert.throws(() => api.parseStatus(null));
  assert.throws(() => api.parseStatus([1]));
});

test('commands: clipguard.get / set / removeSite', async () => {
  const calls = [];
  globalThis.__cgCall = async (cmd, args) => {
    calls.push([cmd, args]);
    return { enabled: cmd !== 'clipguard.set', allowedSites: [] };
  };
  assert.equal((await api.clipGuard.get()).enabled, true);
  assert.equal((await api.clipGuard.setEnabled(false)).enabled, false);
  await api.clipGuard.removeSite('bun.sh');
  assert.deepEqual(calls, [
    ['clipguard.get', undefined],
    ['clipguard.set', { enabled: false }],
    ['clipguard.removeSite', { site: 'bun.sh' }],
  ]);
});
