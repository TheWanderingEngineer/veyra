// Mind map keyboard and node dragging (a lazy chunk, loaded when the page is idle: the page budget).
//
// Keys on the selected node: arrows move the selection along the tree, Tab adds a child, Enter a sibling, F2 (or
// typing) edits, Delete removes the branch, Space folds (in MindMap.svelte), Alt+Up / Alt+Down reorder, Shift+Tab
// selects the parent, N opens the note, F fits the map, + / - zoom, Escape clears the selection.
// Dragging a node: drop it on another node to make it a child (middle), or above / below it to make it a sibling
// before / after; drop a main branch on the other side of the center to move it there.
import { gesture } from '../kanban/gesture';
import * as M from './map';
import { neighbor, type Layout } from './layout';

export interface Host {
  readonly map: M.MindMap;
  readonly lay: Layout;
  readonly sel: string[];
  drop: { id: string; target: string; mode: 'in' | 'before' | 'after' } | null;
  readonly stage: HTMLElement | undefined;
  readonly k: number;
  commit(next: M.MindMap): void;
  select(id: string, add?: boolean): void;
  reveal(id: string): void;
  say(text: string): void;
  toWorld(x: number, y: number): { x: number; y: number };
  edit(id: string, isNew?: boolean, text?: string): void;
  addChild(id: string): void;
  addSibling(id: string): void;
  toggle(id: string): void;
  removeSel(): void;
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
      h.removeSel();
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
        h.commit(M.nudge(h.map, id, e.key === 'ArrowUp' ? -1 : 1));
        return true;
      }
      const next = neighbor(h.lay, id, e.key);
      // Into a folded branch: unfold it first.
      const n = h.map.nodes[id]!;
      if (!next && n.fold && n.kids.length && e.key === (h.lay.nodes.get(id)!.dir < 0 ? 'ArrowLeft' : 'ArrowRight')) h.toggle(id);
      if (next) {
        h.select(next, e.shiftKey);
        h.reveal(next);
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
      Object.assign(g.style, { left: `${r.left}px`, top: `${r.top}px`, width: `${r.width / h.k}px`, height: `${r.height / h.k}px`, translate: "0 0" });
      g.style.setProperty('--k', String(h.k));
      document.body.append(g);
      requestAnimationFrame(() => g?.classList.add('lifted'));
      h.drop = { id, target: '', mode: 'in' };
    },
    move(x, y) {
      if (!g) return;
      g.style.translate = `${x - ox - r.left}px ${y - oy - r.top}px`;
      const w = h.toWorld(x, y);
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
        if (target.mode === 'in') next = M.move(m, id, target.target, Infinity, target.side);
        else {
          const parent = up.get(target.target)!;
          const at = m.nodes[parent]!.kids.indexOf(target.target) + (target.mode === 'after' ? 1 : 0);
          next = M.move(m, id, parent, at, parent === m.root ? m.nodes[target.target]!.side || target.side : '');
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
    if (p.id === id || M.isInside(h.map, p.id, id)) return null;
    const f = (y - (p.y - p.h / 2)) / p.h;
    const mode = p.depth === 0 ? 'in' : f < 0.28 ? 'before' : f > 0.72 ? 'after' : 'in';
    const root = h.lay.nodes.get(h.map.root)!;
    return { target: p.id, mode, side: p.depth === 0 ? (x < root.x ? 'l' : 'r') : p.dir < 0 ? 'l' : 'r' };
  }
  return null;
}
