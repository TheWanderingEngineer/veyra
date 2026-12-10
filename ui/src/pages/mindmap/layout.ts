// Mind map layout (WRK-004): where every visible topic goes and how the connectors run, for each tree shape:
//   map       balanced left / right around the central topic (main branches pinned by `side`, else the split that
//             balances the two sides' heights best, keeping their order);
//   right     a tree growing to the right (logic chart);
//   down / up an org chart growing down (or up);
//   timeline  main branches along a horizontal spine, alternating above and below, each growing away from it;
//   free      the topics where the user put them (`x` / `y`); a topic without a place sits where the balanced map
//             would put it relative to its parent.
// The automatic shapes stack each branch's subtree in its own band, so no two topics ever overlap and every connector
// runs in the free gap between a parent and its children (never across a topic). Free connectors pick the cleanest
// route that misses the other topics (a curve, an elbow, or a detour around them).
//
// Every connector is the same shape of path (a move and SEGS cubic curves), so a connector morphs smoothly between
// shapes and styles (CSS transitions of `d` need equal path structures). Pure: text sizes come from `measure` (a
// canvas in the page, a stub in tests); positions are node centers in map units, the central topic at (0, 0) in the
// automatic shapes.
import { PLACEHOLDER, type MindMap, type MNode } from './map';
export { PLACEHOLDER };

export type Kind = 'map' | 'right' | 'down' | 'up' | 'timeline' | 'free';
export const KINDS: readonly Kind[] = ['map', 'right', 'down', 'up', 'timeline', 'free'];
export type EdgeStyle = 'curve' | 'elbow' | 'straight';
export const EDGES: readonly EdgeStyle[] = ['curve', 'elbow', 'straight'];
export type NodeStyle = 'rounded' | 'pill' | 'line';
export const NODE_STYLES: readonly NodeStyle[] = ['rounded', 'pill', 'line'];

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
  /** Which way it grows from its parent: -1 left / up, 1 right / down, 0 the root. */
  dir: number;
  /** The axis of its connector from the parent: 'h' side to side, 'v' bottom / top. */
  axis: 'h' | 'v';
  /** Index of the main branch it belongs to (-1 for the root): its color. */
  branch: number;
  parent: string;
  /** The tone that paints it ('' = the branch's color). */
  tone: string;
  /** Its text size factor (1 = the depth's default). */
  fs: number;
  /** The connector from its parent (an SVG path; '' for the root). */
  edge: string;
}
export interface Layout {
  nodes: Map<string, Placed>;
  /** Visible nodes, parents before children. */
  order: string[];
  bounds: { x: number; y: number; w: number; h: number };
  kind: Kind;
}

/** Styles per depth (root, main branch, deeper): font weight and size, wrap width, padding, line height, gaps. */
export const STYLE = [
  { weight: 600, size: 20, max: 300, px: 22, py: 13, lh: 27, hgap: 64, vgap: 22, lev: 52, sib: 28 },
  { weight: 500, size: 15, max: 240, px: 14, py: 8, lh: 21, hgap: 48, vgap: 14, lev: 44, sib: 20 },
  { weight: 400, size: 14, max: 220, px: 11, py: 6, lh: 19, hgap: 40, vgap: 10, lev: 36, sib: 14 },
] as const;
export const styleOf = (depth: number) => STYLE[Math.min(depth, 2)]!;

/** Width limits of a topic (map units) for the resize handle. */
export const MIN_W = 56;
export const MAX_W = 640;
/** Text size factors offered per topic. */
export const SIZES = [0.85, 1, 1.25, 1.6] as const;

/** The font, sizes and padding of a topic at `depth` with text size factor `fs`. */
export function metrics(depth: number, fs = 1) {
  const s = styleOf(depth);
  const size = Math.round(s.size * fs * 10) / 10;
  return { font: `${s.weight} ${size}px Inter, system-ui, sans-serif`, weight: s.weight, size, lh: Math.round(s.lh * fs), px: s.px, py: s.py, max: Math.round(s.max * Math.max(1, fs)) };
}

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

