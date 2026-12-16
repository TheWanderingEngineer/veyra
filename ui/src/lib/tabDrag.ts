// Drag and drop in the vertical tab list (TAB-001, PIN-001, GRP-003), loaded on the first press on a tab (lazy
// chunk, keeps the sidebar bundle small). Pointer events: past a 5 px move the scroller captures the pointer, the
// list shows the result live (TabList renders `preview`, the other rows slide with FLIP from lib/motion.ts) while
// the dragged row, tile or whole group follows the pointer; the drop sends one tabs.move / groups.move. Rules
// (the native strip model applies the same): pinned tabs only in the grid, dropping into the grid pins and out of
// it unpins; between two tabs of a group, or right under its header, a tab joins that group; right after a group's
// last tab it stays in the group only if it was in it; a group never lands inside another group.
import { tick } from 'svelte';
import { MOTION } from './motion';
import { call, send, ui } from './store.svelte';
import type { Tab, TabGroup } from './types';

/** A list row: a tab (in a group: its position and the group size, for aria-posinset/setsize) or a group header. */
export type Row =
  | { key: string; tab: Tab; group: TabGroup | null; pos?: number; size?: number }
  | { key: string; head: TabGroup; count: number };

export interface DragHost {
  scroller: HTMLElement;
  /** The list: pinned tiles (.row.cell, grid cells) first, the "New tab" row (.row.newrow), then full-width rows (.row). */
  list: HTMLElement | undefined;
  buildRows(tabs: Tab[]): Row[];
  /** The tab list to show (null: the real one). |dragging| is false once the pointer is released. */
  setPreview(tabs: Tab[] | null, dragging: boolean): void;
  /** TAB-011: the selected tabs when the pressed tab is one of them: they move together (tabs.moveMany). */
  selection?: number[];
}

interface Target {
  index: number; // Final position among all tabs of the window (pinned ones included).
  group: number | null;
  pinned: boolean;
}

// Every list row and tile is --row-h tall (32 px compact, 36 comfortable: UI-008), with a 2 px gap between lines.
// Read when a drag starts.
let ROW = 32;
let PITCH = 34;

// --ease-spring (styles/tokens.css) for the Web Animations API, which takes no var().
const SPRING =
  'linear(0, 0.014 1.75%, 0.06 3.75%, 0.156 6.5%, 0.583 16.25%, 0.73 20.25%, 0.839 24%, 0.925 28%, 0.984 32.25%, 1.024 37.5%, 1.038 44.5%, 1.001 76.5%, 1)';

/** Drop settles still running (finished when the next drag starts). */
const settling: Animation[] = [];

let previewTimer = 0;
/** One drag at a time (a second press while one runs is ignored). */
let busy = false;
/**
 * Drops a press that has not moved yet. This module comes through a dynamic import after the pointerdown, so a quick
 * click's pointerup can come before the listeners: that press would stay "busy" until the next pointermove without a
 * button, and take over the next drag (with the wrong tab and no selection: the Mac's flaky two-tab drag).
 */
let dropPending: (() => void) | null = null;

