// The Stash model for the sidebar popover (lazy chunk) and the vault page's Stash column: the default action of an
// item, the meta line and the "Deletes in" countdown model (VAULT_SPEC §12.3); the reply validators are ./parse.ts
// (re-exported here). Pure: tests/stash.test.mjs.
import type { StashItem } from '../../lib/vault-types';
import { bytes, deletesIn, shortDate } from './format';

export * from './parse';

/** What a click / Enter does (VAULT_SPEC §12.3): links open, viewable files open in a tab, text copies, other files
 *  download. Items still uploading on this device do nothing yet. */
export type StashAction = 'open' | 'copy' | 'download' | 'none';
export function defaultAction(item: StashItem): StashAction {
  if (item.state === 'uploading' || item.state === 'failed') return 'none';
  if (item.kind === 'link') return 'open';
  if (item.kind === 'text') return 'copy';
  return item.viewable ? 'open' : 'download';
}

/** Copy works for text, links and images (stash.copy); other files offer Download instead. */
export const canCopy = (item: StashItem): boolean => item.kind !== 'file' && item.state !== 'uploading';

/** "2.4 MB · Mac · 14:02" (the countdown is shown next to it). */
export function metaLine(item: StashItem, nowMs: number): string {
  const parts: string[] = [];
  if (item.kind === 'image' || item.kind === 'file') parts.push(bytes(item.size));
  else if (item.kind === 'link' && item.url) parts.push(hostOf(item.url));
  parts.push(item.device.thisDevice ? 'This device' : item.device.name);
  parts.push(shortDate(item.createdMs, nowMs));
  return parts.join(' · ');
}

export const hostOf = (url: string): string => {
  try {
    return new URL(url).host.replace(/^www\./, '');
  } catch {
    return url.slice(0, 60);
  }
};

/** The items to show at |nowMs| (server time): expired ones hide until the server confirms (VAULT_SPEC §9). */
export const liveItems = (items: StashItem[], nowMs: number): StashItem[] =>
  items.filter((x) => x.state !== 'ready' || x.expiresMs === 0 || x.expiresMs > nowMs);

/** The countdown of an item, or null while it is uploading / pending on this device. */
export const countdown = (item: StashItem, nowMs: number) =>
  item.state === 'ready' && item.expiresMs > 0 ? deletesIn(item.expiresMs, nowMs) : null;

/**
 * A server clock that advances with the page's own monotonic clock (bridge doc, "Countdowns"): |set| with the
 * reply's nowMs, |now()| afterwards. Never mixes the device's wall clock into countdowns.
 */
export function serverClock(mono: () => number = () => performance.now()) {
  let base = 0;
  let at = 0;
  return {
    set(nowMs: number) {
      base = nowMs;
      at = mono();
    },
    now: () => (base ? base + (mono() - at) : Date.now()),
  };
}

/** "Delete all 4 items?" */
export const clearQuestion = (n: number): string => `Delete ${n === 1 ? 'the item' : `all ${n} items`}?`;

/** Text a quick-input line becomes: a single http(s) URL is a link, anything else text (the browser decides too). */
export const looksLikeUrl = (text: string): boolean => /^https?:\/\/\S+$/i.test(text.trim());
