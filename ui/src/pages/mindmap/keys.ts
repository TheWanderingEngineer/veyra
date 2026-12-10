// Mind map keyboard, node dragging and resizing (a lazy chunk, loaded when the page is idle: the page budget).
//
// Keys on the selected node: Enter or F2 (or just typing) edits its text, Tab adds a child, Shift+Enter a topic
// beside it, arrows move the selection along the tree, Delete removes the branch, Space folds (in MindMap.svelte),
// Alt+Up / Alt+Down reorder (Alt+arrows move it in the free shape), Shift+Tab selects the parent, N opens the note,
// F fits the map, + / - zoom, Escape selects the central topic.
// Dragging a node moves its whole branch with the pointer: drop it on another node to make it a child (middle), or
// before / after it to make it a sibling; a main branch dropped on the other side of the center moves there. In the
// free shape the branch stays where it is dropped (pushed clear of the others), and dropping it on a node re-parents
// it. The handle on the selected node's side sets its width (its text rewraps).
import { gesture } from '../kanban/gesture';
import * as M from './map';
import * as T from './tree';
import { clearance, layout, MAX_W, MIN_W, type Box, type Layout, type Placed } from './layout';

type Mode = 'in' | 'before' | 'after';
export interface Host {
  readonly map: M.MindMap;
  /** The layout without any drag offset. */
  readonly lay: Layout;
  readonly sel: string[];
  drop: { id: string; target: string; mode: Mode } | null;
  drag: { ids: Set<string>; dx: number; dy: number } | null;
  sizing: { id: string; w: number; x?: number } | null;
  readonly stage: HTMLElement | undefined;
  readonly view: { x: number; y: number; k: number };
  readonly size: { w: number; h: number };
  measure(n: M.MNode, depth: number): Box;
  commit(next: M.MindMap): void;
  select(id: string, add?: boolean): void;
  say(text: string): void;
  panBy(dx: number, dy: number): void;
  edit(id: string, isNew?: boolean, text?: string, caret?: 'all' | 'end'): void;
  addChild(id: string): void;
  addSibling(id: string): void;
  toggle(id: string): void;
  zoom(f: number, cx?: number, cy?: number, animate?: boolean): void;
  fit(): void;
  note(id: string): void;
}

/** A key on the page while nothing is being edited. Returns true when handled. */
export function key(h: Host, e: KeyboardEvent): boolean {
  const id = h.sel[h.sel.length - 1] ?? null;
  const mod = e.ctrlKey || e.metaKey;
  if (mod) return false;
  switch (e.key) {
    case 'f':
    case 'F':
      h.fit();
      return true;
    case '+':
    case '=':
      h.zoom(1.25, undefined, undefined, true);
      return true;
    case '-':
    case '_':
      h.zoom(0.8, undefined, undefined, true);
      return true;
    case 'Escape':
      if (!h.sel.length) return false;
      h.select(h.map.root);
      return true;
  }
  if (!id) {
    if (e.key.startsWith('Arrow') || e.key === 'Enter' || e.key === 'F2') {
      h.select(h.map.root);
      return true;
    }
    return false;
  }
  switch (e.key) {
    case 'Tab':
      if (e.shiftKey) {
        const p = M.parents(h.map).get(id);
        if (p) h.select(p);
      } else h.addChild(id);
      return true;
    case 'Enter':
      if (e.shiftKey) h.addSibling(id);
      else h.edit(id, false, undefined, 'end');
      return true;
    case 'F2':
      h.edit(id, false, undefined, 'end');
      return true;
    case 'Delete':
    case 'Backspace':
      removeSel(h);
      return true;
    case 'n':
    case 'N':
      if (e.shiftKey) break;
      h.note(id);
      return true;
    case 'ArrowUp':
    case 'ArrowDown':
    case 'ArrowLeft':
    case 'ArrowRight': {
      if (e.altKey && h.map.layout === 'free') {
        // Alt+arrows in the free shape: move the branch (10 units; Shift: 1).
        const s = e.shiftKey ? 1 : 10;
        const d = { ArrowUp: [0, -s], ArrowDown: [0, s], ArrowLeft: [-s, 0], ArrowRight: [s, 0] }[e.key]!;
        h.commit(moveBranch(h, id, d[0]!, d[1]!));
        return true;
      }
      if (e.altKey && (e.key === 'ArrowUp' || e.key === 'ArrowDown')) {
        h.commit(T.nudge(h.map, id, e.key === 'ArrowUp' ? -1 : 1));
        return true;
      }
      const next = neighbor(h.lay, id, e.key);
      // Into a folded branch: unfold it first.
      const n = h.map.nodes[id]!;
      if (!next && n.fold && n.kids.length) h.toggle(id);
      if (next) {
        h.select(next, e.shiftKey);
        reveal(h, next);
        const t = h.map.nodes[next]!.text;
        h.say(t || 'Empty topic');
      }
      return true;
    }
  }
  // Typing a letter starts editing with it (replacing the text).
  if (e.key.length === 1 && e.key !== ' ' && !e.altKey) {
    h.edit(id, false, e.key);
    return true;
  }
  return false;
}

