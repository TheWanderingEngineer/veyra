// Typed client of the workspace.* bridge (docs/bridge/workspace.md) for the workspace tab pages (veyra://kanban/,
// canvas, mindmap, dashboard, pomodoro). Outside CEF an in-memory dev mock answers (localStorage-backed), so a page
// can be built with `npm run dev`. Replies are validated here; `data` stays the page's own to validate.
import { connectPage, PageBridgeError, type PageEvent } from './page-bridge';

export type Kind = 'kanban' | 'canvas' | 'mindmap' | 'dashboard' | 'pomodoro';
export const KINDS: readonly Kind[] = ['kanban', 'canvas', 'mindmap', 'dashboard', 'pomodoro'];
export const DEFAULT_TITLE: Record<Kind, string> = {
  kanban: 'Kanban board',
  canvas: 'Canvas',
  mindmap: 'Mind map',
  dashboard: 'Dashboard',
  pomodoro: 'Pomodoro',
};

export interface DocMeta {
  id: string;
  kind: Kind;
  title: string;
  createdMs: number;
  modifiedMs: number;
  rev: number;
}
export interface Doc extends DocMeta {
  data: Record<string, unknown>;
}

const isObj = (v: unknown): v is Record<string, unknown> => typeof v === 'object' && v !== null && !Array.isArray(v);
const isKind = (v: unknown): v is Kind => typeof v === 'string' && (KINDS as readonly string[]).includes(v);

export function parseMeta(v: unknown): DocMeta | null {
  if (!isObj(v) || typeof v.id !== 'string' || !/^[0-9a-f]{16}$/.test(v.id) || !isKind(v.kind)) return null;
  const num = (x: unknown) => (typeof x === 'number' && Number.isFinite(x) ? x : 0);
  const title = typeof v.title === 'string' && v.title.trim() ? v.title.slice(0, 120) : DEFAULT_TITLE[v.kind];
  return { id: v.id, kind: v.kind, title, createdMs: num(v.createdMs), modifiedMs: num(v.modifiedMs), rev: num(v.rev) };
}

export function parseDoc(v: unknown): Doc | null {
  const meta = parseMeta(v);
  if (!meta || !isObj(v)) return null;
  return { ...meta, data: isObj(v.data) ? v.data : {} };
}

/** The document id in this page's URL (`?id=`), or "". */
export function docIdFromUrl(href = location.href): string {
  try {
    const id = new URL(href).searchParams.get('id') ?? '';
    return /^[0-9a-f]{16}$/.test(id) ? id : '';
  } catch {
    return '';
  }
}

/** This page instance's id (workspace.save `instance`, echoed as workspace.changed `by`). */
export const INSTANCE = Array.from(crypto.getRandomValues(new Uint8Array(8)), (b) => b.toString(16).padStart(2, '0')).join('');

const bridge = connectPage(async (cmd, args) => (await import('./workspaceMock')).workspaceDevMock(cmd, args));
export const isMock = bridge.mock;

/** A save based on an old rev (409): the page reloads and re-applies. */
export const isConflict = (e: unknown) => e instanceof PageBridgeError && e.code === 409;
export const isMissing = (e: unknown) => e instanceof PageBridgeError && e.code === 404;
/** A 404 for a document in "recently deleted" (30 days): the page offers Restore. */
export const isRestorable = (e: unknown) => isMissing(e) && (e as Error).message.endsWith(': deleted');

