// Typed access to the downloads bridge commands (docs/bridge/downloads.md) for veyra://downloads/.
import { connectPage, type PageBridge } from '../../lib/page-bridge';
import { parseChanged, parseList, type Changed, type Download } from '../../components/downloads/model';

// The dev mock is a separate chunk, only fetched outside CEF (`npm run dev`).
const bridge: PageBridge = connectPage(async (cmd, args) => (await import('./devMock')).devMock(cmd, args));

export const isMock = bridge.mock;

const byId = (id: number) => ({ id });

export const api = {
  async list(): Promise<Download[]> {
    return parseList(await bridge.call('downloads.list'));
  },
  pause: (id: number) => bridge.call('downloads.pause', byId(id)),
  resume: (id: number) => bridge.call('downloads.resume', byId(id)),
  cancel: (id: number) => bridge.call('downloads.cancel', byId(id)),
  retry: (id: number) => bridge.call('downloads.retry', byId(id)),
  /** DL-010: a held download is saved, or thrown away (nothing stays on disk). */
  keep: (id: number) => bridge.call('downloads.keep', byId(id)),
  discard: (id: number) => bridge.call('downloads.discard', byId(id)),
  /** |confirmDangerous|: the user accepted the warning for a risky file type (DL-004). */
  open: (id: number, confirmDangerous = false) => bridge.call('downloads.open', { id, confirmDangerous }),
  showInFolder: (id: number) => bridge.call('downloads.showInFolder', byId(id)),
  remove: (id: number) => bridge.call('downloads.remove', byId(id)),
  clearFinished: () => bridge.call('downloads.clearFinished'),
  onChanged(listener: (c: Changed) => void): void {
    bridge.subscribe((e) => {
      if (e.event === 'downloads.changed') listener(parseChanged(e.data));
    });
  },
};
