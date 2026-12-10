// The Dashboard page's way to the web (WRK-005; docs/bridge/dashboard.md): the page has no network of its own
// (connect-src 'none'), so dashboard.fetch asks the browser, which applies the rules (http(s) only, no cookies,
// Shields, size and rate limits, answers reused for a minute). Here: the typed call, requests in flight shared
// between widgets, the refresh rhythm (while the page is visible; slowly in the background) and small helpers.
import { workspace } from '../../lib/workspace';
import { PageBridgeError } from '../../lib/page-bridge';
import { REFRESH_EVENT } from './model';

export type FetchKind = 'text' | 'json' | 'feed' | 'image';

export interface Fetched {
  body: string;
  /** The final address (after redirects). */
  url: string;
  type: string;
  fetchedMs: number;
  /** When asking again can bring something new (the browser reuses answers until then). */
  nextMs: number;
  cached: boolean;
}

export class FetchError extends Error {
  constructor(
    readonly code: number,
    message: string,
  ) {
    super(message);
  }
  /** Not the network's fault: the address or the answer (no point retrying soon). */
  get permanent(): boolean {
    return this.code === 400 || this.code === 403 || this.code === 413 || this.code === 415;
  }
}

const inflight = new Map<string, Promise<Fetched>>();

/** What the browser fetched for |url|. Throws FetchError with a message for people ("the site answered 404"). */
export function fetchWeb(url: string, kind: FetchKind): Promise<Fetched> {
  const key = `${kind} ${url}`;
  const running = inflight.get(key);
  if (running) return running;
  const p = (async () => {
    try {
      const r = (await workspace.call('dashboard.fetch', { url, kind })) as Record<string, unknown>;
      if (typeof r !== 'object' || r === null || typeof r.body !== 'string') throw new FetchError(-1, 'bad reply');
      const num = (v: unknown) => (typeof v === 'number' && Number.isFinite(v) ? v : Date.now());
      return {
        body: r.body,
        url: typeof r.url === 'string' ? r.url : url,
        type: typeof r.type === 'string' ? r.type : '',
        fetchedMs: num(r.fetchedMs),
        nextMs: num(r.nextMs),
        cached: r.cached === true,
      };
    } catch (e) {
      if (e instanceof FetchError) throw e;
      if (e instanceof PageBridgeError) {
        // "dashboard.fetch failed (502): the site answered 404" -> "the site answered 404".
        throw new FetchError(e.code, e.message.replace(/^.*?\(\-?\d+\):\s*/, ''));
      }
      throw new FetchError(-1, String(e));
    } finally {
      inflight.delete(key);
    }
  })();
  inflight.set(key, p);
  return p;
}

/** JSON from |url|. */
export async function fetchJson(url: string): Promise<{ value: unknown; fetched: Fetched }> {
  const fetched = await fetchWeb(url, 'json');
  try {
    return { value: JSON.parse(fetched.body) as unknown, fetched };
  } catch {
    throw new FetchError(415, 'the answer is not JSON');
  }
}

/** Opens |url| (http/https) in a new tab: a background tab with Ctrl/Cmd or the middle button. */
export function openUrl(url: string, e?: MouseEvent | KeyboardEvent): void {
  const background = !!e && (e.ctrlKey || e.metaKey || ('button' in e && e.button === 1));
  void workspace.call('dashboard.open', { url, background }).catch(() => {});
}

/** A line in the window's notice bar ("Dashboard · <title>: <text>", with Show). */
export function notify(widget: string, title: string, text: string): void {
  void workspace.call('dashboard.notify', { widget, title, text }).catch(() => {});
}


export { REFRESH_EVENT };
/** Online again / offline: widgets retry. */
export const isOnline = () => navigator.onLine !== false;

/** The slow rhythm of a hidden dashboard (Chromium also throttles hidden pages' timers). */
export const HIDDEN_MS = 30 * 60 * 1000;

/**
 * Runs |run| now and then every |intervalMs| while the page is visible, every max(interval, 30 min) while it is
 * hidden, at once when it becomes visible again if a run is due, on REFRESH_EVENT (all widgets, or only widget |id|
 * when the event's detail names one: the widget menu's Refresh), and when the network comes back.
 * Returns the stop function.
 */
export function every(intervalMs: number, run: () => Promise<void> | void, id = ''): () => void {
  let last = 0;
  let timer: ReturnType<typeof setTimeout> | undefined;
  let running = false;
  let stopped = false;
  const wait = () => (document.visibilityState === 'hidden' ? Math.max(intervalMs, HIDDEN_MS) : intervalMs);
  const plan = () => {
    clearTimeout(timer);
    if (!stopped) timer = setTimeout(tick, Math.max(1000, last + wait() - Date.now()));
  };
  const tick = async () => {
    if (running || stopped) return;
    running = true;
    clearTimeout(timer);
    last = Date.now();
    try {
      await run();
    } catch {
      /* The widget shows its own error. */
    } finally {
      running = false;
      plan();
    }
  };
  const onVisible = () => {
    if (document.visibilityState === 'visible' && Date.now() - last >= intervalMs) void tick();
    else plan();
  };
  const now = () => void tick();
  const onRefresh = (e: Event) => {
    const only = (e as CustomEvent<string | undefined>).detail;
    if (!only || only === id) void tick();
  };
  document.addEventListener('visibilitychange', onVisible);
  addEventListener(REFRESH_EVENT, onRefresh);
  addEventListener('online', now);
  void tick();
  return () => {
    stopped = true;
    clearTimeout(timer);
    document.removeEventListener('visibilitychange', onVisible);
    removeEventListener(REFRESH_EVENT, onRefresh);
    removeEventListener('online', now);
  };
}

const rtf = new Intl.RelativeTimeFormat(undefined, { numeric: 'auto', style: 'short' });
/** "just now", "5 min. ago", "3 hr. ago", "2 days ago". */
export function ago(ms: number, now = Date.now()): string {
  const s = Math.round((now - ms) / 1000);
  if (s < 45) return 'just now';
  const m = Math.round(s / 60);
  if (m < 60) return rtf.format(-m, 'minute');
  const h = Math.round(m / 60);
  if (h < 24) return rtf.format(-h, 'hour');
  return rtf.format(-Math.round(h / 24), 'day');
}

/** The host of an address, without "www.". */
export function hostOf(url: string): string {
  try {
    return new URL(url).hostname.replace(/^www\./, '');
  } catch {
    return '';
  }
}