/** Pans just enough to show a node (after keyboard moves and new nodes). */
export function reveal(h: Host, id: string): void {
  const p = h.lay.nodes.get(id);
  if (!p) return;
  const { view: v, size } = h;
  const m = 60;
  const sx = size.w / 2 + v.x + p.x * v.k;
  const sy = size.h / 2 + v.y + p.y * v.k;
  const hw = (p.w * v.k) / 2 + m;
  const hh = (p.h * v.k) / 2 + m;
  let dx = 0;
  let dy = 0;
  if (sx - hw < 0) dx = hw - sx;
  else if (sx + hw > size.w) dx = size.w - sx - hw;
  if (sy - hh < 0) dy = hh - sy;
  else if (sy + hh > size.h) dy = size.h - sy - hh;
  if (dx || dy) h.panBy(dx, dy);
}

/** A point of the window in map units. */
export function toWorld(h: Host, clientX: number, clientY: number): { x: number; y: number } {
  const r = h.stage!.getBoundingClientRect();
  const { view: v, size } = h;
  return { x: (clientX - r.left - size.w / 2 - v.x) / v.k, y: (clientY - r.top - size.h / 2 - v.y) / v.k };
}

/** The wheel or a pinch (ctrlKey) zooms around the pointer; a sideways trackpad swipe pans. */
export function wheel(h: Host, e: WheelEvent): void {
  if (!e.ctrlKey && Math.abs(e.deltaX) > Math.abs(e.deltaY)) return h.panBy(-e.deltaX, -e.deltaY);
  const r = h.stage!.getBoundingClientRect();
  const unit = e.deltaMode === 1 ? 33 : 1;
  h.zoom(Math.exp(-e.deltaY * unit * (e.ctrlKey ? 0.01 : 0.0015)), e.clientX - r.left, e.clientY - r.top);
}

/** Deletes the selected topics with their branches (never the central one); the selection moves to a neighbor. */
export function removeSel(h: Host): void {
  const m = h.map;
  const ids = h.sel.filter((id) => id !== m.root);
  if (!ids.length) return;
  const up = M.parents(m);
  const first = ids[0]!;
  const sibs = m.nodes[up.get(first)!]!.kids;
  const i = sibs.indexOf(first);
  h.commit(T.remove(m, ids));
  const next = [sibs[i + 1], sibs[i - 1], up.get(first)].find((x) => x && h.map.nodes[x]) ?? m.root;
  h.select(next);
  h.say(ids.length > 1 ? `${ids.length} deleted` : 'Deleted');
}

/** Pans the map while the pointer (down on the background, or anywhere with Space held) moves. */
export function pan(h: Host, e: PointerEvent): void {
  let last = { x: e.clientX, y: e.clientY };
  gesture(
    e,
    {
      start: () => h.stage?.classList.add('panning'),
      move(x, y) {
        if (x === last.x && y === last.y) return;
        h.panBy(x - last.x, y - last.y);
        last = { x, y };
      },
      end: () => h.stage?.classList.remove('panning'),
    },
    3,
  );
}

/** The visible topics of a branch (its node and everything shown under it). */
const shown = (h: Host, id: string) => new Set([...T.branch(h.map, id)].filter((k) => h.lay.nodes.has(k)));

