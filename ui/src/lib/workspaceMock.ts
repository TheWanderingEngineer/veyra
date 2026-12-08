// Dev stand-in for the workspace.* bridge (`npm run dev` only, never loaded inside Veyra): documents in localStorage.
import { DEFAULT_TITLE, KINDS, type Kind } from './workspace';
import { PageBridgeError, type PageEvent } from './page-bridge';

interface Row {
  id: string;
  kind: Kind;
  title: string;
  createdMs: number;
  modifiedMs: number;
  rev: number;
  data: Record<string, unknown>;
  deletedMs?: number;
}

const KEY = 'veyra.workspaceMock';
const load = (): Record<string, Row> => {
  try {
    return JSON.parse(localStorage.getItem(KEY) ?? '{}') as Record<string, Row>;
  } catch {
    return {};
  }
};
const store = (rows: Record<string, Row>) => localStorage.setItem(KEY, JSON.stringify(rows));
const listeners: ((e: PageEvent) => void)[] = [];
let lastCmd = '';
let alarmTimer: ReturnType<typeof setTimeout> | undefined;
let tickTimer: ReturnType<typeof setInterval> | undefined;
const fail = (code: number, message: string) => new PageBridgeError(lastCmd, code, message);
const meta = ({ data: _d, deletedMs: _x, ...m }: Row) => m;
const newId = () => Array.from(crypto.getRandomValues(new Uint8Array(8)), (b) => b.toString(16).padStart(2, '0')).join('');

export function onWorkspaceMockEvent(l: (e: PageEvent) => void) {
  listeners.push(l);
}

export function workspaceDevMock(cmd: string, a: Record<string, unknown>): unknown {
  lastCmd = cmd;
  const rows = load();
  const row = (id: unknown) => {
    const r = typeof id === 'string' ? rows[id] : undefined;
    if (!r || r.deletedMs) throw fail(404, r ? 'deleted' : 'unknown id');
    return r;
  };
  const emit = (r: Row, by = '') => listeners.forEach((l) => l({ event: 'workspace.changed', data: { id: r.id, rev: r.rev, kind: r.kind, by } }));
  switch (cmd) {
    case 'workspace.create':
    case 'workspace.open': {
      const kind = a.kind as Kind;
      if (!KINDS.includes(kind)) throw fail(400, 'kind');
      const now = Date.now();
      const r: Row = { id: newId(), kind, title: (a.title as string) || DEFAULT_TITLE[kind], createdMs: now, modifiedMs: now, rev: 1, data: (a.data as Record<string, unknown>) ?? {} };
      rows[r.id] = r;
      store(rows);
      if (cmd === 'workspace.open') {
        location.search = `?id=${r.id}`;
        return { id: r.id };
      }
      return meta(r);
    }
    case 'workspace.get':
      return row(a.id);
    case 'workspace.save': {
      const r = row(a.id);
      if (a.rev !== r.rev) throw fail(409, String(r.rev));
      if (a.data) r.data = a.data as Record<string, unknown>;
      if (typeof a.title === 'string' && a.title.trim()) r.title = a.title.trim().slice(0, 120);
      r.rev++;
      r.modifiedMs = Date.now();
      store(rows);
      emit(r, String(a.instance ?? ''));
      return { rev: r.rev };
    }
    case 'workspace.list':
      return { docs: Object.values(rows).filter((r) => !r.deletedMs && (!a.kind || r.kind === a.kind)).sort((x, y) => y.modifiedMs - x.modifiedMs).map(meta) };
    case 'workspace.delete': {
      const r = row(a.id);
      r.deletedMs = Date.now();
      store(rows);
      emit(r);
      return { ok: true };
    }
    case 'workspace.restore': {
      const r = rows[a.id as string];
      if (!r) throw fail(404, 'unknown id');
      delete r.deletedMs;
      store(rows);
      emit(r);
      return { ok: true };
    }
    case 'workspace.duplicate': {
      const r = row(a.id);
      const now = Date.now();
      const c: Row = { ...structuredClone(r), id: newId(), title: `${r.title} copy`.slice(0, 120), createdMs: now, modifiedMs: now, rev: 1 };
      rows[c.id] = c;
      store(rows);
      return meta(c);
    }
    case 'workspace.busy':
      return { ok: true };
    case 'workspace.alarm': {
      clearTimeout(alarmTimer);
      clearInterval(tickTimer);
      const at = Number(a.at) || 0;
      if (at > 0) {
        const emitAll = (event: string) => listeners.forEach((l) => l({ event, data: { at, now: Date.now() } }));
        if (a.tick) tickTimer = setInterval(() => emitAll('workspace.tick'), 1000);
        alarmTimer = setTimeout(() => {
          clearInterval(tickTimer);
          emitAll('workspace.alarm');
        }, Math.max(0, at - Date.now()));
      }
      return { ok: true };
    }
    default:
      throw fail(404, `mock: ${cmd}`);
  }
}
