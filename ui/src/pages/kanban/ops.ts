// Board edits used by the lazy chunks only (drag and drop, archive, column menu, card sheet; WRK-002): the page
// budget. Pure, like ./board.ts.
import { parseTone } from '../../lib/tones';
import { LIMITS, NO_FILTER, PRIORITIES, daysTo, filterCount, locate, newId, taken, mapCol, type Board, type Card, type Filter } from './board';

/** Deletes a column; its cards go to the archive (restorable). */
export function deleteColumn(b: Board, colId: string): Board {
  const col = b.columns.find((c) => c.id === colId);
  if (!col) return b;
  const cards = { ...b.cards };
  for (const id of col.cards) cards[id] = { ...cards[id]!, col: colId };
  return { ...b, cards, columns: b.columns.filter((c) => c !== col), archive: [...[...col.cards].reverse(), ...b.archive] };
}

/** Back to the column it came from (top), or the first column when that one is gone. */
export function restoreCard(b: Board, cardId: string): Board {
  if (!b.archive.includes(cardId) || !b.columns.length) return b;
  const card = b.cards[cardId]!;
  const colId = b.columns.some((c) => c.id === card.col) ? card.col! : b.columns[0]!.id;
  const { col: _c, ...rest } = card;
  const next = mapCol(b, colId, (c) => ({ ...c, cards: [cardId, ...c.cards] }));
  return { ...next, cards: { ...b.cards, [cardId]: rest }, archive: b.archive.filter((id) => id !== cardId) };
}

/** Deletes an archived card for good. */
export function deleteCard(b: Board, cardId: string): Board {
  if (!b.archive.includes(cardId)) return b;
  const { [cardId]: _gone, ...cards } = b.cards;
  return { ...b, cards, archive: b.archive.filter((id) => id !== cardId) };
}

export function addLabel(b: Board, name: string, color: string): [Board, string] {
  const n = name.trim().slice(0, LIMITS.label);
  if (!n || b.labels.length >= LIMITS.labels) return [b, ''];
  const same = b.labels.find((l) => l.name.toLowerCase() === n.toLowerCase());
  if (same) return [b, same.id];
  const id = newId(taken(b));
  return [{ ...b, labels: [...b.labels, { id, name: n, color: parseTone(color) || 'grey' }] }, id];
}

export function removeLabel(b: Board, labelId: string): Board {
  const cards = { ...b.cards };
  for (const c of Object.values(b.cards)) if (c.labels.includes(labelId)) cards[c.id] = { ...c, labels: c.labels.filter((l) => l !== labelId) };
  return { ...b, cards, labels: b.labels.filter((l) => l.id !== labelId) };
}

export function moveColumn(b: Board, colId: string, to: number): Board {
  const from = b.columns.findIndex((c) => c.id === colId);
  if (from < 0) return b;
  const columns = [...b.columns];
  const [col] = columns.splice(from, 1);
  const at = Math.max(0, Math.min(to, columns.length));
  if (at === from) return b;
  columns.splice(at, 0, col!);
  return { ...b, columns };
}

/** Moves a card to column `toCol` at `toIndex` (its index in the destination list once it was taken out). */
export function moveCard(b: Board, cardId: string, toCol: string, toIndex: number): Board {
  const from = locate(b, cardId);
  const dest = b.columns.findIndex((c) => c.id === toCol);
  if (!from || dest < 0) return b;
  const src = b.columns[from.col]!;
  if (from.col === dest) {
    const list = src.cards.filter((id) => id !== cardId);
    const at = Math.max(0, Math.min(toIndex, list.length));
    if (at === from.index) return b;
    list.splice(at, 0, cardId);
    return mapCol(b, toCol, (c) => ({ ...c, cards: list }));
  }
  const columns = b.columns.map((c, i) => {
    if (i === from.col) return { ...c, cards: c.cards.filter((id) => id !== cardId) };
    if (i === dest) {
      const list = [...c.cards];
      list.splice(Math.max(0, Math.min(toIndex, list.length)), 0, cardId);
      return { ...c, cards: list };
    }
    return c;
  });
  return { ...b, columns };
}

