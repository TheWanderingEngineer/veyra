// Live (video) backgrounds: the browser's catalog and download states (newtab.liveList, newtab.live events) as
// checked values. No imports and no side effects, so tests can load it on its own (tests/newtab-live.test.mjs).
// The browser pins every file by size and SHA-256 and serves only verified files at veyra://livebg/; this is the
// page's own guard against a malformed reply. Contract: docs/bridge/newtab.md ("Live backgrounds").

export type LiveState = 'none' | 'queued' | 'downloading' | 'verifying' | 'ready' | 'failed';
const STATES: readonly LiveState[] = ['none', 'queued', 'downloading', 'verifying', 'ready', 'failed'];

export interface LiveItem {
  id: string;
  name: string;
  category: string;
  bytes: number;
  width: number;
  height: number;
  tone: 'dark' | 'light';
  /** veyra://livebg/<poster>.webp once the poster is on disk. */
  poster: string | null;
  /** veyra://livebg/<file>.webm once the video is downloaded and verified. */
  video: string | null;
  state: LiveState;
  posterState: LiveState;
  received: number;
  error: string;
}

export interface LiveList {
  /** False when no update server is configured (nothing can be downloaded). */
  available: boolean;
  items: LiveItem[];
}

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
  const bytes = num(v.bytes, 64 * 1024 * 1024);
  return {
    id: v.id,
    name: text(v.name, 40) || v.id,
    category: text(v.category, 16),
    bytes,
    width: num(v.width, 3840),
    height: num(v.height, 2160),
    tone: v.tone === 'light' ? 'light' : 'dark',
    poster: liveUrl(v.poster, 'webp'),
    video: liveUrl(v.video, 'webm'),
    state: state(v.state),
    posterState: state(v.posterState),
    received: Math.min(num(v.received, 64 * 1024 * 1024), bytes),
    error: text(v.error, 200),
  };
}

export function parseLiveList(raw: unknown): LiveList | null {
  if (!isObj(raw) || !Array.isArray(raw.items)) return null;
  const items: LiveItem[] = [];
  for (const v of raw.items.slice(0, 64)) {
    const item = parseLiveItem(v);
    if (item && !items.some((x) => x.id === item.id)) items.push(item);
  }
  return { available: raw.available === true, items };
}

/** 0..1 of the video downloaded (a busy state without size reads as 0). */
export const progressOf = (item: LiveItem): number => (item.bytes ? Math.min(1, item.received / item.bytes) : 0);

/** True while the browser is working on the video. */
export const isBusy = (item: LiveItem): boolean =>
  item.state === 'queued' || item.state === 'downloading' || item.state === 'verifying';

/** "18 MB", "940 KB". */
export function formatBytes(n: number): string {
  if (n >= 1024 * 1024) return `${(n / (1024 * 1024)).toFixed(n >= 10 * 1024 * 1024 ? 0 : 1)} MB`;
  return `${Math.max(1, Math.round(n / 1024))} KB`;
}
