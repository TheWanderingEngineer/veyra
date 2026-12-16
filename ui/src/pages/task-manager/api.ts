// Typed access to the commands veyra://task-manager/ may call (docs/bridge/taskmanager.md): taskmanager.snapshot,
// taskmanager.endProcess and taskmanager.activate. Every reply is validated by ./model.ts.
import { connectPage, type PageBridge } from '../../lib/page-bridge';
import { parseSnapshot, type Snapshot } from './model';

// The dev mock is a separate chunk, only fetched outside CEF (`npm run dev`).
const bridge: PageBridge = connectPage(async (cmd, args) => (await import('./devMock')).devMock(cmd, args));

export const api = {
  snapshot: async (): Promise<Snapshot> => parseSnapshot(await bridge.call('taskmanager.snapshot')),
  /** Ends one process; |startId| proves it is still the process the page showed (a reused pid is refused). */
  endProcess: async (pid: number, startId: string): Promise<void> => {
    await bridge.call('taskmanager.endProcess', { pid, startId });
  },
  activate: async (tabId: number): Promise<void> => {
    await bridge.call('taskmanager.activate', { tabId });
  },
};