/** The map with a branch moved by (dx, dy) in the free shape (every topic of it, shown or folded, that has a place). */
function moveBranch(h: Host, id: string, dx: number, dy: number, m = h.map): M.MindMap {
  const places = new Map<string, { x: number; y: number }>();
  for (const k of T.branch(m, id)) {
    const p = h.lay.nodes.get(k);
    const n = m.nodes[k]!;
    if (p) places.set(k, { x: p.x + dx, y: p.y + dy });
    else if (typeof n.x === 'number' && typeof n.y === 'number') places.set(k, { x: n.x + dx, y: n.y + dy });
  }
  return T.place(m, places);
}

/** Drags node `id` (pointerdown `e`): its branch follows the pointer, the node under it shows where it will go. */
export function dragNode(h: Host, e: PointerEvent, id: string): void {
  if (id === h.map.root && h.map.layout !== 'free') return;
  const start = toWorld(h, e.clientX, e.clientY);
  const free = h.map.layout === 'free';
  let target: { target: string; mode: Mode; side: M.MNode['side'] } | null = null;
  let side: M.MNode['side'] = '';
  let ids = new Set<string>();
  let dx = 0;
  let dy = 0;
  gesture(e, {
    start() {
      ids = shown(h, id);
      h.drag = { ids, dx: 0, dy: 0 };
      h.drop = { id, target: '', mode: 'in' };
    },
    move(x, y) {
      const w = toWorld(h, x, y);
      dx = w.x - start.x;
      dy = w.y - start.y;
      h.drag = { ids, dx, dy };
      target = id === h.map.root ? null : hit(h, ids, w.x, w.y, free);
      const root = h.lay.nodes.get(h.map.root)!;
      side = w.x < root.x ? 'l' : 'r';
      h.drop = target ? { id, target: target.target, mode: target.mode } : { id, target: '', mode: 'in' };
    },
    end(cancelled) {
      h.drop = null;
      const m = h.map;
      let next = m;
      if (!cancelled && free) {
        if (target?.mode === 'in') next = T.move(m, id, target.target);
        next = moveBranch(h, id, dx, dy, next);
        // Pushed clear of the other topics.
        const l = layout(next, h.measure);
        const c = clearance(l, new Set([...ids].filter((k) => l.nodes.has(k))));
        if (c.dx || c.dy) next = T.place(next, new Map([...ids].flatMap((k) => (l.nodes.has(k) ? [[k, { x: l.nodes.get(k)!.x + c.dx, y: l.nodes.get(k)!.y + c.dy }] as const] : []))));
      } else if (!cancelled && target) {
        const up = M.parents(m);
        if (target.mode === 'in') next = T.move(m, id, target.target, Infinity, target.side);
        else {
          const parent = up.get(target.target)!;
          const at = m.nodes[parent]!.kids.indexOf(target.target) + (target.mode === 'after' ? 1 : 0);
          next = T.move(m, id, parent, at, parent === m.root ? m.nodes[target.target]!.side || target.side : '');
        }
      } else if (!cancelled && M.parents(m).get(id) === m.root && (m.layout ?? 'map') === 'map' && (h.lay.nodes.get(id)!.dir < 0 ? 'l' : 'r') !== side) {
        // A main branch dropped on the other side of the center.
        next = M.setNode(m, id, { side });
      }
      // The branch springs from where it was dropped to its place (the drag offset ends with the new map).
      if (next !== m) {
        h.commit(next);
        h.say(target?.mode === 'in' ? 'Moved into ' + (m.nodes[target.target]!.text || 'topic') : 'Moved');
      }
      h.drag = null;
      h.select(id);
    },
  });
}

/**
 * The node under a world point (not in the dragged branch) and where on it: the leading / trailing quarter (top /
 * bottom when siblings stack vertically, left / right in the down and up shapes) or the middle. Near a node (in the
 * gap beside it), before / after it. In the free shape only "into" a node counts.
 */
