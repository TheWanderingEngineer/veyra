// The canvas document (WRK-003): `data = {v: 1, objects: Obj[]}`, objects in paint order (last on top). Objects are
// immutable: every change makes a new object, so undo snapshots and the renderer compare by reference. Everything
// read from storage, another tab or the clipboard goes through parseData / parseObject: bad parts are dropped or
// repaired, never thrown.
import { emptyRich, isColor, parseRich, type Rich } from './rich';

export const DATA_VERSION = 1;
export type ShapeKind = 'rect' | 'ellipse' | 'diamond';
export const SHAPES: readonly ShapeKind[] = ['rect', 'ellipse', 'diamond'];
export type Head = 'none' | 'arrow' | 'dot';
export const HEADS: readonly Head[] = ['none', 'arrow', 'dot'];

interface Box {
  id: string;
  x: number;
  y: number;
  w: number;
  h: number;
  /** Group id: objects with the same `g` are selected together. */
  g?: string;
}
export interface TextObj extends Box {
  type: 'text';
  /** Fixed width (wraps); otherwise the box grows with its longest line. */
  wrap: boolean;
  text: Rich;
}
export interface StickyObj extends Box {
  type: 'sticky';
  fill: string;
  text: Rich;
}
export interface ShapeObj extends Box {
  type: ShapeKind;
  /** A palette token or #rrggbb, "surface", or null (no fill). */
  fill: string | null;
  stroke: string | null;
  sw: number;
  dash?: true;
  text: Rich;
}
export interface PenObj extends Box {
  type: 'pen';
  /** x0, y0, x1, y1 ... relative to (x, y), in the box's own units (resizing scales them via sx / sy). */
  pts: number[];
  /** The size the points were drawn at (resizing changes w / h; points scale by w / pw). */
  pw: number;
  ph: number;
  stroke: string;
  sw: number;
}
export interface ImageObj extends Box {
  type: 'image';
  src: string;
}
/** A line end: a free point, or bound to an object (the point then is its last drawn place). */
export interface End {
  x: number;
  y: number;
  id?: string;
}
export interface LineObj {
  id: string;
  type: 'line';
  a: End;
  b: End;
  ha: Head;
  hb: Head;
  stroke: string;
  sw: number;
  dash?: true;
  /** Bend: the curve's control offset from the straight line's middle, perpendicular (0 = straight). */
  bend?: number;
  g?: string;
}
export type BoxObj = TextObj | StickyObj | ShapeObj | PenObj | ImageObj;
export type Obj = BoxObj | LineObj;
export type ObjType = Obj['type'];
export interface CanvasData {
  v: number;
  objects: Obj[];
}

export const MAX_OBJECTS = 20_000;
export const MAX_DATA_BYTES = 8 * 1024 * 1024;
const LIM = 1e7;
const num = (v: unknown, d = 0, lo = -LIM, hi = LIM) => (typeof v === 'number' && Number.isFinite(v) ? Math.min(hi, Math.max(lo, v)) : d);
const ID = /^[a-z0-9]{1,24}$/;
const IMG = /^data:image\/(png|jpeg|webp|gif);base64,[A-Za-z0-9+/]+=*$/;
export const hasText = (o: Obj): o is TextObj | StickyObj | ShapeObj => 'text' in o;
export const isBox = (o: Obj): o is BoxObj => o.type !== 'line';
export const isShape = (o: Obj): o is ShapeObj => (SHAPES as readonly string[]).includes(o.type);

let counter = 0;
/** A new object id (time + counter + random, base 36). */
export function newId(): string {
  counter = (counter + 1) % 1296;
  return Date.now().toString(36) + counter.toString(36).padStart(2, '0') + Math.floor(Math.random() * 1679616).toString(36);
}

const color = (v: unknown, d: string | null): string | null => (v === null ? null : isColor(v) || v === 'surface' ? (v as string) : d);

/** One stored object, validated and repaired; null when it cannot be one. */
export function parseObject(v: unknown): Obj | null {
  if (typeof v !== 'object' || v === null) return null;
  const o = v as Record<string, unknown>;
  if (typeof o.id !== 'string' || !ID.test(o.id)) return null;
  const g = typeof o.g === 'string' && ID.test(o.g) ? { g: o.g } : {};
  if (o.type === 'line') {
    const end = (e: unknown): End | null => {
      if (typeof e !== 'object' || e === null) return null;
      const r = e as Record<string, unknown>;
      const out: End = { x: num(r.x), y: num(r.y) };
      if (typeof r.id === 'string' && ID.test(r.id)) out.id = r.id;
      return out;
    };
    const a = end(o.a);
    const b = end(o.b);
    if (!a || !b) return null;
    const line: LineObj = {
      id: o.id, type: 'line', a, b,
      ha: HEADS.includes(o.ha as Head) ? (o.ha as Head) : 'none',
      hb: HEADS.includes(o.hb as Head) ? (o.hb as Head) : 'arrow',
      stroke: color(o.stroke, 'ink') ?? 'ink',
      sw: num(o.sw, 2, 0.5, 40),
      ...g,
    };
    if (o.dash === true) line.dash = true;
    const bend = num(o.bend, 0, -LIM, LIM);
    if (bend) line.bend = bend;
    return line;
  }
  const box = { id: o.id, x: num(o.x), y: num(o.y), w: num(o.w, 100, 1, 1e5), h: num(o.h, 100, 1, 1e5), ...g };
  const text = (): Rich => parseRich(o.text) ?? emptyRich();
  switch (o.type) {
    case 'text':
      return { ...box, type: 'text', wrap: o.wrap === true, text: text() };
    case 'sticky':
      return { ...box, type: 'sticky', fill: color(o.fill, 'yellow') ?? 'yellow', text: text() };
    case 'rect':
    case 'ellipse':
    case 'diamond': {
      const s: ShapeObj = { ...box, type: o.type, fill: color(o.fill, 'accent'), stroke: color(o.stroke, 'accent'), sw: num(o.sw, 2, 0, 40), text: text() };
      if (o.dash === true) s.dash = true;
      return s;
    }
    case 'pen': {
      const raw = Array.isArray(o.pts) ? o.pts.slice(0, 40_000) : [];
      if (raw.length < 2 || raw.length % 2 || !raw.every((n) => typeof n === 'number' && Number.isFinite(n))) return null;
      return { ...box, type: 'pen', pts: raw as number[], pw: num(o.pw, box.w, 1, 1e5), ph: num(o.ph, box.h, 1, 1e5), stroke: color(o.stroke, 'ink') ?? 'ink', sw: num(o.sw, 3, 0.5, 60) };
    }
    case 'image':
      return typeof o.src === 'string' && o.src.length <= MAX_DATA_BYTES && IMG.test(o.src) ? { ...box, type: 'image', src: o.src } : null;
    default:
      return null;
  }
}

