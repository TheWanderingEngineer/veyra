// Mind map keyboard and node dragging (a lazy chunk, loaded when the page is idle: the page budget).
//
// Keys on the selected node: arrows move the selection along the tree, Tab adds a child, Enter a sibling, F2 (or
// typing) edits, Delete removes the branch, Space folds (in MindMap.svelte), Alt+Up / Alt+Down reorder, Shift+Tab
// selects the parent, N opens the note, F fits the map, + / - zoom, Escape clears the selection.
// Dragging a node: drop it on another node to make it a child (middle), or above / below it to make it a sibling
// before / after; drop a main branch on the other side of the center to move it there.
import { gesture } from '../kanban/gesture';
import * as M from './map';
import * as T from './tree';
import type { Layout, Placed } from './layout';

export interface Host {
  readonly map: M.MindMap;
  readonly lay: Layout;
  readonly sel: string[];
  drop: { id: string; target: string; mode: 'in' | 'before' | 'after' } | null;
  readonly stage: HTMLElement | undefined;
  readonly view: { x: number; y: number; k: number };
  readonly size: { w: number; h: number };
  commit(next: M.MindMap): void;
  select(id: string, add?: boolean): void;
  say(text: string): void;
  panBy(dx: number, dy: number): void;
  edit(id: string, isNew?: boolean, text?: string): void;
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
    if (e.key.startsWith('Arrow')) {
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
      h.addSibling(id);
      return true;
    case 'F2':
      h.edit(id);
      return true;
    case 'Delete':
    case 'Backspace':
      removeSel(h);
      return true;
    case 'n':
    case 'N':
      h.note(id);
      return true;
    case 'ArrowUp':
    case 'ArrowDown':
    case 'ArrowLeft':
    case 'ArrowRight': {
      if (e.altKey && (e.key === 'ArrowUp' || e.key === 'ArrowDown')) {
        h.commit(T.nudge(h.map, id, e.key === 'ArrowUp' ? -1 : 1));
        return true;
      }
      const next = neighbor(h.lay, id, e.key);
      // Into a folded branch: unfold it first.
      const n = h.map.nodes[id]!;
      if (!next && n.fold && n.kids.length && e.key === (h.lay.nodes.get(id)!.dir < 0 ? 'ArrowLeft' : 'ArrowRight')) h.toggle(id);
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

/** Drags node `id` (pointerdown `e`): a ghost follows, the node under the pointer shows where it will go. */
export function dragNode(h: Host, e: PointerEvent, id: string): void {
  const el = h.stage?.querySelector<HTMLElement>(`.node[data-id="${id}"]`);
  if (!el) return;
  let g: HTMLElement | null = null;
  const r = el.getBoundingClientRect();
  const ox = e.clientX - r.left;
  const oy = e.clientY - r.top;
  let target: { target: string; mode: 'in' | 'before' | 'after'; side: M.MNode['side'] } | null = null;
  let side: M.MNode['side'] = '';
  gesture(e, {
    start() {
      g = el.cloneNode(true) as HTMLElement;
      g.removeAttribute('data-id');
      g.classList.add('mm-ghost');
      g.classList.remove('sel');
      Object.assign(g.style, { left: `${r.left}px`, top: `${r.top}px`, width: `${r.width / h.view.k}px`, height: `${r.height / h.view.k}px`, translate: "0 0" });
      g.style.setProperty('--k', String(h.view.k));
      document.body.append(g);
      requestAnimationFrame(() => g?.classList.add('lifted'));
      h.drop = { id, target: '', mode: 'in' };
    },
    move(x, y) {
      if (!g) return;
      g.style.translate = `${x - ox - r.left}px ${y - oy - r.top}px`;
      const w = toWorld(h, x, y);
      target = hit(h, id, w.x, w.y);
      const root = h.lay.nodes.get(h.map.root)!;
      side = w.x < root.x ? 'l' : 'r';
      h.drop = target ? { id, target: target.target, mode: target.mode } : { id, target: '', mode: 'in' };
    },
    end(cancelled) {
      g?.remove();
      h.drop = null;
      if (cancelled) return;
      const m = h.map;
      const up = M.parents(m);
      let next = m;
      if (target) {
        if (target.mode === 'in') next = T.move(m, id, target.target, Infinity, target.side);
        else {
          const parent = up.get(target.target)!;
          const at = m.nodes[parent]!.kids.indexOf(target.target) + (target.mode === 'after' ? 1 : 0);
          next = T.move(m, id, parent, at, parent === m.root ? m.nodes[target.target]!.side || target.side : '');
        }
      } else if (up.get(id) === m.root && (h.lay.nodes.get(id)!.dir < 0 ? 'l' : 'r') !== side) {
        // A main branch dropped on the other side of the center.
        next = M.setNode(m, id, { side });
      }
      if (next !== m) {
        h.commit(next);
        h.say('Moved');
      }
      h.select(id);
    },
  });
}

/** The node under a world point (not the dragged branch) and where on it: the top / bottom quarter or the middle. */
function hit(h: Host, id: string, x: number, y: number): { target: string; mode: 'in' | 'before' | 'after'; side: M.MNode['side'] } | null {
  const pad = 6;
  for (const p of h.lay.nodes.values()) {
    if (x < p.x - p.w / 2 - pad || x > p.x + p.w / 2 + pad || y < p.y - p.h / 2 - pad || y > p.y + p.h / 2 + pad) continue;
    if (p.id === id || T.isInside(h.map, p.id, id)) return null;
    const f = (y - (p.y - p.h / 2)) / p.h;
    const mode = p.depth === 0 ? 'in' : f < 0.28 ? 'before' : f > 0.72 ? 'after' : 'in';
    const root = h.lay.nodes.get(h.map.root)!;
    return { target: p.id, mode, side: p.depth === 0 ? (x < root.x ? 'l' : 'r') : p.dir < 0 ? 'l' : 'r' };
  }
  return null;
}

/** Arrow keys: the visible node in that direction (left/right follow the tree on each side, up/down the column). */
export function neighbor(l: Layout, id: string, key: 'ArrowUp' | 'ArrowDown' | 'ArrowLeft' | 'ArrowRight'): string | null {
  const p = l.nodes.get(id);
  if (!p) return null;
  const dx = key === 'ArrowLeft' ? -1 : key === 'ArrowRight' ? 1 : 0;
  if (dx) {
    // Towards the root: the parent. Away from it: the child nearest in height.
    if (p.dir !== 0 && dx === -p.dir) return p.parent;
    const kids = [...l.nodes.values()].filter((c) => c.parent === id && (p.dir !== 0 || c.dir === dx));
    kids.sort((a, b) => Math.abs(a.y - p.y) - Math.abs(b.y - p.y));
    return kids[0]?.id ?? null;
  }
  const dy = key === 'ArrowUp' ? -1 : 1;
  // Up / down: the nearest node above or below on the same side and depth, else any nearest above/below.
  let best: Placed | null = null;
  let score = Infinity;
  for (const c of l.nodes.values()) {
    if (c.id === id || Math.sign(c.y - p.y) !== dy || c.dir !== p.dir) continue;
    const s = Math.abs(c.y - p.y) + Math.abs(c.x - p.x) * 2 + (c.depth === p.depth ? 0 : 400);
    if (s < score) {
      score = s;
      best = c;
    }
  }
  return best?.id ?? null;
}