function hit(h: Host, skip: ReadonlySet<string>, x: number, y: number, free: boolean): { target: string; mode: Mode; side: M.MNode['side'] } | null {
  const root = h.lay.nodes.get(h.map.root)!;
  let best: { p: Placed; d: number } | null = null;
  for (const p of h.lay.nodes.values()) {
    if (skip.has(p.id)) continue;
    const ox = Math.abs(x - p.x) - p.w / 2;
    const oy = Math.abs(y - p.y) - p.h / 2;
    const d = Math.max(ox, oy);
    const reach = free || p.depth === 0 ? 6 : 14;
    if (d <= reach && (!best || d < best.d)) best = { p, d };
  }
  if (!best) return null;
  const p = best.p;
  const across = p.axis === 'v' && p.depth > 0;
  const f = across ? (x - (p.x - p.w / 2)) / p.w : (y - (p.y - p.h / 2)) / p.h;
  const mode: Mode = free || p.depth === 0 ? 'in' : f < 0.28 ? 'before' : f > 0.72 ? 'after' : 'in';
  return { target: p.id, mode, side: p.depth === 0 ? (x < root.x ? 'l' : 'r') : p.dir < 0 ? 'l' : 'r' };
}

/** Drags the resize handle of node `id`: its width follows the pointer (its text rewraps), saved on release. */
export function resizeNode(h: Host, e: PointerEvent, id: string): void {
  const p = h.lay.nodes.get(id);
  if (!p) return;
  const free = h.map.layout === 'free';
  // Which way the handle grows the node, and how fast: centered nodes grow on both sides (twice the pointer).
  const sign = p.dir < 0 && p.axis === 'h' ? -1 : 1;
  const both = !free && (p.depth === 0 || p.axis === 'v');
  const startX = toWorld(h, e.clientX, e.clientY).x;
  const w0 = p.w;
  let w = w0;
  gesture(
    e,
    {
      start() {
        h.stage?.classList.add('sizing');
      },
      move(x) {
        const dx = (toWorld(h, x, 0).x - startX) * sign;
        w = Math.round(Math.min(MAX_W, Math.max(MIN_W, w0 + dx * (both ? 2 : 1))));
        // Free shape: the far edge from the handle stays put.
        h.sizing = free ? { id, w, x: p.x + (sign * (w - w0)) / 2 } : { id, w };
      },
      end(cancelled) {
        h.stage?.classList.remove('sizing');
        const s = free ? p.x + (sign * (w - w0)) / 2 : undefined;
        h.sizing = null;
        if (cancelled || Math.abs(w - w0) < 1) return;
        h.commit(M.setNode(h.map, id, s === undefined ? { w } : { w, x: Math.round(s * 10) / 10, y: p.y }));
        h.say(`Width ${w}`);
      },
    },
    1,
  );
}

/**
 * Arrow keys: along the tree where the key follows a connector's axis (towards the parent, or to the child nearest
 * in line), else the nearest visible node that way (same depth first).
 */
export function neighbor(l: Layout, id: string, key: 'ArrowUp' | 'ArrowDown' | 'ArrowLeft' | 'ArrowRight'): string | null {
  const p = l.nodes.get(id);
  if (!p) return null;
  const [vx, vy] = { ArrowLeft: [-1, 0], ArrowRight: [1, 0], ArrowUp: [0, -1], ArrowDown: [0, 1] }[key] as [number, number];
  const along = (q: Placed) => (q.x - p.x) * vx + (q.y - p.y) * vy;
  const across = (q: Placed) => Math.abs((q.x - p.x) * vy) + Math.abs((q.y - p.y) * vx);
  /** Does the key run along the connector into `c` (side to side for 'h', up and down for 'v')? */
  const onAxis = (c: Placed) => (c.axis === 'h' ? vx !== 0 : vy !== 0);
  const par = p.parent ? l.nodes.get(p.parent) : undefined;
  if (par && onAxis(p) && along(par) > 0) return par.id;
  const kids = [...l.nodes.values()].filter((c) => c.parent === id && onAxis(c) && along(c) > 0);
  if (kids.length) return kids.sort((a, b) => across(a) - across(b))[0]!.id;
  let best: Placed | null = null;
  let score = Infinity;
  for (const c of l.nodes.values()) {
    if (c.id === id || along(c) <= 0.5) continue;
    const s = along(c) + across(c) * 2 + (c.depth === p.depth ? 0 : 400);
    if (s < score) {
      score = s;
      best = c;
    }
  }
  return best?.id ?? null;
}
