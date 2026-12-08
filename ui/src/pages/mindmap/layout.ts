// Mind map layout (WRK-004): a tidy, balanced tree around the central topic. Main branches go right or left (pinned
// by `side`, else the split that balances the two sides' heights best, keeping their order); every branch is a
// stack of its children's subtrees, centered on its parent. Pure: text sizes come from `measure` (a canvas in the
// page, a stub in tests), positions are node centers in map units with the root at (0, 0).
import type { MindMap, MNode } from './map';

export interface Box {
  w: number;
  h: number;
  lines: string[];
}
export interface Placed {
  id: string;
  x: number;
  y: number;
  w: number;
  h: number;
  lines: string[];
  depth: number;
  /** -1 left, 1 right, 0 the root. */
  dir: number;
  /** Index of the main branch it belongs to (-1 for the root): its color. */
  branch: number;
  parent: string;
  /** The tone that paints it ('' = the branch's color). */
  tone: string;
}
export interface Layout {
  nodes: Map<string, Placed>;
  /** Visible nodes, parents before children. */
  order: string[];
  bounds: { x: number; y: number; w: number; h: number };
}

/** Styles per depth (root, main branch, deeper): font, wrap width, padding, line height, gaps. */
export const STYLE = [
  { font: '600 20px Inter, system-ui, sans-serif', size: 20, max: 300, px: 22, py: 13, lh: 27, hgap: 60, vgap: 22 },
  { font: '500 15px Inter, system-ui, sans-serif', size: 15, max: 240, px: 14, py: 8, lh: 21, hgap: 44, vgap: 14 },
  { font: '400 14px Inter, system-ui, sans-serif', size: 14, max: 220, px: 10, py: 5, lh: 19, hgap: 36, vgap: 8 },
] as const;
export const styleOf = (depth: number) => STYLE[Math.min(depth, 2)]!;
export const PLACEHOLDER = 'Idea';

/** Greedy word wrap with `width(text)`; words longer than `max` are broken by characters. */
export function wrap(text: string, max: number, width: (s: string) => number): string[] {
  const out: string[] = [];
  for (const para of (text || PLACEHOLDER).split('\n')) {
    let line = '';
    for (const word of para.split(/(?<=\s)/)) {
      const tryLine = line + word;
      if (width(tryLine.trimEnd()) <= max || !line) {
        if (width(word.trimEnd()) > max && !line) {
          // A long word: as many characters as fit per line.
          let part = '';
          for (const ch of word) {
            if (width(part + ch) > max && part) {
              out.push(part);
              part = '';
            }
            part += ch;
          }
          line = part;
        } else line = tryLine;
      } else {
        out.push(line.trimEnd());
        line = word;
      }
    }
    out.push(line.trimEnd());
  }
  return out;
}

export function boxFor(text: string, depth: number, width: (s: string, font: string) => number): Box {
  const s = styleOf(depth);
  const lines = wrap(text, s.max, (t) => width(t, s.font));
  const w = Math.ceil(Math.max(...lines.map((l) => width(l, s.font)), width(PLACEHOLDER, s.font) * 0.6)) + s.px * 2;
  return { w, h: lines.length * s.lh + s.py * 2, lines };
}

/**
 * Which main branches go right: pinned ones where they are pinned, the rest split in order (first part right,
 * second part left) where the difference of the two sides' heights is smallest.
 */
export function splitSides(kids: readonly MNode[], heights: readonly number[]): boolean[] {
  let pinR = 0;
  let pinL = 0;
  const free: number[] = [];
  kids.forEach((k, i) => {
    if (k.side === 'r') pinR += heights[i]!;
    else if (k.side === 'l') pinL += heights[i]!;
    else free.push(i);
  });
  const total = free.reduce((s, i) => s + heights[i]!, 0);
  let best = 0;
  let bestDiff = Infinity;
  let prefix = 0;
  for (let k = 0; k <= free.length; k++) {
    const diff = Math.abs(pinR + prefix - (pinL + total - prefix));
    // Ties go right (a lone first branch sits on the right).
    if (diff < bestDiff - 0.5 || (Math.abs(diff - bestDiff) <= 0.5 && k === 1 && best === 0)) {
      bestDiff = diff;
      best = k;
    }
    if (k < free.length) prefix += heights[free[k]!]!;
  }
  const right = kids.map((k) => k.side === 'r');
  free.forEach((i, n) => (right[i] = n < best));
  return right;
}