/** The slot for a pointer at `y` among the other cards' vertical midpoints (top to bottom). */
export function dropIndex(mids: readonly number[], y: number): number {
  let i = 0;
  while (i < mids.length && y > mids[i]!) i++;
  return i;
}

/** The column under (or nearest to) a pointer at `x`, given each column's [left, right]. -1 when there is none. */
export function columnAt(spans: readonly (readonly [number, number])[], x: number): number {
  let best = -1;
  let dist = Infinity;
  spans.forEach(([l, r], i) => {
    const d = x < l ? l - x : x > r ? x - r : 0;
    if (d < dist) {
      dist = d;
      best = i;
    }
  });
  return best;
}

/** A drop slot counted among the shown (filtered) cards -> the index in the full list (the dragged card left out). */
export function fullIndex(list: readonly string[], shown: readonly string[], slot: number, dragged: string): number {
  const rest = list.filter((id) => id !== dragged);
  const vis = shown.filter((id) => id !== dragged);
  if (slot < vis.length) return rest.indexOf(vis[slot]!);
  if (!vis.length) return rest.length;
  return rest.indexOf(vis[vis.length - 1]!) + 1;
}

/** 'YYYY-MM-DD' of today + days (local time). */
export function isoDay(days = 0, now = new Date()): string {
  const t = new Date(now.getFullYear(), now.getMonth(), now.getDate() + days);
  return [t.getFullYear(), String(t.getMonth() + 1).padStart(2, '0'), String(t.getDate()).padStart(2, '0')].join('-');
}

/** A copy of a card right below it (same content, new ids). */
export function duplicateCard(b: Board, cardId: string, now = Date.now()): [Board, string] {
  const at = locate(b, cardId);
  if (!at || Object.keys(b.cards).length >= LIMITS.cards) return [b, ''];
  const id = newId(taken(b));
  const src = b.cards[cardId]!;
  const checks = src.checks.map((k) => ({ ...k, id: newId() }));
  const next = mapCol(b, b.columns[at.col]!.id, (c) => {
    const list = [...c.cards];
    list.splice(at.index + 1, 0, id);
    return { ...c, cards: list };
  });
  return [{ ...next, cards: { ...b.cards, [id]: { ...src, id, checks, created: now } } }, id];
}

/** Search and filter (null when neither is set): every word must appear in the title, description, checklist or a
 *  label name, or be the priority's name (case-insensitive), and the card must pass the filter. */
export function matcher(b: Board, query: string, f: Filter = NO_FILTER, now = new Date()): ((c: Card) => boolean) | null {
  const words = query.toLowerCase().split(/\s+/).filter(Boolean);
  if (!words.length && !filterCount(f)) return null;
  const names = new Map(b.labels.map((l) => [l.id, l.name.toLowerCase()]));
  const prios = new Set(f.prio);
  const inDue = (due: string) => {
    if (!f.due) return true;
    if (f.due === 'none') return !due;
    if (!due) return false;
    const d = daysTo(due, now);
    return f.due === 'overdue' ? d < 0 : d >= 0 && d <= 7;
  };
  return (c) => {
    if ((prios.size && !prios.has(c.prio)) || (f.labels.length && !c.labels.some((l) => f.labels.includes(l))) || !inDue(c.due)) return false;
    if (!words.length) return true;
    const hay = [c.title, c.desc, ...c.checks.map((x) => x.text)].join('\n').toLowerCase() + '\n' + c.labels.map((l) => names.get(l) ?? '').join('\n');
    const prio = PRIORITIES[c.prio]!.toLowerCase();
    return words.every((w) => hay.includes(w) || (c.prio > 0 && w === prio));
  };
}
