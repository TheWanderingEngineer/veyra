// Several selected tabs in the tab list (TAB-011): which tabs a Ctrl/Cmd-click or a Shift-click selects. Pure data,
// unit tested in ui/tests/tabsplus.test.mjs; lib/tabsPlus.svelte.ts applies it to TabList.svelte's selection.
//
// The selection is the sidebar's own (the browser process only sees the actions taken on it) and never holds a single
// tab: one tab is just the active tab. Like Chrome, the first Ctrl/Cmd-click selects the active tab together with the
// clicked one, without switching tabs; another Ctrl/Cmd-click adds or removes a tab. Shift-click selects every tab
// shown between the anchor (the last tab Ctrl/Cmd-clicked, else the active tab) and the clicked one; Ctrl/Cmd+Shift
// adds that range to the selection. A plain click, Esc or a tab switch clears it.

export interface Selection {
  ids: number[];
  /** Where the next Shift-click range starts (null: the active tab). */
  anchor: number | null;
}

export const EMPTY: Selection = { ids: [], anchor: null };

/** At least two tabs, or nothing. */
const atLeastTwo = (ids: number[]): number[] => (ids.length > 1 ? ids : []);

/** Ctrl/Cmd-click on |id|. |order|: the tab ids in list order (the result keeps it). */
export function toggle(sel: Selection, id: number, activeId: number | null, order: readonly number[]): Selection {
  let ids = sel.ids.length ? [...sel.ids] : activeId !== null && activeId !== id ? [activeId] : [];
  ids = ids.includes(id) ? ids.filter((x) => x !== id) : [...ids, id];
  const set = new Set(ids);
  return { ids: atLeastTwo(order.filter((x) => set.has(x))), anchor: id };
}

/**
 * Shift-click on |id| (|add|: Ctrl/Cmd+Shift). |order|: the tab ids the list shows, in order (tabs of a collapsed
 * group are not shown, so a range never picks them).
 */
export function range(sel: Selection, id: number, activeId: number | null, order: readonly number[], add = false): Selection {
  const from = sel.anchor !== null && order.includes(sel.anchor) ? sel.anchor : activeId;
  const a = from === null ? -1 : order.indexOf(from);
  const b = order.indexOf(id);
  if (b < 0) return sel;
  const span = a < 0 ? [id] : order.slice(Math.min(a, b), Math.max(a, b) + 1);
  const set = new Set(add ? [...sel.ids, ...span] : span);
  // The anchor stays: the next Shift-click spans from the same tab.
  return { ids: atLeastTwo(order.filter((x) => set.has(x))), anchor: from };
}

/** Drops tabs that are gone (closed, moved to another window); |order|: every tab id of the window. */
export function prune(sel: Selection, order: readonly number[]): Selection {
  if (!sel.ids.length) return sel.anchor === null || order.includes(sel.anchor) ? sel : { ...sel, anchor: null };
  const ids = atLeastTwo(sel.ids.filter((x) => order.includes(x)));
  if (ids.length === sel.ids.length) return sel;
  return { ids, anchor: sel.anchor !== null && order.includes(sel.anchor) ? sel.anchor : null };
}

/** Shift+Up / Shift+Down from the focused tab |from| to |to| (keyboard): the range from the anchor to |to|. */
export function extend(sel: Selection, from: number, to: number, activeId: number | null, order: readonly number[]): Selection {
  const start = sel.ids.length && sel.anchor !== null ? sel : { ids: [], anchor: from };
  return range(start, to, activeId, order);
}
