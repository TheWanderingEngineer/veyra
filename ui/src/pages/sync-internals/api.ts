// Typed access to the sync commands veyra://sync-internals/ may call (docs/bridge/sync.md): sync.status,
// sync.internals, sync.syncNow, sync.resetCollection, sync.exportDiagnostics, sync.devices. Every reply is validated
// by ../../lib/syncModel.ts.
import { connectPage, type PageBridge } from '../../lib/page-bridge';
import { parseDevices, parseExport, parseInternals, parseStatus, type Device, type DiagnosticsExport, type Internals } from '../../lib/syncModel';

// The dev mock is a separate chunk, only fetched outside CEF (`npm run dev`).
const bridge: PageBridge = connectPage(async (cmd, args) => (await import('./devMock')).devMock(cmd, args));

export const isMock = bridge.mock;

export const api = {
  internals: async (): Promise<Internals> => parseInternals(await bridge.call('sync.internals')),
  devices: async (): Promise<Device[]> => parseDevices(await bridge.call('sync.devices')),
  syncNow: async () => parseStatus(await bridge.call('sync.syncNow')),
  /** Deletes the collection on the server and uploads this device's copy again. */
  resetCollection: async (name: string) => parseStatus(await bridge.call('sync.resetCollection', { name })),
  exportDiagnostics: async (): Promise<DiagnosticsExport> => parseExport(await bridge.call('sync.exportDiagnostics')),
  /** sync.changed (any status change) and sync.devicesChanged. */
  onEvent(listener: (event: 'changed' | 'devices') => void): void {
    bridge.subscribe((e) => {
      if (e.event === 'sync.changed') listener('changed');
      else if (e.event === 'sync.devicesChanged') listener('devices');
    });
  },
};
