// Covers: SYNC-010, SYNC-044 UI data layer (docs/bridge/sync.md): validation of sync.status / sync.changed (key epoch,
// interrupted rotation, metered mode, deferred collections, flow 'rotate'), sync.internals (veyra://sync-internals/),
// sync.exportDiagnostics and sync.devices replies (src/lib/syncModel.ts, shared by Settings -> Sync and the internals
// page), and the wiring of the settings Sync section (resume map, internals link, remove/rotate dialogs).
//
// Run with `npm test` (the TypeScript source is transpiled in memory with the typescript package).
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { test } from 'node:test';
import ts from 'typescript';

const load = async (path) => {
  const source = readFileSync(new URL(path, import.meta.url), 'utf8');
  const js = ts.transpileModule(source, {
    compilerOptions: { module: ts.ModuleKind.ESNext, target: ts.ScriptTarget.ES2022, verbatimModuleSyntax: true },
  }).outputText;
  return import(`data:text/javascript;base64,${Buffer.from(js).toString('base64')}`);
};

const m = await load('../src/lib/syncModel.ts');

const status = (o = {}) => ({
  state: 'ok',
  message: '',
  server: 'http://100.74.232.97:8788/',
  username: 'moy',
  accountId: 'acc1',
  deviceId: 'dev1',
  deviceName: 'Desk PC',
  lastSync: 1_700_000_000_000,
  lastError: 0,
  connected: true,
  rollbackWarning: false,
  recoveryKitPending: false,
  pendingChanges: 2,
  collections: ['profiles', 'history_k7q29xmd'],
  epoch: 3,
  rotationPending: false,
  meteredMode: 'all',
  onMetered: true,
  deferred: ['history_k7q29xmd'],
  flow: { kind: 'rotate', step: 'working', progress: 0.4 },
  profiles: [],
  ...o,
});

test('status: epoch, rotation, metered mode, deferred and the rotate flow', () => {
  const s = m.parseStatus(status());
  assert.equal(s.epoch, 3);
  assert.equal(s.rotationPending, false);
  assert.equal(s.meteredMode, 'all');
  assert.equal(s.onMetered, true);
  assert.deepEqual(s.deferred, ['history_k7q29xmd']);
  assert.equal(s.flow.kind, 'rotate');
  assert.equal(s.flow.step, 'working');
  assert.equal(s.flow.progress, 0.4);

  const kit = m.parseStatus(status({ rotationPending: true, flow: { kind: 'rotate', step: 'recovery_kit', recoveryKey: 'AAAA-BBBB', kitText: 'Recovery key: AAAA-BBBB' } }));
  assert.equal(kit.rotationPending, true);
  assert.equal(kit.flow.step, 'recovery_kit');
  assert.equal(kit.flow.recoveryKey, 'AAAA-BBBB');
});

test('status: old browsers and bad values fall back to safe defaults', () => {
  // A reply without the new fields (older native side).
  const old = status();
  for (const k of ['epoch', 'rotationPending', 'meteredMode', 'onMetered', 'deferred']) delete old[k];
  const s = m.parseStatus(old);
  assert.equal(s.epoch, 0);
  assert.equal(s.rotationPending, false);
  assert.equal(s.meteredMode, 'except_history', 'default mode');
  assert.equal(s.onMetered, false);
  assert.deepEqual(s.deferred, []);

  const bad = m.parseStatus(
    status({
      epoch: -4,
      rotationPending: 'yes',
      meteredMode: 'some',
      onMetered: 1,
      deferred: ['ok', 7, '', 'x'.repeat(65), null, { a: 1 }],
      pendingChanges: 2.7,
      flow: { kind: 'rotate_all', step: 'spinning', progress: 7 },
    }),
  );
  assert.equal(bad.epoch, 0);
  assert.equal(bad.rotationPending, false, 'only true counts');
  assert.equal(bad.meteredMode, 'except_history');
  assert.equal(bad.onMetered, false);
  assert.deepEqual(bad.deferred, ['ok']);
  assert.equal(bad.pendingChanges, 2);
  assert.equal(bad.flow.kind, '');
  assert.equal(bad.flow.step, '');
  assert.equal(bad.flow.progress, 1, 'progress is clamped');
  assert.equal(m.parseStatus(status({ epoch: 2.9 })).epoch, 2);
  assert.equal(m.parseStatus(status()).keysLocked, false);
  assert.equal(m.parseStatus(status({ state: 'error', keysLocked: true })).keysLocked, true);
  assert.equal(m.parseStatus(status({ keysLocked: 'yes' })).keysLocked, false);
  assert.equal(m.parseStatus(status({ meteredMode: 'none' })).meteredMode, 'none');
  assert.equal(m.parseStatus(status({ deferred: Array(400).fill('c') })).deferred.length, 300);
  for (const v of [null, [], 'ok', {}, { state: 'happy' }, { state: 7 }]) assert.throws(() => m.parseStatus(v));
});