export function layout(m: MindMap, measure: (n: MNode, depth: number) => Box): Layout {
  const boxes = new Map<string, Box>();
  const heights = new Map<string, number>();
  const kidsOf = (n: MNode) => (n.fold ? [] : n.kids.filter((k) => m.nodes[k]));
  const box = (n: MNode, depth: number) => {
    let b = boxes.get(n.id);
    if (!b) boxes.set(n.id, (b = measure(n, depth)));
    return b;
  };
  /** Height of a branch: the node itself or its children's stack, whichever is taller. */
  const height = (id: string, depth: number): number => {
    const n = m.nodes[id]!;
    const b = box(n, depth);
    const kids = kidsOf(n);
    const gap = styleOf(depth + 1).vgap;
    const stack = kids.reduce((s, k) => s + height(k, depth + 1), 0) + gap * Math.max(0, kids.length - 1);
    const h = Math.max(b.h, stack);
    heights.set(id, h);
    return h;
  };

  const nodes = new Map<string, Placed>();
  const order: string[] = [];
  const root = m.nodes[m.root]!;
  const rb = box(root, 0);
  nodes.set(root.id, { id: root.id, x: 0, y: 0, w: rb.w, h: rb.h, lines: rb.lines, depth: 0, dir: 0, branch: -1, parent: '', tone: root.color });
  order.push(root.id);

  const place = (ids: string[], parent: Placed, dir: number, depth: number, branchOf: (i: number) => number, tone: string) => {
    const gap = styleOf(depth).vgap;
    const total = ids.reduce((s, k) => s + heights.get(k)!, 0) + gap * Math.max(0, ids.length - 1);
    let y = parent.y - total / 2;
    ids.forEach((id, i) => {
      const n = m.nodes[id]!;
      const b = boxes.get(id)!;
      const h = heights.get(id)!;
      const hgap = styleOf(depth - 1).hgap;
      const p: Placed = {
        id,
        x: parent.x + dir * (parent.w / 2 + hgap + b.w / 2),
        y: y + h / 2,
        w: b.w,
        h: b.h,
        lines: b.lines,
        depth,
        dir,
        branch: branchOf(i),
        parent: parent.id,
        tone: n.color || tone,
      };
      nodes.set(id, p);
      order.push(id);
      place(kidsOf(n), p, dir, depth + 1, () => p.branch, p.tone);
      y += h + gap;
    });
  };

  const main = kidsOf(root);
  const mainH = main.map((k) => height(k, 1));
  const right = splitSides(
    main.map((k) => m.nodes[k]!),
    mainH,
  );
  const index = new Map(root.kids.map((k, i) => [k, i]));
  const rootPlaced = nodes.get(root.id)!;
  for (const dir of [1, -1]) {
    const ids = main.filter((_, i) => right[i] === (dir === 1));
    place(ids, rootPlaced, dir, 1, (i) => index.get(ids[i]!)!, root.color);
  }

  let x0 = Infinity;
  let y0 = Infinity;
  let x1 = -Infinity;
  let y1 = -Infinity;
  for (const p of nodes.values()) {
    x0 = Math.min(x0, p.x - p.w / 2);
    x1 = Math.max(x1, p.x + p.w / 2);
    y0 = Math.min(y0, p.y - p.h / 2);
    y1 = Math.max(y1, p.y + p.h / 2);
  }
  return { nodes, order, bounds: { x: x0, y: y0, w: x1 - x0, h: y1 - y0 } };
}

/** The connector from a parent to a child: a smooth S curve from the parent's side to the child's near side. */
export function edgePath(p: Placed, c: Placed): string {
  const sx = p.depth === 0 ? p.x + c.dir * (p.w / 2 - 10) : p.x + c.dir * (p.w / 2);
  const ex = c.x - c.dir * (c.w / 2);
  const sy = p.y;
  const ey = c.y;
  const mx = sx + (ex - sx) * 0.55;
  const f = (n: number) => Math.round(n * 10) / 10;
  return `M${f(sx)} ${f(sy)} C${f(mx)} ${f(sy)} ${f(sx + (ex - sx) * 0.45)} ${f(ey)} ${f(ex)} ${f(ey)}`;
}

/** Stroke width of a connector by the child's depth: thick main branches, thinner twigs. */
export const edgeWidth = (depth: number) => (depth <= 1 ? 3 : depth === 2 ? 2 : 1.5);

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
