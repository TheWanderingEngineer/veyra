// Live (video) backgrounds: the browser's catalog and download states (newtab.liveList, newtab.live events) as
// checked values. No imports and no side effects, so tests can load it on its own (tests/newtab-live.test.mjs).
// The browser pins every file by size and SHA-256 and serves only verified files at veyra://livebg/; this is the
// page's own guard against a malformed reply. Contract: docs/bridge/newtab.md ("Live backgrounds").

export type LiveState = 'none' | 'queued' | 'downloading' | 'verifying' | 'ready' | 'failed';
const STATES: readonly LiveState[] = ['none', 'queued', 'downloading', 'verifying', 'ready', 'failed'];

export interface LiveItem {
  id: string;
  name: string;
  /** Id of its collection (LiveCollection). */
  collection: string;
  /** Lowercase search words separated by spaces. */
  tags: string;
  bytes: number;
  posterBytes: number;
  /** 0: the clip has no hover preview. */
  previewBytes: number;
  /** Loop length in seconds. */
  seconds: number;
  width: number;
  height: number;
  tone: 'dark' | 'light';
  /** veyra://livebg/<poster>.webp once the poster is on disk. */
  poster: string | null;
  /** veyra://livebg/<preview>.webm once the hover preview is on disk. */
  preview: string | null;
  /** veyra://livebg/<file>.webm once the video is downloaded and verified. */
  video: string | null;
  state: LiveState;
  posterState: LiveState;
  previewState: LiveState;
  received: number;
  error: string;
}

/** A mood of the library ("Cozy rooms"), in display order. */
export interface LiveCollection {
  id: string;
  name: string;
  description: string;
}

export interface LiveList {
  /** False when no update server is configured (nothing can be downloaded). */
  available: boolean;
  collections: LiveCollection[];
  items: LiveItem[];
  /** The clips marked as favorites (NTP-010), whether downloaded or not. */
  favorites: string[];
}

/** Most clips a catalog has (live_catalog.h kMaxLiveItems). */
export const MAX_LIVE_ITEMS = 256;
const MB = 1024 * 1024;

type Obj = Record<string, unknown>;
const isObj = (v: unknown): v is Obj => typeof v === 'object' && v !== null && !Array.isArray(v);
const num = (v: unknown, max: number): number => (typeof v === 'number' && Number.isInteger(v) && v >= 0 && v <= max ? v : 0);
const text = (v: unknown, max: number): string => (typeof v === 'string' ? v.slice(0, max) : '');

export const LIVE_ID = /^[a-z0-9][a-z0-9-]{0,31}$/;
const FILE_URL = /^veyra:\/\/livebg\/[a-z0-9][a-z0-9-]{0,63}\.(?:webm|webp)$/;

/** A veyra://livebg/ URL of the right kind, or null (never put unchecked text into the DOM). */
export function liveUrl(v: unknown, ext: 'webm' | 'webp'): string | null {
  return typeof v === 'string' && FILE_URL.test(v) && v.endsWith(`.${ext}`) ? v : null;
}

export function parseLiveItem(v: unknown): LiveItem | null {
  if (!isObj(v) || typeof v.id !== 'string' || !LIVE_ID.test(v.id)) return null;
  const state = (s: unknown): LiveState => (STATES.includes(s as LiveState) ? (s as LiveState) : 'none');
  const bytes = num(v.bytes, 64 * MB);
  const tags = text(v.tags, 160).toLowerCase();
  return {
    id: v.id,
    name: text(v.name, 40) || v.id,
    collection: typeof v.collection === 'string' && LIVE_ID.test(v.collection) ? v.collection : '',
    tags: /^[a-z0-9 -]*$/.test(tags) ? tags : '',
    bytes,
    posterBytes: num(v.posterBytes, MB),
    previewBytes: num(v.previewBytes, MB),
    seconds: num(v.seconds, 3600),
    width: num(v.width, 3840),
    height: num(v.height, 2160),
    tone: v.tone === 'light' ? 'light' : 'dark',
    poster: liveUrl(v.poster, 'webp'),
    preview: liveUrl(v.preview, 'webm'),
    video: liveUrl(v.video, 'webm'),
    state: state(v.state),
    posterState: state(v.posterState),
    previewState: state(v.previewState),
    received: Math.min(num(v.received, 64 * MB), bytes),
    error: text(v.error, 200),
  };
}

export function parseLiveCollections(raw: unknown): LiveCollection[] {
  const out: LiveCollection[] = [];
  if (!Array.isArray(raw)) return out;
  for (const v of raw.slice(0, 32)) {
    if (!isObj(v) || typeof v.id !== 'string' || !LIVE_ID.test(v.id) || out.some((c) => c.id === v.id)) continue;
    out.push({ id: v.id, name: text(v.name, 40) || v.id, description: text(v.description, 120) });
  }
  return out;
}

export function parseLiveList(raw: unknown): LiveList | null {
  if (!isObj(raw) || !Array.isArray(raw.items)) return null;
  const items: LiveItem[] = [];
  const seen = new Set<string>();
  for (const v of raw.items.slice(0, MAX_LIVE_ITEMS)) {
    const item = parseLiveItem(v);
    if (item && !seen.has(item.id)) {
      seen.add(item.id);
      items.push(item);
    }
  }
  return {
    available: raw.available === true,
    collections: parseLiveCollections(raw.collections),
    items,
    favorites: parseFavorites(raw.favorites),
  };
}

/** Favorite ids from a reply or a newtab.live event: well-formed ids, no repeats, at most MAX_LIVE_ITEMS * 2. */
export function parseFavorites(raw: unknown): string[] {
  if (!Array.isArray(raw)) return [];
  const out = new Set<string>();
  for (const v of raw.slice(0, MAX_LIVE_ITEMS * 2)) if (typeof v === 'string' && LIVE_ID.test(v)) out.add(v);
  return [...out];
}

/** 0..1 of the video downloaded (a busy state without size reads as 0). */
export const progressOf = (item: LiveItem): number => (item.bytes ? Math.min(1, item.received / item.bytes) : 0);

/** True while the browser is working on the video. */
export const isBusy = (item: LiveItem): boolean =>
  item.state === 'queued' || item.state === 'downloading' || item.state === 'verifying';

/** "24 s", "1 min 17 s" (the loop length). */
export function formatSeconds(n: number): string {
  if (n < 60) return `${Math.max(1, n)} s`;
  const s = n % 60;
  return s ? `${Math.floor(n / 60)} min ${s} s` : `${n / 60} min`;
}

/** Bytes of this clip on the device: its video, poster and preview, as far as they are downloaded. */
export const bytesOnDevice = (item: LiveItem): number =>
  (item.video ? item.bytes : 0) + (item.poster ? item.posterBytes : 0) + (item.preview ? item.previewBytes : 0);

/** "18 MB", "940 KB". */
export function formatBytes(n: number): string {
  if (n >= 1024 * 1024) return `${(n / (1024 * 1024)).toFixed(n >= 10 * 1024 * 1024 ? 0 : 1)} MB`;
  return `${Math.max(1, Math.round(n / 1024))} KB`;
}
