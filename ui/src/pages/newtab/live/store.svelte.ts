// Live backgrounds, shared by the page's backdrop (LiveBackdrop.svelte), the Customize panel's row (LiveSection)
// and the library (Library.svelte): the catalog with each clip's download state, kept current by the newtab.live
// events (NewTab.svelte re-dispatches them on window as "veyra:live"). Lazy: part of the live chunk, loaded only
// when a live background is shown or the panel opens. Nothing is fetched at load: posters are asked for per card
// as it comes into view (requestPosters), a hover preview per card on hover or focus (requestPreview).
import { call } from '../api';
import { parseLiveItem, parseLiveList, type LiveCollection, type LiveItem } from './parse';

export const live = $state({
  loaded: false,
  available: false,
  collections: [] as LiveCollection[],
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

let loading: Promise<void> | null = null;
/** Reads the catalog once per page (later changes arrive as events). */
export function loadLive(): Promise<void> {
  listen();
  loading ??= (async () => {
    try {
      const list = parseLiveList(await call('newtab.liveList', {}));
      if (!list) return;
      live.available = list.available;
      live.collections = list.collections;
      live.items = list.items;
    } catch {
      /* No live backgrounds in this browser (404) or not available: the section stays hidden. */
    } finally {
      live.loaded = true;
    }
  })();
  return loading;
}

export async function downloadLive(id: string): Promise<void> {
  upsert(parseLiveItem(await call('newtab.liveDownload', { id })));
}

export async function removeLive(id: string): Promise<void> {
  upsert(parseLiveItem(await call('newtab.liveRemove', { id })));
}

export const findLive = (id: string): LiveItem | null => live.items.find((x) => x.id === id) ?? null;

// Posters: the cards that came into view in the last moment are asked for together (newest first in the browser).
const posterWanted = new Set<string>();
const posterAsked = new Set<string>();
let posterTimer = 0;
export function requestPosters(ids: string[]): void {
  for (const id of ids) {
    const item = findLive(id);
    if (!item || item.poster || item.posterState === 'queued' || item.posterState === 'downloading') continue;
    if (posterAsked.has(id) && item.posterState !== 'failed') continue;
    posterWanted.add(id);
  }
  if (!posterWanted.size || posterTimer) return;
  posterTimer = window.setTimeout(() => {
    posterTimer = 0;
    const batch = [...posterWanted];
    posterWanted.clear();
    for (const id of batch) posterAsked.add(id);
    call('newtab.livePosters', { ids: batch }).catch(() => {});
  }, 60);
}

/** Asks for the hover preview of |id| (no-op if it has none or it is on its way). */
export function requestPreview(id: string): void {
  const item = findLive(id);
  if (!item || !item.previewBytes || item.preview || item.previewState === 'queued' || item.previewState === 'downloading') {
    return;
  }
  call('newtab.livePreview', { id })
    .then((raw) => upsert(parseLiveItem(raw)))
    .catch(() => {});
}

/**
 * Chooses |item|: at once when its video is on this device, else downloads it first and chooses it once ready
 * (also after the library or panel closed), unless something else was picked meanwhile. A download that the new
 * pick replaces is cancelled (the browser deletes its partial file) unless a style shows it (|inUse|). Throws when the download cannot start.
 */
export async function chooseLive(
  item: LiveItem,
  pick: () => void,
  canDownload: boolean,
  inUse: readonly string[] = [],
): Promise<void> {
  const previous = live.pending;
  if (item.video) {
    live.pending = null;
    pick();
  } else if (canDownload) {
    if (previous?.id === item.id) return;
    live.pending = { id: item.id, pick };
    try {
      await downloadLive(item.id);
    } catch (e) {
      if (live.pending?.id === item.id) live.pending = null;
      throw e;
    }
  } else {
    return;
  }
  if (previous && previous.id !== item.id) {
    const old = findLive(previous.id);
    if (old && !old.video && old.state !== 'failed' && old.state !== 'none' && !inUse.includes(`live:${old.id}`)) removeLive(previous.id).catch(() => {});
  }
}