const internals = (o = {}) => ({
  account: {
    state: 'ok', message: '', server: 'http://s/', serverId: 'srv1', accountId: 'acc1', deviceId: 'dev1', deviceName: 'Desk PC',
    username: 'moy', epoch: 4, rotationPending: true, recoveryKitPending: false, rollbackWarning: true, lastSync: 5, lastError: 6,
  },
  stream: { connected: true, lastEventMs: 7, reconnectDelayMs: 2000, pollDelayMs: 300_000 },
  network: { metered: true, mode: 'none' },
  collections: [
    { name: 'bookmarks_x', type: 'bookmarks', lastSeq: 10, maxSeenSeq: 12, records: 40, pending: 2, stuck: 1, oldestPendingMs: 8, fullResync: true, lastSync: 9, deferred: true, lastError: 'boom', lastErrorMs: 11 },
  ],
  log: [{ time: 12, kind: 'conflict', collection: 'bookmarks_x', message: 'merged' }],
  ...o,
});

test('internals: a full reply is read field by field', () => {
  const r = m.parseInternals(internals());
  assert.deepEqual(r.account, {
    state: 'ok', message: '', server: 'http://s/', serverId: 'srv1', accountId: 'acc1', deviceId: 'dev1', deviceName: 'Desk PC',
    username: 'moy', epoch: 4, rotationPending: true, recoveryKitPending: false, rollbackWarning: true, lastSync: 5, lastError: 6,
  });
  assert.deepEqual(r.stream, { connected: true, lastEventMs: 7, reconnectDelayMs: 2000, pollDelayMs: 300_000 });
  assert.deepEqual(r.network, { metered: true, mode: 'none' });
  assert.deepEqual(r.collections, [
    { name: 'bookmarks_x', type: 'bookmarks', lastSeq: 10, maxSeenSeq: 12, records: 40, pending: 2, stuck: 1, oldestPendingMs: 8, fullResync: true, lastSync: 9, deferred: true, lastError: 'boom', lastErrorMs: 11 },
  ]);
  assert.deepEqual(r.log, [{ time: 12, kind: 'conflict', collection: 'bookmarks_x', message: 'merged' }]);
});

test('internals: signed out, missing parts and hostile values', () => {
  const out = m.parseInternals({ account: { state: 'signed_out', server: 'http://s/' } });
  assert.equal(out.account.state, 'signed_out');
  assert.equal(out.account.deviceId, '');
  assert.deepEqual(out.stream, { connected: false, lastEventMs: 0, reconnectDelayMs: 0, pollDelayMs: 0 });
  assert.deepEqual(out.network, { metered: false, mode: 'except_history' });
  assert.deepEqual(out.collections, []);
  assert.deepEqual(out.log, []);

  const r = m.parseInternals(
    internals({
      network: { metered: 'yes', mode: 'unlimited' },
      stream: { connected: 'true', reconnectDelayMs: -5, pollDelayMs: Infinity, lastEventMs: NaN },
      collections: [
        { name: 'a', lastSeq: -1, records: 3.9, stuck: '2', fullResync: 1, deferred: 'yes', lastError: 7 },
        { name: 'a', records: 99 }, // duplicate: the first one wins
        { name: '' },
        { name: 'x'.repeat(65) },
        { type: 'bookmarks' },
        null,
        'b',
      ],
      log: [
        { time: 1, kind: 'panic', message: 'm'.repeat(600) },
        'not an entry',
        { kind: 'rollback', collection: 7 },
      ],
    }),
  );
  assert.deepEqual(r.network, { metered: false, mode: 'except_history' });
  assert.deepEqual(r.stream, { connected: false, lastEventMs: 0, reconnectDelayMs: 0, pollDelayMs: 0 });
  assert.equal(r.collections.length, 1);
  assert.deepEqual(r.collections[0], {
    name: 'a', type: '', lastSeq: 0, maxSeenSeq: 0, records: 3, pending: 0, stuck: 0, oldestPendingMs: 0, fullResync: false,
    lastSync: 0, deferred: false, lastError: '', lastErrorMs: 0,
  });
  assert.equal(r.log.length, 2);
  assert.equal(r.log[0].kind, 'info', 'unknown kinds read as info');
  assert.equal(r.log[0].message.length, 500);
  assert.deepEqual(r.log[1], { time: 0, kind: 'rollback', collection: '', message: '' });

  const many = m.parseInternals(internals({ log: Array.from({ length: 400 }, (_, i) => ({ time: i, kind: 'info', message: String(i) })) }));
  assert.equal(many.log.length, 300);
  for (const v of [null, [], {}, { account: null }, { account: {} }, { account: { state: 'gone' } }, 'x']) {
    assert.throws(() => m.parseInternals(v));
  }
});

