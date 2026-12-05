// Live backgrounds, shared by the page's backdrop (LiveBackdrop.svelte) and the Customize panel: the catalog with
// each clip's download state, kept current by the newtab.live events (NewTab.svelte re-dispatches them on window
// as "veyra:live"). Lazy: part of the live chunk, loaded only when a live background is shown or the panel opens.
import { call } from '../api';
import { parseLiveItem, parseLiveList, type LiveItem } from './parse';

export const live = $state({
  loaded: false,
  available: false,
  items: [] as LiveItem[],
  /** A clip the user picked before it was downloaded: chosen once it is ready (pick runs then). */
  pending: null as { id: string; pick: () => void } | null,
});

function upsert(item: LiveItem | null) {
  if (!item) return;
  const i = live.items.findIndex((x) => x.id === item.id);
  if (i >= 0) live.items[i] = item;
  else live.items.push(item);
  if (item.state === 'ready' && live.pending?.id === item.id) {
    const { pick } = live.pending;
    live.pending = null;
    pick();
  } else if (item.state === 'failed' && live.pending?.id === item.id) {
    live.pending = null;
  }
}

let listening = false;
function listen() {
  if (listening) return;
  listening = true;
  addEventListener('veyra:live', (e) => {
    const detail = (e as CustomEvent<unknown>).detail;
    upsert(parseLiveItem(detail && typeof detail === 'object' ? (detail as Record<string, unknown>).item : null));
  });
}

/** Reads the catalog (with |posters|: the browser fetches posters it does not have yet). */
export async function loadLive(posters: boolean): Promise<void> {
  listen();
  try {
    const list = parseLiveList(await call('newtab.liveList', { posters }));
    if (!list) return;
    live.available = list.available;
    live.items = list.items;
  } catch {
    /* No live backgrounds in this browser (404) or not available: the section stays hidden. */
  } finally {
    live.loaded = true;
  }
}

export async function downloadLive(id: string): Promise<void> {
  upsert(parseLiveItem(await call('newtab.liveDownload', { id })));
}

export async function removeLive(id: string): Promise<void> {
  upsert(parseLiveItem(await call('newtab.liveRemove', { id })));
}

export const findLive = (id: string): LiveItem | null => live.items.find((x) => x.id === id) ?? null;
