// Covers: SHLD-002 (filter lists added by address in veyra://settings/#shields) and SEC-023 (pop-ups blocked:
// the Shields panel's count and per-site allow): the parsers of shields.getSettings / addList / setPopups replies
// and of the tab state (docs/bridge/shields.md), which treat every reply as untrusted input.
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
const { parseSettings, shields } = await load('../src/pages/settings/shieldsApi.ts', 'shields-api-v3.mjs', (s) =>
  s.replace("import { api } from './api';", 'const api = { call: async (cmd, args) => globalThis.__shieldsCall(cmd, args) };'),
);
const { parseTab } = await load('../src/components/shields/model.ts', 'shields-model-v3.mjs');

const base = { lists: [], level: 'standard' };
const ul = (o = {}) => ({
  id: 'user-0123456789abcdef',
  url: 'https://lists.example/a.txt',
  title: 'My list',
  enabled: true,
  updated: 1_800_000_000_000,
  rules: 1234,
  status: 'ok',
  error: '',
  ...o,
});

test('parseSettings: user lists and pop-up sites', () => {
  const s = parseSettings({ ...base, userLists: [ul()], maxUserLists: 20, popupAllow: ['video.example'] });
  assert.deepEqual(s.userLists, [ul()]);
  assert.equal(s.maxUserLists, 20);
  assert.deepEqual(s.popupAllow, ['video.example']);
});

test('parseSettings: malformed user lists are dropped or cleaned', () => {
  const s = parseSettings({
    ...base,
    userLists: [
      ul(),
      ul(), // duplicate id
      ul({ id: 'easylist' }), // not a user list id
      ul({ id: 'user-1111111111111111', url: 'javascript:alert(1)' }),
      ul({ id: 'user-2222222222222222', rules: -5, status: 'weird', title: 'x'.repeat(500), error: 7 }),
      null,
      'nope',
    ],
    popupAllow: [5, '', 'ok.example'],
  });
  assert.deepEqual(
    s.userLists.map((l) => l.id),
    ['user-0123456789abcdef', 'user-2222222222222222'],
  );
  const l = s.userLists[1];
  assert.equal(l.rules, 0);
  assert.equal(l.status, 'ok');
  assert.equal(l.title.length, 120);
  assert.equal(l.error, '');
  assert.deepEqual(s.popupAllow, ['ok.example']);
  // Older browser side: none of the new fields.
  const old = parseSettings(base);
  assert.deepEqual(old.userLists, []);
  assert.deepEqual(old.popupAllow, []);
  assert.equal(old.maxUserLists, 20);
});

test('shields sends the documented list and pop-up commands', async () => {
  const calls = [];
  globalThis.__shieldsCall = async (cmd, args) => {
    calls.push([cmd, args]);
    return { ...base, userLists: [ul()], added: cmd === 'shields.addList' ? 'user-0123456789abcdef' : undefined };
  };
  const r = await shields.addList('https://lists.example/a.txt');
  assert.equal(r.added, 'user-0123456789abcdef');
  assert.equal(r.settings.userLists.length, 1);
  await shields.refreshList('user-0123456789abcdef');
  await shields.removeList('user-0123456789abcdef');
  await shields.setPopups('video.example', false);
  assert.deepEqual(calls, [
    ['shields.addList', { url: 'https://lists.example/a.txt' }],
    ['shields.refreshList', { id: 'user-0123456789abcdef' }],
    ['shields.removeList', { id: 'user-0123456789abcdef' }],
    ['shields.setPopups', { host: 'video.example', allow: false }],
  ]);
});

test('parseTab: pop-ups blocked and allowed', () => {
  const t = parseTab({ tabId: 3, host: 'video.example', applicable: true, blocked: 9, popups: 2, popupsAllowed: false });
  assert.equal(t.popups, 2);
  assert.equal(t.popupsAllowed, false);
  assert.equal(t.blocked, 9);
  // A shields.changed event keeps the rest.
  const u = parseTab({ popups: 3 }, t);
  assert.equal(u.popups, 3);
  assert.equal(u.host, 'video.example');
  const bad = parseTab({ tabId: 3, host: 'a', popups: -1, popupsAllowed: 'yes', blocked: '5' });
  assert.equal(bad.popups, 0);
  assert.equal(bad.popupsAllowed, false);
  assert.equal(bad.blocked, 0);
});
