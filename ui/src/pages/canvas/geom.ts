// Geometry of the canvas (WRK-003), pure and unit tested: bounds, hit testing, connectors that stick to shapes,
// alignment snapping, freehand smoothing, and the view transform (screen = world * z + t).
import type { BoxObj, LineObj, Obj } from './model';

export interface Pt {
  x: number;
  y: number;
}
export interface Rect {
  x: number;
  y: number;
  w: number;
  h: number;
}
export interface View {
  tx: number;
  ty: number;
  z: number;
}
export type Lookup = (id: string) => Obj | undefined;

export const MIN_Z = 0.1;
export const MAX_Z = 8;
export const clampZ = (z: number) => Math.min(MAX_Z, Math.max(MIN_Z, z));

export const toWorld = (v: View, sx: number, sy: number): Pt => ({ x: (sx - v.tx) / v.z, y: (sy - v.ty) / v.z });
export const toScreen = (v: View, x: number, y: number): Pt => ({ x: x * v.z + v.tx, y: y * v.z + v.ty });
/** Zooms to |z| keeping the world point under screen point (sx, sy) in place. */
export function zoomAt(v: View, sx: number, sy: number, z: number): View {
  z = clampZ(z);
  const w = toWorld(v, sx, sy);
  return { z, tx: sx - w.x * z, ty: sy - w.y * z };
}
/** The view that shows |r| centered in a vw x vh viewport with |pad| px around it (zoom at most |maxZ|). */
export function fitView(r: Rect, vw: number, vh: number, pad = 64, maxZ = 1): View {
  const z = clampZ(Math.min(maxZ, (vw - pad * 2) / Math.max(1, r.w), (vh - pad * 2) / Math.max(1, r.h)));
  return { z, tx: vw / 2 - (r.x + r.w / 2) * z, ty: vh / 2 - (r.y + r.h / 2) * z };
}
/** The world rect visible in a vw x vh viewport. */
export const viewRect = (v: View, vw: number, vh: number): Rect => ({ x: -v.tx / v.z, y: -v.ty / v.z, w: vw / v.z, h: vh / v.z });

export const intersects = (a: Rect, b: Rect) => a.x <= b.x + b.w && b.x <= a.x + a.w && a.y <= b.y + b.h && b.y <= a.y + a.h;
export const containsRect = (outer: Rect, r: Rect) => r.x >= outer.x && r.y >= outer.y && r.x + r.w <= outer.x + outer.w && r.y + r.h <= outer.y + outer.h;
export const expand = (r: Rect, m: number): Rect => ({ x: r.x - m, y: r.y - m, w: r.w + 2 * m, h: r.h + 2 * m });
export const inRect = (r: Rect, p: Pt) => p.x >= r.x && p.x <= r.x + r.w && p.y >= r.y && p.y <= r.y + r.h;
export function union(rs: Rect[]): Rect | null {
  if (!rs.length) return null;
  let x0 = Infinity;
  let y0 = Infinity;
  let x1 = -Infinity;
  let y1 = -Infinity;
  for (const r of rs) {
    x0 = Math.min(x0, r.x);
    y0 = Math.min(y0, r.y);
    x1 = Math.max(x1, r.x + r.w);
    y1 = Math.max(y1, r.y + r.h);
  }
  return { x: x0, y: y0, w: x1 - x0, h: y1 - y0 };
}
export const rectFrom = (a: Pt, b: Pt): Rect => ({ x: Math.min(a.x, b.x), y: Math.min(a.y, b.y), w: Math.abs(b.x - a.x), h: Math.abs(b.y - a.y) });
export const center = (r: Rect): Pt => ({ x: r.x + r.w / 2, y: r.y + r.h / 2 });

export function distSeg(p: Pt, a: Pt, b: Pt): number {
  const dx = b.x - a.x;
  const dy = b.y - a.y;
  const len = dx * dx + dy * dy;
  const t = len ? Math.max(0, Math.min(1, ((p.x - a.x) * dx + (p.y - a.y) * dy) / len)) : 0;
  return Math.hypot(p.x - (a.x + t * dx), p.y - (a.y + t * dy));
}

