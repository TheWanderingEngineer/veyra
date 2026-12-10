// Mind map: validation of stored data and the edits that are not needed for the first paint (a chunk loaded with the
// document, ./MindMap.svelte; the page budget). Pure functions, as ./map.ts.
import { parseTone } from '../../lib/tones';
import { ID, LIMITS, VERSION, isObj, newMap, parents, put, isEmptyData, type MindMap, type MNode } from './map';

/** Any stored value -> a valid map: the tree reachable from the root, each node once, at most LIMITS.nodes. */
export function parseMap(raw: unknown, title?: string): MindMap {
  if (!isObj(raw) || isEmptyData(raw)) return newMap(title);
  const src = raw.nodes as Record<string, unknown>;
  const rootId = typeof raw.root === 'string' && ID.test(raw.root) && isObj(src[raw.root]) ? raw.root : '';
  if (!rootId) return newMap(title);
  const nodes: Record<string, MNode> = {};
  let count = 0;
  const walk = (id: string, depth: number): boolean => {
    const v = src[id];
    if (!isObj(v) || nodes[id] || count >= LIMITS.nodes || depth > LIMITS.depth) return false;
    count++;
    const n: MNode = {
      id,
      text: typeof v.text === 'string' ? v.text.slice(0, LIMITS.text) : '',
      kids: [],
      fold: v.fold === true,
      color: parseTone(v.color),
      note: typeof v.note === 'string' ? v.note.slice(0, LIMITS.note) : '',
      side: v.side === 'l' || v.side === 'r' ? v.side : '',
    };
    if (num(v.w) && (v.w as number) > 0) n.w = Math.round(Math.min(640, Math.max(56, v.w as number)));
    if (num(v.fs) && v.fs !== 1) n.fs = Math.min(2, Math.max(0.6, v.fs as number));
    if (num(v.x) && num(v.y)) {
      n.x = Math.max(-1e6, Math.min(1e6, v.x as number));
      n.y = Math.max(-1e6, Math.min(1e6, v.y as number));
    }
    nodes[id] = n;
    if (Array.isArray(v.kids)) for (const k of v.kids) if (typeof k === 'string' && ID.test(k) && walk(k, depth + 1)) n.kids.push(k);
    return true;
  };
  walk(rootId, 0);
  const out: MindMap = { v: VERSION, root: rootId, nodes };
  if (typeof raw.layout === 'string' && ['right', 'down', 'up', 'timeline', 'free'].includes(raw.layout)) out.layout = raw.layout as MindMap['layout'];
  if (raw.edge === 'elbow' || raw.edge === 'straight') out.edge = raw.edge;
  if (raw.style === 'pill' || raw.style === 'line') out.style = raw.style;
  return out;
}

const num = (v: unknown): boolean => typeof v === 'number' && Number.isFinite(v);

/** Moves topics in the free layout: `places` maps id -> new center. */
export function place(m: MindMap, places: ReadonlyMap<string, { x: number; y: number }>): MindMap {
  const changed: MNode[] = [];
  for (const [id, p] of places) {
    const n = m.nodes[id];
    if (n && (n.x !== p.x || n.y !== p.y)) changed.push({ ...n, x: Math.round(p.x * 10) / 10, y: Math.round(p.y * 10) / 10 });
  }
  return changed.length ? put(m, ...changed) : m;
}

/** The ids of a topic and everything under it (visible or folded). */
export function branch(m: MindMap, id: string): Set<string> {
  const out = new Set<string>();
  const walk = (k: string) => {
    if (out.has(k) || !m.nodes[k]) return;
    out.add(k);
    m.nodes[k]!.kids.forEach(walk);
  };
  walk(id);
  return out;
}

export function isInside(m: MindMap, id: string, ancestor: string): boolean {
  const up = parents(m);
  for (let p: string | undefined = id; p; p = up.get(p)) if (p === ancestor) return true;
  return false;
}

export const subtreeSize = (m: MindMap, id: string): number => 1 + (m.nodes[id]?.kids ?? []).reduce((s, k) => s + subtreeSize(m, k), 0);

/** Deletes nodes with their branches (never the root). */
export function remove(m: MindMap, ids: readonly string[]): MindMap {
  const gone = new Set<string>();
  const drop = (id: string) => {
    gone.add(id);
    m.nodes[id]?.kids.forEach(drop);
  };
  for (const id of ids) if (id !== m.root && m.nodes[id]) drop(id);
  if (!gone.size) return m;
  const nodes: Record<string, MNode> = {};
  for (const [id, n] of Object.entries(m.nodes)) {
    if (gone.has(id)) continue;
    nodes[id] = n.kids.some((k) => gone.has(k)) ? { ...n, kids: n.kids.filter((k) => !gone.has(k)) } : n;
  }
  return { ...m, nodes };
}

/** Moves `id` (with its branch) under `parent` at `at`; refused into its own branch. `side` for main branches. */
export function move(m: MindMap, id: string, parent: string, at = Infinity, side: MNode['side'] = ''): MindMap {
  const n = m.nodes[id];
  const p = m.nodes[parent];
  if (!n || !p || id === m.root || isInside(m, parent, id)) return m;
  const from = parents(m).get(id)!;
  let kids = p.kids;
  let index = Math.max(0, Math.min(at, kids.length));
  if (from === parent) {
    const old = kids.indexOf(id);
    if (old < index) index--;
    kids = kids.filter((k) => k !== id);
  }
  kids = [...kids];
  kids.splice(index, 0, id);
  const moved = { ...n, side: parent === m.root ? side : ('' as const) };
  if (from === parent) return put(m, { ...p, kids, fold: false }, moved);
  const f = m.nodes[from]!;
  return put(m, { ...f, kids: f.kids.filter((k) => k !== id) }, { ...p, kids, fold: false }, moved);
}

/** Alt+Up / Alt+Down: one place earlier or later among its siblings. */
export function nudge(m: MindMap, id: string, d: number): MindMap {
  const parent = parents(m).get(id);
  if (!parent) return m;
  const kids = m.nodes[parent]!.kids;
  const i = kids.indexOf(id);
  const j = i + d;
  if (j < 0 || j >= kids.length) return m;
  const next = [...kids];
  next.splice(i, 1);
  next.splice(j, 0, id);
  return put(m, { ...m.nodes[parent]!, kids: next });
}
