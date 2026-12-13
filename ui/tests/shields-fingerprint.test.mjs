// Covers: PRIV-018 (fingerprint protection in veyra://settings/#shields and the Shields panel): the parsers of
// shields.getSettings and of the tab state (docs/bridge/shields.md) for the fingerprint fields, which treat every
// reply as untrusted input, and the commands the settings page sends.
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
const { parseSettings, shields } = await load('../src/pages/settings/shieldsApi.ts', 'shields-api-fp.mjs', (s) =>
  s.replace("import { api } from './api';", 'const api = { call: async (cmd, args) => globalThis.__shieldsCall(cmd, args) };'),
);
const { parseTab } = await load('../src/components/shields/model.ts', 'shields-model-fp.mjs');

const base = { lists: [], level: 'standard' };

test('parseSettings: fingerprint protection and its exceptions', () => {
  const s = parseSettings({ ...base, fingerprinting: 'off', fingerprintAllow: ['maps.example', 5, ''] });
  assert.equal(s.fingerprinting, 'off');
  assert.deepEqual(s.fingerprintAllow, ['maps.example']);
  // Missing or unknown: Standard (the default), no exceptions.
  const d = parseSettings(base);
  assert.equal(d.fingerprinting, 'standard');
  assert.deepEqual(d.fingerprintAllow, []);
  assert.equal(parseSettings({ ...base, fingerprinting: 'strict' }).fingerprinting, 'standard');
});

test('settings commands', async () => {
  const calls = [];
  globalThis.__shieldsCall = async (cmd, args) => {
    calls.push([cmd, args]);
    return base;
  };
  await shields.setFingerprinting('off');
  await shields.setFingerprintSite('maps.example', true);
  assert.deepEqual(calls, [
    ['shields.setSettings', { fingerprinting: 'off' }],
    ['shields.setFingerprint', { host: 'maps.example', protect: true }],
  ]);
});

test('parseTab: the fingerprint switch', () => {
  const t = parseTab({ tabId: 3, host: 'maps.example', fingerprint: 2, fingerprintOn: false });
  assert.equal(t.fingerprint, 2);
  // An older reply without it, or junk: no switch.
  assert.equal(parseTab({ tabId: 3, host: 'a' }).fingerprint, 0);
  for (const bad of ['2', -1, true, null, {}]) assert.equal(parseTab({ tabId: 3, host: 'a', fingerprint: bad }).fingerprint, 0);
  // A shields.changed event keeps the rest.
  const u = parseTab({ fingerprint: 1 }, t);
  assert.equal(u.fingerprint, 1);
  assert.equal(u.host, 'maps.example');
});