/** A stored document's data. `future`: written by a newer Veyra (shown read-only so nothing is lost). */
export function parseData(v: unknown): { objects: Obj[]; dropped: number; future: boolean } {
  const d = typeof v === 'object' && v !== null && !Array.isArray(v) ? (v as Record<string, unknown>) : {};
  const ver = typeof d.v === 'number' ? d.v : DATA_VERSION;
  const list = Array.isArray(d.objects) ? d.objects : [];
  const seen = new Set<string>();
  const objects: Obj[] = [];
  let dropped = 0;
  for (const raw of list.slice(0, MAX_OBJECTS)) {
    const o = parseObject(raw);
    if (!o || seen.has(o.id)) {
      dropped++;
      continue;
    }
    seen.add(o.id);
    objects.push(o);
  }
  dropped += Math.max(0, list.length - MAX_OBJECTS);
  // Bindings to objects that are gone become free ends at their last place.
  const fixed = objects.map((o) => (o.type === 'line' ? unbindMissing(o, seen) : o));
  return { objects: fixed, dropped, future: ver > DATA_VERSION };
}

function unbindMissing(l: LineObj, ids: Set<string>): LineObj {
  const fix = (e: End): End => (e.id && !ids.has(e.id) ? { x: e.x, y: e.y } : e);
  const a = fix(l.a);
  const b = fix(l.b);
  return a === l.a && b === l.b ? l : { ...l, a, b };
}

export const toData = (objects: Obj[]): CanvasData => ({ v: DATA_VERSION, objects });

/**
 * Three-way merge by object id (another tab saved while this one had unsaved changes): this tab's changes since
 * |base| (added, changed, deleted objects) applied onto |remote|. Remote order wins; objects only this tab added
 * keep their place after their local predecessor.
 */
export function merge(base: Obj[], local: Obj[], remote: Obj[]): Obj[] {
  const baseById = new Map(base.map((o) => [o.id, o]));
  const localById = new Map(local.map((o) => [o.id, o]));
  const out = remote.filter((o) => !baseById.has(o.id) || localById.has(o.id)).map((o) => {
    const l = localById.get(o.id);
    return l && l !== baseById.get(o.id) ? l : o;
  });
  const ids = new Set(out.map((o) => o.id));
  // Changed here but deleted there: this tab's edit brings it back.
  local.forEach((o, i) => {
    if (ids.has(o.id)) return;
    const b = baseById.get(o.id);
    if (b && b === o) return; // unchanged here, deleted there
    let at = 0;
    for (let j = i - 1; j >= 0; j--) {
      const k = out.findIndex((x) => x.id === local[j]!.id);
      if (k >= 0) {
        at = k + 1;
        break;
      }
    }
    out.splice(at, 0, o);
    ids.add(o.id);
  });
  return out.map((o) => (o.type === 'line' ? unbindMissing(o, ids) : o));
}

/** The objects that changed between two snapshots (by reference), and the ids that were removed. */
export function changedIds(a: Obj[], b: Obj[]): Set<string> {
  const before = new Map(a.map((o) => [o.id, o]));
  const out = new Set<string>();
  for (const o of b) if (before.get(o.id) !== o) out.add(o.id);
  const now = new Set(b.map((o) => o.id));
  for (const o of a) if (!now.has(o.id)) out.add(o.id);
  return out;
}

/** Copies of |objs| with new ids (groups and bindings inside the copy follow; bindings to outside are kept). */
export function cloneObjects(objs: Obj[], dx: number, dy: number): Obj[] {
  const ids = new Map(objs.map((o) => [o.id, newId()]));
  const groups = new Map<string, string>();
  const gid = (g?: string) => (g ? (groups.get(g) ?? (groups.set(g, newId()), groups.get(g)!)) : undefined);
  return objs.map((o) => {
    const g = gid(o.g);
    const id = ids.get(o.id)!;
    if (o.type === 'line') {
      const end = (e: End): End => (e.id && ids.has(e.id) ? { x: e.x + dx, y: e.y + dy, id: ids.get(e.id)! } : e.id ? { ...e } : { x: e.x + dx, y: e.y + dy });
      const c: LineObj = { ...o, id, a: end(o.a), b: end(o.b) };
      if (g) c.g = g;
      else delete c.g;
      return c;
    }
    const c = { ...o, id, x: o.x + dx, y: o.y + dy };
    if (g) c.g = g;
    else delete c.g;
    return c;
  });
}