export const workspace = {
  call: (cmd: string, args: Record<string, unknown> = {}) => bridge.call(cmd, args),
  async get(id: string): Promise<Doc> {
    const d = parseDoc(await bridge.call('workspace.get', { id }));
    if (!d) throw new Error('workspace.get: bad reply');
    return d;
  },
  async save(id: string, rev: number, change: { data?: Record<string, unknown>; title?: string }): Promise<number> {
    const r = await bridge.call('workspace.save', { id, rev, instance: INSTANCE, ...change });
    const next = isObj(r) && typeof r.rev === 'number' ? r.rev : NaN;
    if (!Number.isFinite(next)) throw new Error('workspace.save: bad reply');
    return next;
  },
  async create(kind: Kind, title?: string, data?: Record<string, unknown>): Promise<DocMeta> {
    const m = parseMeta(await bridge.call('workspace.create', { kind, ...(title ? { title } : {}), ...(data ? { data } : {}) }));
    if (!m) throw new Error('workspace.create: bad reply');
    return m;
  },
  async list(kind?: Kind): Promise<DocMeta[]> {
    const r = await bridge.call('workspace.list', kind ? { kind } : {});
    return isObj(r) && Array.isArray(r.docs) ? r.docs.map(parseMeta).filter((m): m is DocMeta => m !== null) : [];
  },
  open: (kind: Kind) => bridge.call('workspace.open', { kind }),
  /** Keeps this tab awake (no tab sleeping, MEM-001) while true: a save in flight (autosaver does it) or work running. */
  busy: (busy: boolean) => bridge.call('workspace.busy', { busy }),
  /**
   * A browser-side alarm at |at| (wall-clock ms; 0 cancels): `workspace.alarm` arrives then, and with |tick| a
   * `workspace.tick` every second until it does, however long the tab is hidden (Chromium throttles hidden pages'
   * timers). The tab never sleeps while one is set. One per page; setting it again replaces it.
   */
  alarm: (at: number, tick = false) => bridge.call('workspace.alarm', { at: Math.round(at), tick }),
  remove: (id: string) => bridge.call('workspace.delete', { id }),
  restore: (id: string) => bridge.call('workspace.restore', { id }),
  duplicate: async (id: string) => parseMeta(await bridge.call('workspace.duplicate', { id })),
  /** The page's one event subscription. Own saves (by === INSTANCE) are filtered out. */
  subscribe(listener: (e: PageEvent) => void): void {
    const filtered = (e: PageEvent) => {
      if (e.event === 'workspace.changed' && e.data.by === INSTANCE) return;
      listener(e);
    };
    if (isMock) void import('./workspaceMock').then((m) => m.onWorkspaceMockEvent(filtered));
    else bridge.subscribe(filtered);
  },
};

/**
 * Debounced saving for one document: `schedule(data)` after every change; flushes ~400 ms after the last one and on
 * pagehide / hidden. On a 409 conflict calls `onConflict` (reload and re-apply), on other errors retries with backoff.
 */
export function autosaver(id: string, initialRev: number, onConflict: (current: Doc) => void, delay = 400) {
  let rev = initialRev;
  let pending: { data?: Record<string, unknown>; title?: string } | null = null;
  let timer: ReturnType<typeof setTimeout> | undefined;
  let saving: Promise<void> | null = null;
  let failures = 0;
  // The tab stays awake while a change is not saved yet (workspace.busy; reported on changes of state only).
  let reported = false;
  const report = (busy: boolean) => {
    if (busy === reported) return;
    reported = busy;
    workspace.busy(busy).catch(() => {});
  };
  const flush = async (): Promise<void> => {
    clearTimeout(timer);
    if (saving) await saving;
    if (!pending) return;
    const change = pending;
    pending = null;
    saving = (async () => {
      try {
        rev = await workspace.save(id, rev, change);
        failures = 0;
      } catch (e) {
        if (isConflict(e)) {
          onConflict(await workspace.get(id));
          return;
        }
        pending = { ...change, ...(pending ?? {}) };
        failures++;
        timer = setTimeout(() => void flush(), Math.min(30000, 500 * 2 ** failures));
      }
    })();
    await saving;
    saving = null;
    if (!pending) report(false);
  };
  const onHide = () => {
    if (document.visibilityState === 'hidden') void flush();
  };
  addEventListener('pagehide', () => void flush());
  document.addEventListener('visibilitychange', onHide);
  return {
    get rev() {
      return rev;
    },
    /** After a reload (conflict or another tab's change): continue from this rev. */
    reset(next: number) {
      rev = next;
    },
    schedule(change: { data?: Record<string, unknown>; title?: string }) {
      pending = { ...(pending ?? {}), ...change };
      report(true);
      clearTimeout(timer);
      timer = setTimeout(() => void flush(), delay);
    },
    flush,
    get dirty() {
      return pending !== null || saving !== null;
    },
  };
}