// ------------------------------------------------------------------------------------------------ connectors

/** Where a line from the center of |o| towards |toward| leaves its outline, |gap| further out. */
export function boundaryPoint(o: BoxObj, toward: Pt, gap = 0): Pt {
  const c = { x: o.x + o.w / 2, y: o.y + o.h / 2 };
  let dx = toward.x - c.x;
  let dy = toward.y - c.y;
  const len = Math.hypot(dx, dy);
  if (len < 1e-6) return c;
  dx /= len;
  dy /= len;
  const rx = o.w / 2;
  const ry = o.h / 2;
  let t: number;
  if (o.type === 'ellipse') t = 1 / Math.sqrt((dx * dx) / (rx * rx) + (dy * dy) / (ry * ry));
  else if (o.type === 'diamond') t = 1 / (Math.abs(dx) / rx + Math.abs(dy) / ry);
  else t = Math.min(Math.abs(dx) > 1e-9 ? rx / Math.abs(dx) : Infinity, Math.abs(dy) > 1e-9 ? ry / Math.abs(dy) : Infinity);
  t = Math.min(t + gap, len);
  return { x: c.x + dx * t, y: c.y + dy * t };
}

const boxCenter = (o: BoxObj): Pt => ({ x: o.x + o.w / 2, y: o.y + o.h / 2 });

/** The curve's control point for ends |a|, |b| and perpendicular offset |bend| (null: straight). */
export function controlPoint(a: Pt, b: Pt, bend = 0): Pt | null {
  if (!bend) return null;
  const len = Math.hypot(b.x - a.x, b.y - a.y) || 1;
  // The quadratic passes through mid + n * bend at t = 0.5 when the control point is mid + n * 2 * bend.
  return { x: (a.x + b.x) / 2 - ((b.y - a.y) / len) * bend * 2, y: (a.y + b.y) / 2 + ((b.x - a.x) / len) * bend * 2 };
}

/** The drawn ends of a line: bound ends sit on their object's outline, aimed at the other end (or the bend). */
export function lineEnds(l: LineObj, get: Lookup, gap = 6): { a: Pt; b: Pt; c: Pt | null } {
  const ta = l.a.id ? get(l.a.id) : undefined;
  const tb = l.b.id ? get(l.b.id) : undefined;
  const boxA = ta && ta.type !== 'line' ? ta : undefined;
  const boxB = tb && tb.type !== 'line' ? tb : undefined;
  const ca = boxA ? boxCenter(boxA) : { x: l.a.x, y: l.a.y };
  const cb = boxB ? boxCenter(boxB) : { x: l.b.x, y: l.b.y };
  const ctl = controlPoint(ca, cb, l.bend);
  const a = boxA ? boundaryPoint(boxA, ctl ?? cb, gap) : ca;
  const b = boxB ? boundaryPoint(boxB, ctl ?? ca, gap) : cb;
  return { a, b, c: ctl ? controlPoint(a, b, l.bend) : null };
}

/** Points along a line (16 steps on a curve) for hit testing and bounds. */
export function linePoints(a: Pt, b: Pt, c: Pt | null): Pt[] {
  if (!c) return [a, b];
  const out: Pt[] = [];
  for (let i = 0; i <= 16; i++) {
    const t = i / 16;
    const u = 1 - t;
    out.push({ x: u * u * a.x + 2 * u * t * c.x + t * t * b.x, y: u * u * a.y + 2 * u * t * c.y + t * t * b.y });
  }
  return out;
}

const boundsOfPts = (pts: Pt[]): Rect => union(pts.map((p) => ({ x: p.x, y: p.y, w: 0, h: 0 })))!;

