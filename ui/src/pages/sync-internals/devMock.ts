// Development stand-in for the commands veyra://sync-internals/ uses (`npm run dev` only; lazily imported, never
// loaded inside CEF). A signed-in account with a few collections, devices and log entries; add ?signedout to the URL
// for the signed-out page.
const MIN = 60_000;
const now = Date.now();
const signedOut = location.search.includes('signedout');

const collections = [
  { name: 'profiles', type: 'profiles', lastSeq: 41, maxSeenSeq: 41, records: 2, pending: 0, stuck: 0, oldestPendingMs: 0, fullResync: false, lastSync: now - 2 * MIN, deferred: false, lastError: '', lastErrorMs: 0 },
  { name: 'bookmarks_k7q29xmd', type: 'bookmarks', lastSeq: 1288, maxSeenSeq: 1290, records: 412, pending: 3, stuck: 0, oldestPendingMs: now - 4 * MIN, fullResync: false, lastSync: now - 2 * MIN, deferred: false, lastError: '', lastErrorMs: 0 },
  { name: 'history_k7q29xmd', type: 'history', lastSeq: 90211, maxSeenSeq: 90455, records: 18_302, pending: 57, stuck: 0, oldestPendingMs: now - 38 * MIN, fullResync: false, lastSync: now - 40 * MIN, deferred: true, lastError: '', lastErrorMs: 0 },
  { name: 'passwords_k7q29xmd', type: 'passwords', lastSeq: 77, maxSeenSeq: 77, records: 64, pending: 1, stuck: 1, oldestPendingMs: now - 3 * 60 * MIN, fullResync: false, lastSync: now - 2 * MIN, deferred: false, lastError: 'Conflict limit reached for 1 entry', lastErrorMs: now - 15 * MIN },
  { name: 'settings_k7q29xmd', type: 'settings', lastSeq: 9, maxSeenSeq: 9, records: 31, pending: 0, stuck: 0, oldestPendingMs: 0, fullResync: true, lastSync: now - 2 * MIN, deferred: false, lastError: '', lastErrorMs: 0 },
];

const log = [
  { time: now - 2 * MIN, kind: 'info', collection: '', message: 'Synced 4 collections' },
  { time: now - 15 * MIN, kind: 'conflict', collection: 'passwords_k7q29xmd', message: 'Entry 3f2a… backed off after 5 conflicts' },
  { time: now - 22 * MIN, kind: 'conflict', collection: 'bookmarks_k7q29xmd', message: 'Merged a concurrent edit of “Reading list”' },
  { time: now - 41 * MIN, kind: 'info', collection: 'history_k7q29xmd', message: 'Deferred: metered network' },
  { time: now - 2 * 60 * MIN, kind: 'error', collection: '', message: 'Server unreachable (timed out); retrying in 30 s' },
  { time: now - 26 * 60 * MIN, kind: 'integrity', collection: 'settings_k7q29xmd', message: 'Record failed authentication; full resync scheduled' },
  { time: now - 50 * 60 * MIN, kind: 'rollback', collection: 'bookmarks_k7q29xmd', message: 'Server sequence went backwards (1301 -> 1288)' },
];

const devices = [
  { id: 'd1a2b3c4d5e6f708', name: 'Desk PC', platform: 'windows-x64', created: now - 90 * 24 * 60 * MIN, lastSeen: now, current: true, revoked: false, verified: true, enrolledVia: 'password' },
  { id: 'e9f8a7b6c5d4e3f2', name: 'Laptop', platform: 'macos-arm64', created: now - 30 * 24 * 60 * MIN, lastSeen: now - 3 * 60 * MIN, current: false, revoked: false, verified: true, enrolledVia: 'pairing' },
  { id: 'aa00bb11cc22dd33', name: 'Unknown', platform: 'windows-x64', created: now - 2 * 24 * 60 * MIN, lastSeen: now - 2 * 24 * 60 * MIN, current: false, revoked: false, verified: false, enrolledVia: 'token' },
  { id: '0f0e0d0c0b0a0908', name: 'Old tablet', platform: '', created: now - 400 * 24 * 60 * MIN, lastSeen: now - 200 * 24 * 60 * MIN, current: false, revoked: true, verified: true, enrolledVia: 'password' },
];

let lastSync = now - 2 * MIN;

function internals() {
  return {
    account: {
      state: signedOut ? 'signed_out' : 'ok',
      message: '',
      server: 'http://100.74.232.97:8788/',
      serverId: signedOut ? '' : 'srv_5c1e9a0b',
      accountId: signedOut ? '' : 'acc_7Hq2xN4pLk9w',
      deviceId: signedOut ? '' : devices[0]!.id,
      deviceName: signedOut ? '' : 'Desk PC',
      username: signedOut ? '' : 'moy',
      epoch: signedOut ? 0 : 3,
      rotationPending: false,
      recoveryKitPending: false,
      rollbackWarning: false,
      lastSync: signedOut ? 0 : lastSync,
      lastError: now - 2 * 60 * MIN,
    },
    stream: { connected: !signedOut, lastEventMs: signedOut ? 0 : now - 20_000, reconnectDelayMs: 0, pollDelayMs: 300_000 },
    network: { metered: true, mode: 'except_history' },
    collections: signedOut ? [] : collections,
    log: signedOut ? [] : log,
  };
}

const status = () => ({ state: signedOut ? 'signed_out' : 'ok', lastSync, deviceId: signedOut ? '' : devices[0]!.id, flow: {} });

export async function devMock(cmd: string, args: Record<string, unknown>): Promise<unknown> {
  await new Promise((r) => setTimeout(r, 80));
  switch (cmd) {
    case 'sync.internals':
      return internals();
    case 'sync.status':
      return status();
    case 'sync.devices':
      if (signedOut) throw new Error('not signed in');
      return { devices };
    case 'sync.syncNow':
      lastSync = Date.now();
      log.unshift({ time: lastSync, kind: 'info', collection: '', message: 'Synced 5 collections' });
      return status();
    case 'sync.resetCollection': {
      const c = collections.find((x) => x.name === args.name);
      if (!c) throw new Error('unknown collection');
      Object.assign(c, { fullResync: true, lastSeq: 0, stuck: 0, lastError: '' });
      log.unshift({ time: Date.now(), kind: 'info', collection: c.name, message: 'Collection reset: uploading this device’s copy' });
      return status();
    }
    case 'sync.exportDiagnostics':
      return { json: JSON.stringify({ exported: Date.now(), ...internals(), devices }, null, 2), filename: 'veyra-sync-diagnostics-dev.json' };
    default:
      throw new Error(`dev mock: unknown command ${cmd}`);
  }
}
