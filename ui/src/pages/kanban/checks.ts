// A card's checklist edits (WRK-002; the lazy checklist and card sheet chunks): pure, like ./board.ts, each returning a
// new board (the same one when nothing changed).
import { LIMITS, newId, updateCard, type Board, type Check } from './board';

const withChecks = (b: Board, cardId: string, fn: (list: Check[]) => Check[] | null): Board => {
  const c = b.cards[cardId];
  const next = c && fn(c.checks);
  return next ? updateCard(b, cardId, { checks: next }) : b;
};

/** Adds an item at `at` (default: the end). Returns the board and the new item's id ('' when nothing was added). */
export function addCheck(b: Board, cardId: string, text: string, at = Infinity): [Board, string] {
  const t = text.trim().slice(0, LIMITS.title);
  const c = b.cards[cardId];
  if (!t || !c || c.checks.length >= LIMITS.checks) return [b, ''];
  const id = newId((x) => c.checks.some((k) => k.id === x));
  const list = [...c.checks];
  list.splice(Math.max(0, Math.min(at, list.length)), 0, { id, text: t, done: false });
  return [updateCard(b, cardId, { checks: list }), id];
}

/** Changes an item's text (cut to the limit; an empty text keeps the old one) or its done state. */
export function editCheck(b: Board, cardId: string, checkId: string, patch: { text?: string; done?: boolean }): Board {
  return withChecks(b, cardId, (list) => {
    const i = list.findIndex((k) => k.id === checkId);
    if (i < 0) return null;
    const old = list[i]!;
    const text = patch.text === undefined ? old.text : patch.text.trim() ? patch.text.slice(0, LIMITS.title) : old.text;
    const done = patch.done ?? old.done;
    if (text === old.text && done === old.done) return null;
    const next = [...list];
    next[i] = { ...old, text, done };
    return next;
  });
}

export function removeCheck(b: Board, cardId: string, checkId: string): Board {
  return withChecks(b, cardId, (list) => (list.some((k) => k.id === checkId) ? list.filter((k) => k.id !== checkId) : null));
}

/** Moves an item to index `to` (its index once taken out). */
export function moveCheck(b: Board, cardId: string, checkId: string, to: number): Board {
  return withChecks(b, cardId, (list) => {
    const from = list.findIndex((k) => k.id === checkId);
    if (from < 0) return null;
    const next = list.filter((k) => k.id !== checkId);
    const at = Math.max(0, Math.min(to, next.length));
    if (at === from) return null;
    next.splice(at, 0, list[from]!);
    return next;
  });
}

/** Ticks every item (or clears every tick when all are done). */
export function toggleAll(b: Board, cardId: string): Board {
  return withChecks(b, cardId, (list) => {
    if (!list.length) return null;
    const done = !list.every((k) => k.done);
    return list.map((k) => (k.done === done ? k : { ...k, done }));
  });
}