/** The object's bounding box in world units. */
export function bounds(o: Obj, get: Lookup): Rect {
  if (o.type !== 'line') return { x: o.x, y: o.y, w: o.w, h: o.h };
  const e = lineEnds(o, get);
  return boundsOfPts(linePoints(e.a, e.b, e.c));
}

/** Does world point |p| touch |o| (|tol| world units of slack)? Shapes count inside; lines and strokes near. */
export function hit(o: Obj, p: Pt, tol: number, get: Lookup): boolean {
  if (o.type === 'line') {
    const e = lineEnds(o, get);
    const pts = linePoints(e.a, e.b, e.c);
    for (let i = 1; i < pts.length; i++) if (distSeg(p, pts[i - 1]!, pts[i]!) <= tol + o.sw / 2) return true;
    return false;
  }
  if (!inRect(expand(o, tol), p)) return false;
  const cx = o.x + o.w / 2;
  const cy = o.y + o.h / 2;
  const rx = o.w / 2 + tol;
  const ry = o.h / 2 + tol;
  if (o.type === 'ellipse') return ((p.x - cx) / rx) ** 2 + ((p.y - cy) / ry) ** 2 <= 1;
  if (o.type === 'diamond') return Math.abs(p.x - cx) / rx + Math.abs(p.y - cy) / ry <= 1;
  if (o.type === 'pen') {
    const sx = o.w / o.pw;
    const sy = o.h / o.ph;
    const at = (i: number): Pt => ({ x: o.x + o.pts[i]! * sx, y: o.y + o.pts[i + 1]! * sy });
    if (o.pts.length === 2) return Math.hypot(p.x - at(0).x, p.y - at(0).y) <= tol + o.sw;
    for (let i = 2; i < o.pts.length; i += 2) if (distSeg(p, at(i - 2), at(i)) <= tol + o.sw / 2) return true;
    return false;
  }
  return true;
}

/** The top-most object under |p| (|objs| in paint order). */
export function topHit(objs: readonly Obj[], p: Pt, tol: number, get: Lookup, skip?: (o: Obj) => boolean): Obj | null {
  for (let i = objs.length - 1; i >= 0; i--) {
    const o = objs[i]!;
    if (skip?.(o)) continue;
    if (hit(o, p, tol, get)) return o;
  }
  return null;
}

// ------------------------------------------------------------------------------------------------ resizing

export type Handle = 'nw' | 'n' | 'ne' | 'e' | 'se' | 's' | 'sw' | 'w';
export const HANDLES: readonly Handle[] = ['nw', 'n', 'ne', 'e', 'se', 's', 'sw', 'w'];

/** |r| resized by dragging |h| by (dx, dy); |aspect| keeps the proportions; never smaller than |min|. */
export function resizeRect(r: Rect, h: Handle, dx: number, dy: number, aspect = false, min = 8): Rect {
  let x0 = r.x;
  let y0 = r.y;
  let x1 = r.x + r.w;
  let y1 = r.y + r.h;
  if (h.includes('w')) x0 = Math.min(x0 + dx, x1 - min);
  if (h.includes('e')) x1 = Math.max(x1 + dx, x0 + min);
  if (h.includes('n')) y0 = Math.min(y0 + dy, y1 - min);
  if (h.includes('s')) y1 = Math.max(y1 + dy, y0 + min);
  let out = { x: x0, y: y0, w: x1 - x0, h: y1 - y0 };
  if (aspect && r.w > 0 && r.h > 0) {
    const vertical = h === 'n' || h === 's';
    const horizontal = h === 'e' || h === 'w';
    const s = vertical ? out.h / r.h : horizontal ? out.w / r.w : Math.max(out.w / r.w, out.h / r.h);
    const w = r.w * s;
    const hh = r.h * s;
    const x = h.includes('w') ? x1 - w : vertical ? r.x + (r.w - w) / 2 : x0;
    const y = h.includes('n') ? y1 - hh : horizontal ? r.y + (r.h - hh) / 2 : y0;
    out = { x, y, w, h: hh };
  }
  return out;
}

