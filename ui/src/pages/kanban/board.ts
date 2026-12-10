// The Kanban board document (WRK-002): schema v2 (validation: ./schema.ts), and the common edits as pure functions
// returning a new board that shares the untouched parts (lib/undo.ts keeps old boards as undo steps; rare ones: ./ops.ts).
//
// data = { v: 2, columns: Column[], cards: { [id]: Card }, labels: Label[], archive: string[] }
// v2 (2026-12-10) added card.open (its checklist shown expanded on the board); a v1 board reads as v2 with every
// card closed (./schema.ts), and a v2 board read by an older version simply loses the flag.
// A card is in exactly one column's `cards` list or in `archive` (newest first; `card.col` is where it was).

export const VERSION = 2;
export const LIMITS = { columns: 60, cards: 5000, title: 500, desc: 20000, checks: 200, labels: 40, label: 40, wip: 999 };

export interface Check {
  id: string;
  text: string;
  done: boolean;
}
export interface Card {
  id: string;
  title: string;
  desc: string;
  /** Tone: '' (theme), preset or '#rrggbb' (lib/tones.ts). */
  color: string;
  labels: string[];
  /** 'YYYY-MM-DD' or ''. */
  due: string;
  /** 0 none, 1 low, 2 medium, 3 high, 4 urgent. */
  prio: number;
  checks: Check[];
  /** The checklist is shown expanded on the board (a view state: kept across undo, ./board.ts keepOpen). */
  open: boolean;
  created: number;
  /** Archived cards: the column it came from. */
  col?: string;
}
export interface Column {
  id: string;
  title: string;
  color: string;
  /** Work-in-progress limit, 0 = none. */
  wip: number;
  collapsed: boolean;
  cards: string[];
}
export interface Label {
  id: string;
  name: string;
  color: string;
}
export interface Board {
  v: number;
  columns: Column[];
  cards: Record<string, Card>;
  labels: Label[];
  archive: string[];
}

export const PRIORITIES = ['None', 'Low', 'Medium', 'High', 'Urgent'] as const;

export const DUE = /^\d{4}-\d{2}-\d{2}$/;

export function newId(taken: (id: string) => boolean = () => false): string {
  for (;;) {
    const id = Array.from(crypto.getRandomValues(new Uint8Array(6)), (b) => (b % 36).toString(36)).join('');
    if (!taken(id)) return id;
  }
}

export const toJson = (b: Board) => b as unknown as Record<string, unknown>;

// ------------------------------------------------------------------ edits

export const taken = (b: Board) => (id: string) => !!b.cards[id] || b.columns.some((c) => c.id === id) || b.labels.some((l) => l.id === id);
export const mapCol = (b: Board, colId: string, fn: (c: Column) => Column): Board => ({ ...b, columns: b.columns.map((c) => (c.id === colId ? fn(c) : c)) });

export function addColumn(b: Board, title: string, at = b.columns.length): [Board, string] {
  if (b.columns.length >= LIMITS.columns) return [b, ''];
  const id = newId(taken(b));
  const columns = [...b.columns];
  columns.splice(Math.max(0, Math.min(at, columns.length)), 0, { id, title: title.slice(0, LIMITS.title), color: '', wip: 0, collapsed: false, cards: [] });
  return [{ ...b, columns }, id];
}

export function setColumn(b: Board, colId: string, patch: Partial<Pick<Column, 'title' | 'color' | 'wip' | 'collapsed'>>): Board {
  return mapCol(b, colId, (c) => ({ ...c, ...patch }));
}


export function addCard(b: Board, colId: string, title: string, at = Infinity, now = Date.now()): [Board, string] {
  const t = title.trim().slice(0, LIMITS.title);
  if (!t || Object.keys(b.cards).length >= LIMITS.cards || !b.columns.some((c) => c.id === colId)) return [b, ''];
  const id = newId(taken(b));
  const card: Card = { id, title: t, desc: '', color: '', labels: [], due: '', prio: 0, checks: [], open: false, created: now };
  const next = mapCol(b, colId, (c) => {
    const list = [...c.cards];
    list.splice(Math.max(0, Math.min(at, list.length)), 0, id);
    return { ...c, cards: list };
  });
  return [{ ...next, cards: { ...b.cards, [id]: card } }, id];
}