export function startDrag(host: DragHost, down: PointerEvent, kind: 'tab' | 'group', id: number): void {
  // A new press means the last one was released, even if its pointerup came before this module.
  if (busy && dropPending) dropPending();
  if (busy) return;
  busy = true;
  ROW = parseFloat(getComputedStyle(document.documentElement).getPropertyValue('--row-h')) || 32;
  PITCH = ROW + 2;
  const { scroller } = host;
  const key = `${kind[0]}${id}`;
  let started = false;
  let grabY = 0;
  let target: Target | null = null;

  // TAB-011: a selected tab takes the other selected tabs of its kind (pinned or not) along.
  const pressed = ui.tabs.find((t) => t.id === id);
  const many =
    kind === 'tab' && host.selection && host.selection.length > 1
      ? new Set(ui.tabs.filter((t) => host.selection!.includes(t.id) && t.pinned === pressed?.pinned).map((t) => t.id))
      : null;
  const moving = (t: Tab) => (kind === 'tab' ? (many ? many.has(t.id) : t.id === id) : t.group === id);

  // WS-001: one unpinned tab dragged out of the sidebar over the page area: the browser shows where it would go in
  // a split view (split.dragOver, as fast as it answers); dropped there, the two tabs open side by side
  // (split.dragEnd) instead of moving. Back over the list (x -1) the drop zone goes.
  const splitable = kind === 'tab' && !many && !pressed?.pinned;
  let over = false;
  let outside = false;
  let asking = false;
  let at = [0, 0];
  const ask = (): void => {
    const [x, y] = at as [number, number];
    asking = true;
    void call('split.dragOver', { id, x, y }).catch(() => {}).finally(() => {
      asking = false;
      if (at[0] !== x || at[1] !== y) ask();
    });
  };
  function overPage(e: PointerEvent): boolean {
    const out = splitable && e.clientX >= innerWidth;
    if (!out && !over) return false;
    // Back over the list: one last x -1 clears the drop zone.
    over = outside = out;
    at = [out ? Math.round(e.clientX) : -1, Math.round(e.clientY)];
    if (!asking) ask();
    return out;
  }

  /** Rows without the dragged tab or group, each with the number of unpinned tabs (hidden ones too) before it. */
  function slots() {
    const rest = ui.tabs.filter((t) => !t.pinned && !moving(t));
    const rows = host.buildRows(rest);
    const before = rows.map((r) => rest.findIndex((t) => ('tab' in r ? t.id === r.tab.id : t.group === r.head.id)));
    return { rows, before, total: rest.length };
  }

  function compute(x: number, y: number): Target | null {
    const list = host.list;
    if (!list) return null;
    const self = ui.tabs.find((t) => t.id === id);
    const pinnedRest = ui.tabs.filter((t) => t.pinned && !moving(t)).length;
    const box = list.getBoundingClientRect();
    // Layout positions (offsetTop/Left ignore the FLIP transforms): where the full-width rows start, where the
    // pinned grid ends (just under its last tile: the "New tab" row after it belongs to the rows, a drop on it is a
    // drop above the first row; its own offsetTop moves while it is sticky), and the other pinned tiles.
    const firstRow = list.querySelector<HTMLElement>('.row:not(.cell, .newrow)');
    const rowsTop = firstRow ? firstRow.offsetTop : list.offsetHeight;
    const tiles = [...list.querySelectorAll<HTMLElement>('.row.cell')];
    const gridEnd = tiles.length ? Math.max(...tiles.map((el) => el.offsetTop + el.offsetHeight)) + 4 : 0;
    const cells = tiles.filter((el) => el.dataset.drag !== key);
    const px = x - box.left;
    const py = y - box.top;
    if (kind === 'tab' && (cells.length > 0 || self?.pinned) && py < gridEnd - 2) {
      // Pinned tiles: before the first tile further along (line by line, then left to right).
      let index = 0;
      for (const el of cells) {
        if (py < el.offsetTop - 1 || (py < el.offsetTop + ROW && px < el.offsetLeft + el.offsetWidth / 2)) break;
        index++;
      }
      return { index: Math.min(index, pinnedRest), group: null, pinned: true };
    }
    const { rows, before, total } = slots();
    // Center of the dragged row in row coordinates; the slot is after every row whose center is above it.
    const c = py - grabY - rowsTop + ROW / 2;
    let s = 0;
    while (s < rows.length && s * PITCH + ROW / 2 < c) s++;
    const above = rows[s - 1];
    const below = rows[s];
    const groupOf = (r: Row | undefined) => (!r ? 0 : 'head' in r ? (r.head.collapsed ? 0 : r.head.id) : (r.group?.id ?? 0));
    const belowInside = (g: number) => !!below && 'tab' in below && below.group?.id === g;
    let group: number | null = null;
    if (kind === 'group') {
      const g = groupOf(above);
      if (g && belowInside(g)) s = rows.findIndex((r) => 'head' in r && r.head.id === g);
    } else if (above && 'head' in above && !above.head.collapsed) {
      group = above.head.id;
    } else if (above && 'tab' in above && above.group) {
      const g = above.group.id;
      if (belowInside(g) || self?.group === g) group = g;
    }
    return { index: pinnedRest + (s < rows.length ? before[s]! : total), group, pinned: false };
  }

  function apply(t: Target): Tab[] {
    const moved = ui.tabs.filter(moving);
    const rest = ui.tabs.filter((x) => !moving(x));
    const placed = kind === 'tab' ? moved.map((x) => ({ ...x, pinned: t.pinned, group: t.pinned ? null : t.group })) : moved;
    return [...rest.slice(0, t.index), ...placed, ...rest.slice(t.index)];
  }

  /** The dragged tile, or the dragged row's wrapper (all rows of a dragged group), follows the pointer. */
  function follow(x: number, y: number): void {
    // The dragged row's wrapper; for a group its header and every row of its tabs.
    const keys = [key, ...(kind === 'group' || many ? ui.tabs.filter((t) => moving(t) && t.id !== id).map((t) => `t${t.id}`) : [])];
    const els = [...scroller.querySelectorAll<HTMLElement>(keys.map((k) => `.row[data-drag="${k}"]`).join())];
    const lead = els[0];
    const parent = lead?.offsetParent?.getBoundingClientRect();
    if (!lead || !parent) return;
    const dy = y - grabY - (parent.top + lead.offsetTop);
    const dx = lead.classList.contains('cell') ? x - lead.offsetWidth / 2 - (parent.left + lead.offsetLeft) : 0;
    for (const el of els) {
      el.classList.add('dragging'); // tabFlip leaves it alone.
      // Lifted off the list: a raised sheet under a deeper shadow, a little larger (one row only: the rows of a
      // dragged group must keep touching). The lift itself is a transition of scale and shadow; the position
      // (transform) follows the pointer at once. A row of a group (also a tab dragged into one) keeps the group's
      // tint and rail (GroupHead.svelte).
      Object.assign(el.style, {
        transform: `translate(${dx}px, ${dy}px)`,
        zIndex: '2',
        scale: els.length > 1 ? '' : '1.02',
        transition: `scale ${MOTION.standard}ms var(--ease-spring), box-shadow ${MOTION.standard}ms var(--ease-out)`,
        background: 'linear-gradient(var(--gt, #0000), var(--gt, #0000)) var(--surface-raised)',
        boxShadow: 'var(--rail, 0 0 #0000), var(--rim), var(--shadow-popover)',
      });
    }
    // The block of the group a dragged tab would join lights up (.drop, GroupHead.svelte).
    const into = kind === 'tab' && target?.group;
    for (const el of scroller.querySelectorAll<HTMLElement>('.row[data-g]')) el.classList.toggle('drop', !!into && el.dataset.g === String(into));
  }

  // WS-002: a space button of the switcher (components/spaces) under the pointer: the drop moves the tabs there.
  let space: HTMLElement | null = null;
  function overSpace(x: number, y: number): void {
    // Every element under the pointer: the lifted row itself may be on top there.
    const hit = kind === 'tab' || kind === 'group' ? document.elementsFromPoint(x, y).find((el) => el.closest('[data-space-id]')) : undefined;
    const el = hit?.closest<HTMLElement>('[data-space-id]:not([aria-current])') ?? null;
    if (el === space) return;
    space?.classList.remove('drop');
    space = el;
    space?.classList.add('drop');
  }

  function move(e: PointerEvent): void {
    if (e.pointerId !== down.pointerId) return;
    if (!(e.buttons & 1)) return end(e, true); // Released before this module loaded.
    if (!started) {
      if (Math.hypot(e.clientX - down.clientX, e.clientY - down.clientY) < 5) return;
      const el = scroller.querySelector<HTMLElement>(`[data-key="${key}"]`);
      if (!el) return end(e, true);
      started = true;
      dropPending = null;
      // A settle of the last drop that is still running gives way.
      for (const a of settling.splice(0)) a.finish();
      // From the row's wrapper (a group's tab is an inset pill inside it).
      grabY = down.clientY - (el.closest('.row') ?? el).getBoundingClientRect().top;
      try {
        scroller.setPointerCapture(e.pointerId);
      } catch {
        // A synthetic pointer (the in-app UI test) cannot be captured; the drag works without.
      }
      clearTimeout(previewTimer);
    }
    // Auto-scroll near the edges (not over a space button below the list).
    overSpace(e.clientX, e.clientY);
    const r = scroller.getBoundingClientRect();
    if (e.clientY < r.top + 24) scroller.scrollTop -= 8;
    else if (e.clientY > r.bottom - 24 && !space) scroller.scrollTop += 8;
    if (overPage(e)) return;
    const t = compute(e.clientX, e.clientY);
    if (t && JSON.stringify(t) !== JSON.stringify(target)) {
      target = t;
      host.setPreview(apply(t), true);
    }
    void tick().then(() => started && follow(e.clientX, e.clientY));
  }

  function end(e: PointerEvent, cancel: boolean): void {
    if (e.pointerId !== down.pointerId) return;
    scroller.removeEventListener('pointermove', move);
    scroller.removeEventListener('pointerup', up);
    scroller.removeEventListener('pointercancel', abort);
    busy = false;
    dropPending = null;
    if (!started) return;
    started = false;
    if (over) {
      over = false;
      at = [-1, 0]; // An answer still on its way asks nothing more after the drop.
      void send('split.dragEnd', { id, drop: !cancel && outside });
      if (outside) cancel = true; // Over the page: a split view or nothing, never a move.
    }
    for (const el of scroller.querySelectorAll('.drop')) el.classList.remove('drop');
    const toSpace = cancel ? undefined : space?.dataset.spaceId;
    space?.classList.remove('drop');
    space = null;
    // The drop settles: from where the pointer let go into the row's place in the list, on a spring, while the
    // lift (scale, shadow) eases away. The rows keep .dragging (tabFlip leaves them alone) until the list has its
    // final order; reduced motion: no travel.
    const lifted = [...scroller.querySelectorAll<HTMLElement>('.dragging')];
    const from = lifted.map((el) => el.getBoundingClientRect());
    const settle = (): void => {
      lifted.forEach((el, i) => {
        el.classList.remove('dragging');
        Object.assign(el.style, { transform: '', scale: '', boxShadow: '', background: '' });
        const to = el.getBoundingClientRect();
        const still = matchMedia('(prefers-reduced-motion: reduce)').matches;
        const move = el.animate(
          [{ transform: `translate(${from[i]!.left - to.left}px, ${from[i]!.top - to.top}px)` }, { transform: 'none' }],
          { duration: still ? 0 : MOTION.emphasis, easing: SPRING },
        );
        settling.push(move);
        move.onfinish = move.oncancel = () => Object.assign(el.style, { zIndex: '', transition: '' });
      });
    };
    if (cancel || !target || toSpace) {
      host.setPreview(null, false);
      if (toSpace) {
        const ids = ui.tabs.filter(moving).map((t) => t.id);
        document.dispatchEvent(new CustomEvent('veyra:space-drop', { detail: kind === 'group' ? { space: toSpace, group: id } : { space: toSpace, ids } }));
      }
      return void tick().then(settle);
    }
    host.setPreview(apply(target), false);
    void tick().then(settle);
    document.dispatchEvent(new Event('veyra:drop')); // lib/sounds.ts
    if (kind === 'tab' && many) {
      void send('tabs.moveMany', { ids: [...many], index: target.index, group: target.group, pinned: target.pinned });
    } else if (kind === 'tab') void send('tabs.move', { id, index: target.index, group: target.group, pinned: target.pinned });
    else void send('groups.move', { id, index: target.index });
    // The preview stays until the next snapshot replaces it (no flash of the old order), at most a second.
    previewTimer = window.setTimeout(() => host.setPreview(null, false), 1000);
  }

  const up = (e: PointerEvent) => end(e, false);
  const abort = (e: PointerEvent) => end(e, true);
  scroller.addEventListener('pointermove', move);
  scroller.addEventListener('pointerup', up);
  scroller.addEventListener('pointercancel', abort);
  dropPending = () => {
    scroller.removeEventListener('pointermove', move);
    scroller.removeEventListener('pointerup', up);
    scroller.removeEventListener('pointercancel', abort);
    busy = false;
    dropPending = null;
  };
}
