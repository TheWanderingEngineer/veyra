// Typed access to the vault.* and stash.* bridge (docs/bridge/vault.md) for veyra://vault/: the transport, the
// reads the first paint needs and the event subscription. Writes and detail reads are ./api2.ts (lazy). Every reply
// is validated (./parse.ts). Outside CEF the dev mock (./devMock.ts, its own lazy chunk) answers and sends events.
import { connectPage, type PageEvent } from '../../lib/page-bridge';
import type { Category, FilterChip, SortKey, ViewPrefs } from '../../lib/vault-types';
import { parseCollections, parseHome, parseItems, parseList, parseSearch, parseStatus, parseTags, parseViewPrefs } from './parse';
import { CHIP_CATEGORIES } from './core';

const mock = () => import('./devMock');
const bridge = connectPage(async (cmd, args) => (await mock()).vaultDevMock(cmd, args));
export const isMock = bridge.mock;

/** A raw command (validate the reply). Also the transport of the shared Stash panel. */
export const call = (cmd: string, args: Record<string, unknown> = {}) => bridge.call(cmd, args);
export const stashCall = call;

export const categoriesOf = (chip: FilterChip): Category[] => [...CHIP_CATEGORIES[chip]];

export const api = {
  status: async () => parseStatus(await call('vault.status')),
  home: async () => parseHome(await call('vault.home')),
  list: async (folderId: string, o: { trash?: boolean; sort?: SortKey; desc?: boolean; offset?: number; limit?: number } = {}) =>
    parseList(await call('vault.list', { folderId, ...o })),
  search: async (a: { query: string; categories?: Category[]; tags?: string[]; folderId?: string; includeTrash?: boolean; includeStash?: boolean; limit?: number }) =>
    parseSearch(await call('vault.search', a)),
  recent: async (categories: Category[] = [], limit = 200) => parseItems(((await call('vault.recent', { limit, categories })) as { items?: unknown })?.items, 200),
  collections: async () => {
    const r = (await call('vault.collections')) as { pinned?: unknown; tags?: unknown };
    return { pinned: parseCollections(r?.pinned), tags: parseTags(r?.tags) };
  },
  viewPrefs: async () => parseViewPrefs(await call('vault.viewPrefs')),
  setViewPrefs: (p: Partial<ViewPrefs>) => call('vault.setViewPrefs', p),
  openSettings: () => call('vault.openSettings'),

  /** The page's one event subscription (vault.changed, vault.status, vault.transfers, vault.notice, stash.*). */
  subscribe(listener: (e: PageEvent) => void): void {
    if (isMock) void mock().then((m) => m.onVaultMockEvent((event, data) => listener({ event, data })));
    else bridge.subscribe(listener);
  },
};