export function updateCard(b: Board, id: string, patch: Partial<Omit<Card, 'id'>>): Board {
  const c = b.cards[id];
  if (!c) return b;
  const next = { ...c, ...patch };
  if (patch.title !== undefined) next.title = patch.title.slice(0, LIMITS.title);
  if (patch.desc !== undefined) next.desc = patch.desc.slice(0, LIMITS.desc);
  return { ...b, cards: { ...b.cards, [id]: next } };
}

/** Where a card is: column index and position, or null (archived / unknown). */
export function locate(b: Board, cardId: string): { col: number; index: number } | null {
  for (let col = 0; col < b.columns.length; col++) {
    const index = b.columns[col]!.cards.indexOf(cardId);
    if (index >= 0) return { col, index };
  }
  return null;
}


export function archiveCard(b: Board, cardId: string): Board {
  const at = locate(b, cardId);
  if (!at) return b;
  const col = b.columns[at.col]!;
  const next = mapCol(b, col.id, (c) => ({ ...c, cards: c.cards.filter((id) => id !== cardId) }));
  return { ...next, cards: { ...b.cards, [cardId]: { ...b.cards[cardId]!, col: col.id } }, archive: [cardId, ...b.archive] };
}

/** An undo / redo step keeps today's expanded checklists (a view state, not an edit): `next` with `cur`'s open flags. */
export function keepOpen(next: Board, cur: Board): Board {
  let cards: Record<string, Card> | null = null;
  for (const id in next.cards) {
    const o = cur.cards[id]?.open;
    if (o !== undefined && o !== next.cards[id]!.open) (cards ??= { ...next.cards })[id] = { ...next.cards[id]!, open: o };
  }
  return cards ? { ...next, cards } : next;
}

// ------------------------------------------------------------------ reading

export const progress = (c: Card) => ({ done: c.checks.filter((x) => x.done).length, total: c.checks.length });

/** Whole days from today (local time) to a 'YYYY-MM-DD' date: -1 yesterday, 0 today, 1 tomorrow. */
export function daysTo(due: string, now = new Date()): number {
  const [y, m, d] = due.split('-').map(Number);
  return Math.round((new Date(y!, m! - 1, d!).getTime() - new Date(now.getFullYear(), now.getMonth(), now.getDate()).getTime()) / 864e5);
}

/** 'overdue' (before today), 'today', 'soon' (within 2 days) or ''. */
export function dueState(due: string, now = new Date()): 'overdue' | 'today' | 'soon' | '' {
  if (!DUE.test(due)) return '';
  const days = daysTo(due, now);
  return days < 0 ? 'overdue' : days === 0 ? 'today' : days <= 2 ? 'soon' : '';
}

/** 'Today', 'Tomorrow', 'Yesterday', else a short date ('Dec 12'; the year when it is not this year). */
export function dueLabel(due: string, now = new Date()): string {
  if (!DUE.test(due)) return '';
  const days = daysTo(due, now);
  if (days >= -1 && days <= 1) return ['Yesterday', 'Today', 'Tomorrow'][days + 1]!;
  const [y, m, d] = due.split('-').map(Number);
  return new Date(y!, m! - 1, d!).toLocaleDateString(undefined, { month: 'short', day: 'numeric', ...(y !== now.getFullYear() ? { year: 'numeric' } : {}) });
}

/** The board's filter (besides the search words; ./ops.ts matcher): any of these priorities / labels, a due range. */
export interface Filter {
  prio: number[];
  labels: string[];
  /** 'overdue', 'week' (today to 7 days ahead), 'none' (no date) or '' (any). */
  due: '' | 'overdue' | 'week' | 'none';
}
export const NO_FILTER: Filter = { prio: [], labels: [], due: '' };
export const filterCount = (f: Filter) => f.prio.length + f.labels.length + (f.due ? 1 : 0);