/** Fits |r| (a selection's old bounds) child |c| into |to| proportionally. */
export function mapRect(c: Rect, from: Rect, to: Rect): Rect {
  const sx = from.w ? to.w / from.w : 1;
  const sy = from.h ? to.h / from.h : 1;
  return { x: to.x + (c.x - from.x) * sx, y: to.y + (c.y - from.y) * sy, w: Math.max(1, c.w * sx), h: Math.max(1, c.h * sy) };
}

// ------------------------------------------------------------------------------------------------ snapping

export interface Snap {
  dx: number;
  dy: number;
  /** Guide lines to draw: vertical at x (from y0 to y1), horizontal at y. */
  vx: { at: number; from: number; to: number }[];
  hy: { at: number; from: number; to: number }[];
}

/**
 * Snaps moving rect |r| to the edges and centers of |targets| within |tol|: the smallest correction per axis, and
 * the guides that it lines up with.
 */
export function snapRect(r: Rect, targets: readonly Rect[], tol: number): Snap {
  const xs = [r.x, r.x + r.w / 2, r.x + r.w];
  const ys = [r.y, r.y + r.h / 2, r.y + r.h];
  let bx: number | null = null;
  let by: number | null = null;
  for (const t of targets) {
    for (const tx of [t.x, t.x + t.w / 2, t.x + t.w]) for (const x of xs) if (Math.abs(tx - x) <= tol && (bx === null || Math.abs(tx - x) < Math.abs(bx))) bx = tx - x;
    for (const ty of [t.y, t.y + t.h / 2, t.y + t.h]) for (const y of ys) if (Math.abs(ty - y) <= tol && (by === null || Math.abs(ty - y) < Math.abs(by))) by = ty - y;
  }
  const dx = bx ?? 0;
  const dy = by ?? 0;
  const m = { x: r.x + dx, y: r.y + dy, w: r.w, h: r.h };
  const vx: Snap['vx'] = [];
  const hy: Snap['hy'] = [];
  for (const t of targets) {
    if (bx !== null)
      for (const tx of [t.x, t.x + t.w / 2, t.x + t.w])
        if ([m.x, m.x + m.w / 2, m.x + m.w].some((x) => Math.abs(x - tx) < 0.01)) vx.push({ at: tx, from: Math.min(t.y, m.y), to: Math.max(t.y + t.h, m.y + m.h) });
    if (by !== null)
      for (const ty of [t.y, t.y + t.h / 2, t.y + t.h])
        if ([m.y, m.y + m.h / 2, m.y + m.h].some((y) => Math.abs(y - ty) < 0.01)) hy.push({ at: ty, from: Math.min(t.x, m.x), to: Math.max(t.x + t.w, m.x + m.w) });
  }
  return { dx, dy, vx, hy };
}

/** Resizing by handle |h|: the sides it moves snap to the targets' edges and centers within |tol|; guides to show. */
export function snapEdges(r: Rect, h: Handle, targets: readonly Rect[], tol: number): Snap & { r: Rect } {
  let x0 = r.x;
  let x1 = r.x + r.w;
  let y0 = r.y;
  let y1 = r.y + r.h;
  const xs = (t: Rect) => [t.x, t.x + t.w / 2, t.x + t.w];
  const ys = (t: Rect) => [t.y, t.y + t.h / 2, t.y + t.h];
  const near = (v: number, of: (t: Rect) => number[]) => {
    let d: number | null = null;
    for (const t of targets) for (const c of of(t)) if (Math.abs(c - v) <= tol && (d === null || Math.abs(c - v) < Math.abs(d))) d = c - v;
    return d ?? 0;
  };
  if (h.includes('e')) x1 += near(x1, xs);
  else if (h.includes('w')) x0 += near(x0, xs);
  if (h.includes('s')) y1 += near(y1, ys);
  else if (h.includes('n')) y0 += near(y0, ys);
  const out = { x: x0, y: y0, w: Math.max(4, x1 - x0), h: Math.max(4, y1 - y0) };
  const vx: Snap['vx'] = [];
  const hy: Snap['hy'] = [];
  const ax = h.includes('e') ? x1 : h.includes('w') ? x0 : null;
  const ay = h.includes('s') ? y1 : h.includes('n') ? y0 : null;
  for (const t of targets) {
    if (ax !== null && xs(t).some((x) => Math.abs(x - ax) < 0.01)) vx.push({ at: ax, from: Math.min(t.y, out.y), to: Math.max(t.y + t.h, out.y + out.h) });
    if (ay !== null && ys(t).some((y) => Math.abs(y - ay) < 0.01)) hy.push({ at: ay, from: Math.min(t.x, out.x), to: Math.max(t.x + t.w, out.x + out.w) });
  }
  return { r: out, dx: 0, dy: 0, vx, hy };
}