test('export: JSON text and a safe file name', () => {
  assert.deepEqual(m.parseExport({ json: '{"a":1}', filename: 'veyra-sync-2026.json' }), { json: '{"a":1}', filename: 'veyra-sync-2026.json' });
  assert.equal(m.parseExport({ json: '{}', filename: '..\\..\\Windows/evil:name?.json' }).filename, 'Windowsevilname.json');
  assert.equal(m.parseExport({ json: '{}', filename: '...' }).filename, 'veyra-sync-diagnostics.json');
  assert.equal(m.parseExport({ json: '{}' }).filename, 'veyra-sync-diagnostics.json');
  for (const v of [null, {}, { json: 5 }, { json: 'x'.repeat(4 * 1024 * 1024 + 1) }]) assert.throws(() => m.parseExport(v));
});

test('devices: validated one by one', () => {
  const d = m.parseDevices({
    devices: [
      { id: 'a', name: 'Laptop', platform: 'macos-arm64', created: 1, lastSeen: 2, current: false, revoked: true, verified: true, enrolledVia: 'pairing' },
      { id: '', name: 'empty id' },
      { name: 'no id' },
      null,
      { id: 'b' },
      { id: 'c', name: 'Mac', replacedBy: 'x'.repeat(80) },
    ],
  });
  assert.deepEqual(d.map((x) => x.id), ['a', 'b', 'c']);
  assert.equal(d[1].replacedBy, '');
  assert.equal(d[2].replacedBy, 'x'.repeat(64));
  assert.equal(d[0].revoked, true);
  assert.equal(d[1].name, 'Unnamed device');
  assert.equal(d[1].verified, false);
  assert.equal(m.platformName('macos-arm64'), 'macOS');
  assert.equal(m.platformName(''), 'Unknown platform');
  for (const v of [null, {}, { devices: {} }]) assert.throws(() => m.parseDevices(v));
});

test('reason: the browser sentence without the bridge prefix', () => {
  const e = new Error('sync.rotateKeys failed (409): Wrong password.');
  e.name = 'PageBridgeError';
  assert.equal(m.reason(e), 'Wrong password.');
  assert.equal(m.reason(new Error('plain')), 'plain');
});

test('settings Sync section: rotate resumes, details open the internals page, removal asks first', () => {
  const section = readFileSync(new URL('../src/pages/settings/SyncSection.svelte', import.meta.url), 'utf8');
  assert.match(section, /rotate: 'rotate',/, 'resume map includes rotate');
  assert.match(section, /sync\.openInternals/);
  assert.doesNotMatch(section, /sync\.diagnostics/, 'no inline diagnostics any more');
  assert.match(section, /open\('remove'\)/);
  assert.match(section, /sync\.setMeteredMode/);
  const api = readFileSync(new URL('../src/pages/settings/syncApi.ts', import.meta.url), 'utf8');
  assert.match(api, /diagnostics: async \(\) => parseDiagnostics\(await api\.call\('sync\.diagnostics'\)\)/, 'kept for e2e');
  const dialog = readFileSync(new URL('../src/pages/settings/SyncDialog.svelte', import.meta.url), 'utf8');
  assert.match(dialog, /sync\.rotateKeys\(status\.username \? password : '', device\.id\)/);
  assert.match(dialog, /Also lock the removed device out of future data/);
});