/**
 * The size of a topic: its text wrapped at the depth's width (or inside the width the user gave it, `w`), plus
 * padding. Two units of slack keep the drawn text inside the box whatever the font rasterizer rounds.
 */
export function boxFor(n: Pick<MNode, 'text'> & { w?: number; fs?: number }, depth: number, width: (s: string, font: string) => number): Box {
  const s = metrics(depth, n.fs || 1);
  const fixed = n.w ? Math.min(MAX_W, Math.max(MIN_W, n.w)) : 0;
  const inner = fixed ? fixed - s.px * 2 - 2 : s.max;
  const lines = wrap(n.text, inner, (t) => width(t, s.font));
  const text = Math.max(...lines.map((l) => width(l, s.font)), width(PLACEHOLDER, s.font) * 0.6);
  return { w: fixed || Math.ceil(text) + 2 + s.px * 2, h: lines.length * s.lh + s.py * 2, lines };
}

/**
 * Which main branches go right: pinned ones where they are pinned, the rest split in order (first part right,
 * second part left) where the difference of the two sides' heights is smallest.
 */
export function splitSides(kids: readonly Pick<MNode, 'side'>[], heights: readonly number[]): boolean[] {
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

export function layout(m: MindMap, measure: (n: MNode, depth: number) => Box, kind: Kind = m.layout ?? 'map', edge: EdgeStyle = m.edge ?? 'curve', style: NodeStyle = m.style ?? 'rounded'): Layout {
  const boxes = new Map<string, Box>();
  const span = new Map<string, number>();
  const kidsOf = (n: MNode) => (n.fold ? [] : n.kids.filter((k) => m.nodes[k]));
  const box = (id: string, depth: number) => {
    let b = boxes.get(id);
    if (!b) boxes.set(id, (b = measure(m.nodes[id]!, depth)));
    return b;
  };
  /** A branch's extent across its stacking axis (height when it grows sideways, width when it grows down). */
  const extent = (id: string, depth: number, axis: 'h' | 'v'): number => {
    const n = m.nodes[id]!;
    const b = box(id, depth);
    const kids = kidsOf(n);
    const gap = axis === 'h' ? styleOf(depth + 1).vgap : styleOf(depth + 1).sib;
    const stack = kids.reduce((s, k) => s + extent(k, depth + 1, axis), 0) + gap * Math.max(0, kids.length - 1);
    const e = Math.max(axis === 'h' ? b.h : b.w, stack);
    span.set(id, e);
    return e;
  };

  const nodes = new Map<string, Placed>();
  const order: string[] = [];
  const add = (id: string, x: number, y: number, depth: number, dir: number, axis: 'h' | 'v', branch: number, parent: string, tone: string): Placed => {
    const n = m.nodes[id]!;
    const b = boxes.get(id)!;
    const p: Placed = { id, x, y, w: b.w, h: b.h, lines: b.lines, depth, dir, axis, branch, parent, tone: n.color || tone, fs: n.fs || 1, edge: '' };
    nodes.set(id, p);
    order.push(id);
    return p;
  };
  /** Stacks `ids` (children of `p`) along the cross axis, centered on `p`, and their branches recursively. */
  const place = (ids: string[], p: Placed, dir: number, axis: 'h' | 'v', depth: number, branchOf: (i: number) => number) => {
    const gap = axis === 'h' ? styleOf(depth).vgap : styleOf(depth).sib;
    const total = ids.reduce((s, k) => s + span.get(k)!, 0) + gap * Math.max(0, ids.length - 1);
    let c = (axis === 'h' ? p.y : p.x) - total / 2;
    ids.forEach((id, i) => {
      const b = boxes.get(id)!;
      const e = span.get(id)!;
      const lev = axis === 'h' ? styleOf(depth - 1).hgap : styleOf(depth - 1).lev;
      const q =
        axis === 'h'
          ? add(id, p.x + dir * (p.w / 2 + lev + b.w / 2), c + e / 2, depth, dir, axis, branchOf(i), p.id, p.tone)
          : add(id, c + e / 2, p.y + dir * (p.h / 2 + lev + b.h / 2), depth, dir, axis, branchOf(i), p.id, p.tone);
      place(kidsOf(m.nodes[id]!), q, dir, axis, depth + 1, () => q.branch);
      c += e + gap;
    });
  };

  const root = m.nodes[m.root]!;
  box(root.id, 0);
  const rootPlaced = add(root.id, 0, 0, 0, 0, 'h', -1, '', '');
  rootPlaced.tone = root.color;
  const main = kidsOf(root);
  const index = new Map(root.kids.map((k, i) => [k, i]));
  const auto = kind === 'free' ? 'map' : kind;

  if (auto === 'map' || auto === 'right') {
    const heights = main.map((k) => extent(k, 1, 'h'));
    const right = auto === 'right' ? main.map(() => true) : splitSides(main.map((k) => m.nodes[k]!), heights);
    for (const dir of [1, -1]) {
      const ids = main.filter((_, i) => right[i] === (dir === 1));
      place(ids, rootPlaced, dir, 'h', 1, (i) => index.get(ids[i]!)!);
    }
  } else if (auto === 'down' || auto === 'up') {
    main.forEach((k) => extent(k, 1, 'v'));
    place(main, rootPlaced, auto === 'down' ? 1 : -1, 'v', 1, (i) => index.get(main[i]!)!);
  } else {
    // Timeline: along the spine (y = 0) to the right of the central topic, below and above in turn. Each side packs
    // its branches tightly; the order along the spine stays the branches' order.
    const cursor = { [1]: rootPlaced.w / 2 + 56, [-1]: rootPlaced.w / 2 + 56 } as Record<number, number>;
    let prev = -Infinity;
    main.forEach((k, i) => {
      const dir = i % 2 ? -1 : 1;
      const e = extent(k, 1, 'v');
      const b = boxes.get(k)!;
      const cx = Math.max(cursor[dir]! + e / 2, prev + Math.max(64, b.w / 2 + 24));
      const q = add(k, cx, dir * (34 + b.h / 2), 1, dir, 'v', index.get(k)!, root.id, root.color);
      place(kidsOf(m.nodes[k]!), q, dir, 'v', 2, () => q.branch);
      cursor[dir] = cx + e / 2 + styleOf(1).sib;
      prev = cx;
    });
  }

  if (kind === 'free') {
    // Stored places win; a topic without one keeps its offset from its parent in the balanced map.
    const autoPos = new Map([...nodes.values()].map((p) => [p.id, { x: p.x, y: p.y }]));
    for (const id of order) {
      const p = nodes.get(id)!;
      const n = m.nodes[id]!;
      if (typeof n.x === 'number' && typeof n.y === 'number') {
        p.x = n.x;
        p.y = n.y;
      } else if (p.parent) {
        const par = nodes.get(p.parent)!;
        const a = autoPos.get(id)!;
        const ap = autoPos.get(p.parent)!;
        p.x = par.x + (a.x - ap.x);
        p.y = par.y + (a.y - ap.y);
      }
    }
    for (const p of nodes.values()) if (p.parent) p.dir = p.x >= nodes.get(p.parent)!.x ? 1 : -1;
  }

  const lay: Layout = { nodes, order, bounds: { x: 0, y: 0, w: 0, h: 0 }, kind };
  connect(lay, edge, style);
  return lay;
}

/** Recomputes the bounds and every connector of `lay` (after positions changed). */
export function connect(lay: Layout, edge: EdgeStyle, style: NodeStyle): void {
  let x0 = Infinity;
  let y0 = Infinity;
  let x1 = -Infinity;
  let y1 = -Infinity;
  for (const p of lay.nodes.values()) {
    x0 = Math.min(x0, p.x - p.w / 2);
    x1 = Math.max(x1, p.x + p.w / 2);
    y0 = Math.min(y0, p.y - p.h / 2);
    y1 = Math.max(y1, p.y + p.h / 2);
  }
  lay.bounds = { x: x0, y: y0, w: x1 - x0, h: y1 - y0 };
  const grid = lay.kind === 'free' ? new Grid(lay.nodes.values()) : null;
  // Timeline: each main branch's spine piece starts where the previous one left the spine.
  let spineX = 0;
  for (const id of lay.order) {
    const c = lay.nodes.get(id)!;
    if (!c.parent) {
      spineX = c.x + c.w / 2;
      continue;
    }
    const p = lay.nodes.get(c.parent)!;
    let segs: Seg[];
    if (lay.kind === 'timeline' && c.depth === 1) {
      segs = elbow([{ x: spineX, y: p.y }, { x: c.x, y: p.y }, { x: c.x, y: c.y - c.dir * (c.h / 2) }], 12);
      spineX = c.x;
    } else if (grid) segs = route(p, c, grid, edge, style);
    else segs = shape(anchors(p, c, c.axis, style), c.axis, edge);
    c.edge = toPath(segs);
  }
}

/** Moves the topics `ids` by (dx, dy) in a copy of `lay` and redraws only the connectors that touch them. */
export function shifted(lay: Layout, ids: ReadonlySet<string>, dx: number, dy: number, edge: EdgeStyle, style: NodeStyle): Layout {
  const nodes = new Map(lay.nodes);
  for (const id of ids) {
    const p = nodes.get(id);
    if (p) nodes.set(id, { ...p, x: p.x + dx, y: p.y + dy });
  }
  const out: Layout = { ...lay, nodes };
  // Only the moved connectors: plain shapes (routing around obstacles waits for the drop).
  for (const id of lay.order) {
    const c = nodes.get(id)!;
    if (!c.parent || (!ids.has(id) && !ids.has(c.parent))) continue;
    const p = nodes.get(c.parent)!;
    const axis = lay.kind === 'free' ? freeAxis(p, c) : c.axis;
    nodes.set(id, { ...c, edge: toPath(shape(anchors(p, c, axis, style), axis, edge)) });
  }
  return out;
}

// ------------------------------------------------------------------ connectors

interface Pt {
  x: number;
  y: number;
}
/** A cubic Bézier: x0 y0 x1 y1 x2 y2 x3 y3. */
type Seg = number[];
/** Every connector has this many cubic segments (equal structures morph smoothly). */
export const SEGS = 9;

/** Where the connector from `p` to `c` leaves and arrives. `line` topics are joined at their underline. */
function anchors(p: Placed, c: Placed, axis: 'h' | 'v', style: NodeStyle): [Pt, Pt] {
  if (axis === 'v') {
    const d = c.y >= p.y ? 1 : -1;
    return [
      { x: p.x, y: p.y + d * (p.h / 2) },
      { x: c.x, y: c.y - d * (c.h / 2) },
    ];
  }
  const d = c.x >= p.x ? 1 : -1;
  const under = (q: Placed) => style === 'line' && q.depth > 0;
  return [
    { x: p.x + d * (p.w / 2 - (p.depth === 0 ? 10 : 0)), y: under(p) ? p.y + p.h / 2 : p.y },
    { x: c.x - d * (c.w / 2), y: under(c) ? c.y + c.h / 2 : c.y },
  ];
}

/** The connector between two anchors in a style. */
function shape([s, e]: [Pt, Pt], axis: 'h' | 'v', edge: EdgeStyle): Seg[] {
  if (edge === 'straight') return [line(s, e)];
  if (axis === 'h') {
    if (edge === 'elbow') {
      const mx = (s.x + e.x) / 2;
      return elbow([s, { x: mx, y: s.y }, { x: mx, y: e.y }, e], 10);
    }
    const dx = e.x - s.x;
    return [[s.x, s.y, s.x + dx * 0.55, s.y, s.x + dx * 0.45, e.y, e.x, e.y]];
  }
  if (edge === 'elbow') {
    const my = (s.y + e.y) / 2;
    return elbow([s, { x: s.x, y: my }, { x: e.x, y: my }, e], 10);
  }
  const dy = e.y - s.y;
  return [[s.x, s.y, s.x, s.y + dy * 0.55, e.x, s.y + dy * 0.45, e.x, e.y]];
}

const line = (a: Pt, b: Pt): Seg => [a.x, a.y, a.x + (b.x - a.x) / 3, a.y + (b.y - a.y) / 3, a.x + ((b.x - a.x) * 2) / 3, a.y + ((b.y - a.y) * 2) / 3, b.x, b.y];

/** A polyline through `pts` with its corners rounded (radius up to `r`), as cubic segments. */
export function elbow(pts: Pt[], r: number): Seg[] {
  const out: Seg[] = [];
  let from = pts[0]!;
  for (let i = 1; i < pts.length - 1; i++) {
    const a = pts[i - 1]!;
    const k = pts[i]!;
    const b = pts[i + 1]!;
    const la = Math.hypot(k.x - a.x, k.y - a.y);
    const lb = Math.hypot(b.x - k.x, b.y - k.y);
    const rr = Math.min(r, la / 2, lb / 2);
    if (rr < 0.5) continue;
    const p1 = { x: k.x + ((a.x - k.x) / la) * rr, y: k.y + ((a.y - k.y) / la) * rr };
    const p2 = { x: k.x + ((b.x - k.x) / lb) * rr, y: k.y + ((b.y - k.y) / lb) * rr };
    out.push(line(from, p1));
    const q = 0.5523;
    out.push([p1.x, p1.y, p1.x + (k.x - p1.x) * q, p1.y + (k.y - p1.y) * q, p2.x + (k.x - p2.x) * q, p2.y + (k.y - p2.y) * q, p2.x, p2.y]);
    from = p2;
  }
  out.push(line(from, pts[pts.length - 1]!));
  return out;
}

const segLen = (s: Seg) => Math.hypot(s[2]! - s[0]!, s[3]! - s[1]!) + Math.hypot(s[4]! - s[2]!, s[5]! - s[3]!) + Math.hypot(s[6]! - s[4]!, s[7]! - s[5]!);
function split(s: Seg): [Seg, Seg] {
  const [x0, y0, x1, y1, x2, y2, x3, y3] = s as [number, number, number, number, number, number, number, number];
  const ax = (x0 + x1) / 2, ay = (y0 + y1) / 2, bx = (x1 + x2) / 2, by = (y1 + y2) / 2, cx = (x2 + x3) / 2, cy = (y2 + y3) / 2;
  const dx = (ax + bx) / 2, dy = (ay + by) / 2, ex = (bx + cx) / 2, ey = (by + cy) / 2, fx = (dx + ex) / 2, fy = (dy + ey) / 2;
  return [
    [x0, y0, ax, ay, dx, dy, fx, fy],
    [fx, fy, ex, ey, cx, cy, x3, y3],
  ];
}

/** The SVG path of `segs`, always a move and exactly SEGS cubic segments (the longest ones split in half). */
export function toPath(segs: Seg[]): string {
  const list = segs.slice(0, SEGS);
  while (list.length < SEGS) {
    let at = 0;
    for (let i = 1; i < list.length; i++) if (segLen(list[i]!) > segLen(list[at]!)) at = i;
    list.splice(at, 1, ...split(list[at]!));
  }
  const f = (n: number) => Math.round(n * 10) / 10;
  return `M${f(list[0]![0]!)} ${f(list[0]![1]!)}` + list.map((s) => `C${f(s[2]!)} ${f(s[3]!)} ${f(s[4]!)} ${f(s[5]!)} ${f(s[6]!)} ${f(s[7]!)}`).join('');
}

/** A connector of zero length at a point (where a new connector grows from). */
export const pointPath = (x: number, y: number) => toPath([line({ x, y }, { x, y })]);

/** The start point of a path made by toPath. */
export function pathStart(d: string): Pt {
  const m = /^M(-?[\d.]+) (-?[\d.]+)/.exec(d);
  return m ? { x: Number(m[1]), y: Number(m[2]) } : { x: 0, y: 0 };
}

/** Stroke width of a connector by the child's depth: thick main branches, thinner twigs. */
export const edgeWidth = (depth: number) => (depth <= 1 ? 3 : depth === 2 ? 2 : 1.5);

// ------------------------------------------------------------------ free routing

/** Topics bucketed in cells, to find the ones near a point fast. */
class Grid {
  private cells = new Map<string, Placed[]>();
  private static S = 160;
  constructor(all: Iterable<Placed>) {
    for (const p of all) {
      for (let cx = Math.floor((p.x - p.w / 2) / Grid.S); cx <= Math.floor((p.x + p.w / 2) / Grid.S); cx++)
        for (let cy = Math.floor((p.y - p.h / 2) / Grid.S); cy <= Math.floor((p.y + p.h / 2) / Grid.S); cy++) {
          const k = `${cx},${cy}`;
          const list = this.cells.get(k);
          if (list) list.push(p);
          else this.cells.set(k, [p]);
        }
    }
  }
  /** The topic (other than those in `skip`) whose box, grown by `pad`, holds the point. */
  at(x: number, y: number, skip: (p: Placed) => boolean, pad = 4): Placed | null {
    for (const p of this.cells.get(`${Math.floor(x / Grid.S)},${Math.floor(y / Grid.S)}`) ?? [])
      if (!skip(p) && Math.abs(x - p.x) < p.w / 2 + pad && Math.abs(y - p.y) < p.h / 2 + pad) return p;
    return null;
  }
}

/** Which way a free connector should run: across the larger of the horizontal and vertical gaps. */
function freeAxis(p: Placed, c: Placed): 'h' | 'v' {
  const gx = Math.abs(c.x - p.x) - (p.w + c.w) / 2;
  const gy = Math.abs(c.y - p.y) - (p.h + c.h) / 2;
  return gx >= gy ? 'h' : 'v';
}

function pointAt(s: Seg, t: number): Pt {
  const u = 1 - t;
  const a = u * u * u, b = 3 * u * u * t, c = 3 * u * t * t, d = t * t * t;
  return { x: a * s[0]! + b * s[2]! + c * s[4]! + d * s[6]!, y: a * s[1]! + b * s[3]! + c * s[5]! + d * s[7]! };
}

/** The topics a connector runs across (other than its own two ends). */
function blockers(segs: Seg[], grid: Grid, p: Placed, c: Placed): Placed[] {
  const out = new Set<Placed>();
  const skip = (q: Placed) => q === p || q === c || q.id === p.id || q.id === c.id;
  for (const s of segs) {
    const n = Math.max(2, Math.ceil(segLen(s) / 14));
    for (let i = 1; i < n; i++) {
      const pt = pointAt(s, i / n);
      const q = grid.at(pt.x, pt.y, skip);
      if (q) out.add(q);
    }
  }
  return [...out];
}

/** A free connector: the preferred style first, then the other axis and styles, then a detour around blockers. */
function route(p: Placed, c: Placed, grid: Grid, edge: EdgeStyle, style: NodeStyle): Seg[] {
  const first = freeAxis(p, c);
  const other: 'h' | 'v' = first === 'h' ? 'v' : 'h';
  const styles: EdgeStyle[] = [edge, ...EDGES.filter((e) => e !== edge && e !== 'straight')];
  let best: Seg[] | null = null;
  let bestHits = Infinity;
  const consider = (segs: Seg[]) => {
    const hits = blockers(segs, grid, p, c);
    if (hits.length < bestHits) {
      best = segs;
      bestHits = hits.length;
    }
    return hits;
  };
  let hits: Placed[] = [];
  for (const axis of [first, other])
    for (const st of styles) {
      const h = consider(shape(anchors(p, c, axis, style), axis, st));
      if (!h.length) return best!;
      if (axis === first && st === edge) hits = h;
    }
  // An L: out of the parent's side and down (or up) into the child's top, or out of its top / bottom and across.
  const sx = Math.sign(c.x - p.x) || 1;
  const sy = Math.sign(c.y - p.y) || 1;
  if (Math.abs(c.x - p.x) > p.w / 2 + 12 && Math.abs(c.y - p.y) > c.h / 2 + 12) {
    const h = consider(elbow([{ x: p.x + sx * (p.w / 2), y: p.y }, { x: c.x, y: p.y }, { x: c.x, y: c.y - sy * (c.h / 2) }], 12));
    if (!h.length) return best!;
  }
  if (Math.abs(c.y - p.y) > p.h / 2 + 12 && Math.abs(c.x - p.x) > c.w / 2 + 12) {
    const h = consider(elbow([{ x: p.x, y: p.y + sy * (p.h / 2) }, { x: p.x, y: c.y }, { x: c.x - sx * (c.w / 2), y: c.y }], 12));
    if (!h.length) return best!;
  }
  // A detour: out of the parent, along a channel just beside what is in the way (then beside the ends too), into the
  // child.
  const [s, e] = anchors(p, c, first, style);
  const lo = (q: Placed) => (first === 'h' ? q.y - q.h / 2 : q.x - q.w / 2);
  const hi = (q: Placed) => (first === 'h' ? q.y + q.h / 2 : q.x + q.w / 2);
  const d = first === 'h' ? Math.sign(e.x - s.x) || 1 : Math.sign(e.y - s.y) || 1;
  for (const set of [hits, [...hits, p, c]]) {
    if (!set.length) continue;
    const near = [Math.min(...set.map(lo)) - 16, Math.max(...set.map(hi)) + 16];
    // The channel nearer to the straight line first.
    const mid = first === 'h' ? (s.y + e.y) / 2 : (s.x + e.x) / 2;
    near.sort((a, b) => Math.abs(a - mid) - Math.abs(b - mid));
    for (const ch of near) {
      const pts =
        first === 'h'
          ? [s, { x: s.x + d * 18, y: s.y }, { x: s.x + d * 18, y: ch }, { x: e.x - d * 18, y: ch }, { x: e.x - d * 18, y: e.y }, e]
          : [s, { x: s.x, y: s.y + d * 18 }, { x: ch, y: s.y + d * 18 }, { x: ch, y: e.y - d * 18 }, { x: e.x, y: e.y - d * 18 }, e];
      if (!consider(elbow(pts, 10)).length) return best!;
    }
  }
  return best!;
}

// ------------------------------------------------------------------ free placement

const overlaps = (a: Placed, b: Placed, gap: number) => Math.abs(a.x - b.x) < (a.w + b.w) / 2 + gap && Math.abs(a.y - b.y) < (a.h + b.h) / 2 + gap;

/**
 * How far to move the topics `ids` (just dropped in the free shape) so none of them overlaps another topic: the
 * smallest push out of each overlap, repeated a few times.
 */
export function clearance(lay: Layout, ids: ReadonlySet<string>, gap = 12): { dx: number; dy: number } {
  const moving = [...ids].map((id) => lay.nodes.get(id)).filter((p): p is Placed => !!p);
  const still = [...lay.nodes.values()].filter((p) => !ids.has(p.id));
  let dx = 0;
  let dy = 0;
  for (let round = 0; round < 24; round++) {
    let pushed = false;
    for (const a0 of moving) {
      const a = { ...a0, x: a0.x + dx, y: a0.y + dy };
      for (const b of still) {
        if (!overlaps(a, b, gap)) continue;
        const ox = (a.w + b.w) / 2 + gap - Math.abs(a.x - b.x);
        const oy = (a.h + b.h) / 2 + gap - Math.abs(a.y - b.y);
        if (oy <= ox) dy += (a.y >= b.y ? 1 : -1) * (oy + 0.5);
        else dx += (a.x >= b.x ? 1 : -1) * (ox + 0.5);
        pushed = true;
        break;
      }
      if (pushed) break;
    }
    if (!pushed) break;
  }
  return { dx, dy };
}
