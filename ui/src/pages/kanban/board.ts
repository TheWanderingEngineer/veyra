// The Kanban board document (WRK-002): schema v1 (validation: ./schema.ts), and the common edits as pure functions
// returning a new board that shares the untouched parts (lib/undo.ts keeps old boards as undo steps; rare ones: ./ops.ts).
//
// data = { v: 1, columns: Column[], cards: { [id]: Card }, labels: Label[], archive: string[] }
// A card is in exactly one column's `cards` list or in `archive` (newest first; `card.col` is where it was).

export const VERSION = 1;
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
  const card: Card = { id, title: t, desc: '', color: '', labels: [], due: '', prio: 0, checks: [], created: now };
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

// ------------------------------------------------------------------ reading

export const progress = (c: Card) => ({ done: c.checks.filter((x) => x.done).length, total: c.checks.length });

/** 'overdue' (before today), 'today', 'soon' (within 2 days) or ''. */
export function dueState(due: string, now = new Date()): 'overdue' | 'today' | 'soon' | '' {
  if (!DUE.test(due)) return '';
  const today = `${now.getFullYear()}-${String(now.getMonth() + 1).padStart(2, '0')}-${String(now.getDate()).padStart(2, '0')}`;
  if (due < today) return 'overdue';
  if (due === today) return 'today';
  const [y, m, d] = due.split('-').map(Number);
  const days = (new Date(y!, m! - 1, d!).getTime() - new Date(now.getFullYear(), now.getMonth(), now.getDate()).getTime()) / 864e5;
  return days <= 2 ? 'soon' : '';
}

export function dueLabel(due: string, now = new Date()): string {
  if (!DUE.test(due)) return '';
  const [y, m, d] = due.split('-').map(Number);
  const date = new Date(y!, m! - 1, d!);
  return date.toLocaleDateString(undefined, { month: 'short', day: 'numeric', ...(y !== now.getFullYear() ? { year: 'numeric' } : {}) });
}