// ------------------------------------------------------------------------------------------------ freehand

/** Ramer-Douglas-Peucker on a flat [x0, y0, x1, y1, ...] list: drops points within |eps| of the simplified line. */
export function simplify(pts: number[], eps: number): number[] {
  const n = pts.length / 2;
  if (n <= 2) return pts.slice();
  const keep = new Uint8Array(n);
  keep[0] = keep[n - 1] = 1;
  const stack: [number, number][] = [[0, n - 1]];
  while (stack.length) {
    const [s, e] = stack.pop()!;
    let best = -1;
    let bestD = eps;
    const a = { x: pts[s * 2]!, y: pts[s * 2 + 1]! };
    const b = { x: pts[e * 2]!, y: pts[e * 2 + 1]! };
    for (let i = s + 1; i < e; i++) {
      const d = distSeg({ x: pts[i * 2]!, y: pts[i * 2 + 1]! }, a, b);
      if (d > bestD) {
        bestD = d;
        best = i;
      }
    }
    if (best >= 0) {
      keep[best] = 1;
      stack.push([s, best], [best, e]);
    }
  }
  const out: number[] = [];
  for (let i = 0; i < n; i++) if (keep[i]) out.push(pts[i * 2]!, pts[i * 2 + 1]!);
  return out;
}

const r2 = (n: number) => Math.round(n * 100) / 100;

/** A smooth SVG path through the points (quadratic curves between midpoints), scaled by sx / sy. */
export function smoothPath(pts: number[], sx = 1, sy = 1): string {
  const n = pts.length / 2;
  const X = (i: number) => r2(pts[i * 2]! * sx);
  const Y = (i: number) => r2(pts[i * 2 + 1]! * sy);
  if (n === 1) return `M${X(0)} ${Y(0)}l0.01 0`;
  if (n === 2) return `M${X(0)} ${Y(0)}L${X(1)} ${Y(1)}`;
  let d = `M${X(0)} ${Y(0)}`;
  for (let i = 1; i < n - 1; i++) d += `Q${X(i)} ${Y(i)} ${r2((X(i) + X(i + 1)) / 2)} ${r2((Y(i) + Y(i + 1)) / 2)}`;
  return `${d}L${X(n - 1)} ${Y(n - 1)}`;
}

/** Light smoothing of raw pointer samples (a moving average that keeps the ends). */
export function smoothPoints(pts: number[], k = 2): number[] {
  const n = pts.length / 2;
  if (n < 3) return pts.slice();
  const out: number[] = [];
  for (let i = 0; i < n; i++) {
    let sx = 0;
    let sy = 0;
    let c = 0;
    for (let j = Math.max(0, i - k); j <= Math.min(n - 1, i + k); j++) {
      sx += pts[j * 2]!;
      sy += pts[j * 2 + 1]!;
      c++;
    }
    out.push(i === 0 || i === n - 1 ? pts[i * 2]! : sx / c, i === 0 || i === n - 1 ? pts[i * 2 + 1]! : sy / c);
  }
  return out;
}
