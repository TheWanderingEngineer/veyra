// The mind map document (WRK-004): schema v1, validation of stored data (never throws: cycles, unknown or unreachable
// nodes are dropped), and every edit as a pure function returning a new map (lib/undo.ts keeps old maps as steps).
//
// data = { v: 1, root: id, nodes: { [id]: { id, text, kids: id[], fold, color, note, side } } }
// `side` ('l' | 'r' | '') pins a main branch (a child of the root) to one side; '' lets the layout balance it.
import { parseTone } from '../../lib/tones';

export const VERSION = 1;
export const LIMITS = { nodes: 3000, text: 1000, note: 10000, depth: 64 };

export interface MNode {
  id: string;
  text: string;
  kids: string[];
  fold: boolean;
  color: string;
  note: string;
  side: '' | 'l' | 'r';
}
export interface MindMap {
  v: number;
  root: string;
  nodes: Record<string, MNode>;
}

const isObj = (v: unknown): v is Record<string, unknown> => typeof v === 'object' && v !== null && !Array.isArray(v);
const ID = /^[a-z0-9]{1,24}$/;

export function newId(taken: (id: string) => boolean = () => false): string {
  for (;;) {
    const id = Array.from(crypto.getRandomValues(new Uint8Array(6)), (b) => (b % 36).toString(36)).join('');
    if (!taken(id)) return id;
  }
}

const node = (id: string, text: string): MNode => ({ id, text, kids: [], fold: false, color: '', note: '', side: '' });

export function newMap(title = 'Central idea'): MindMap {
  const id = newId();
  return { v: VERSION, root: id, nodes: { [id]: node(id, title) } };
}

export const isEmptyData = (raw: Record<string, unknown>) => !isObj(raw.nodes);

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
    nodes[id] = n;
    if (Array.isArray(v.kids)) for (const k of v.kids) if (typeof k === 'string' && ID.test(k) && walk(k, depth + 1)) n.kids.push(k);
    return true;
  };
  walk(rootId, 0);
  return { v: VERSION, root: rootId, nodes };
}

export const toJson = (m: MindMap) => m as unknown as Record<string, unknown>;

// ------------------------------------------------------------------ reading

/** child id -> parent id. */
export function parents(m: MindMap): Map<string, string> {
  const out = new Map<string, string>();
  for (const n of Object.values(m.nodes)) for (const k of n.kids) out.set(k, n.id);
  return out;
}

export function isInside(m: MindMap, id: string, ancestor: string): boolean {
  const up = parents(m);
  for (let p: string | undefined = id; p; p = up.get(p)) if (p === ancestor) return true;
  return false;
}

export const subtreeSize = (m: MindMap, id: string): number => 1 + (m.nodes[id]?.kids ?? []).reduce((s, k) => s + subtreeSize(m, k), 0);

// ------------------------------------------------------------------ edits

const taken = (m: MindMap) => (id: string) => !!m.nodes[id];
const put = (m: MindMap, ...changed: MNode[]): MindMap => {
  const nodes = { ...m.nodes };
  for (const n of changed) nodes[n.id] = n;
  return { ...m, nodes };
};

export function addChild(m: MindMap, parent: string, text = '', at = Infinity, side: MNode['side'] = ''): [MindMap, string] {
  const p = m.nodes[parent];
  if (!p || Object.keys(m.nodes).length >= LIMITS.nodes) return [m, ''];
  const id = newId(taken(m));
  const kids = [...p.kids];
  kids.splice(Math.max(0, Math.min(at, kids.length)), 0, id);
  return [put(m, { ...p, kids, fold: false }, { ...node(id, text.slice(0, LIMITS.text)), side: parent === m.root ? side : '' }), id];
}

/** A new node right after `id` under the same parent (for the root: a new main branch). */
export function addSibling(m: MindMap, id: string, text = ''): [MindMap, string] {
  const parent = parents(m).get(id);
  if (!parent) return addChild(m, id, text);
  const side = parent === m.root ? m.nodes[id]!.side : '';
  return addChild(m, parent, text, m.nodes[parent]!.kids.indexOf(id) + 1, side);
}

export function setNode(m: MindMap, id: string, patch: Partial<Pick<MNode, 'text' | 'fold' | 'color' | 'note' | 'side'>>): MindMap {
  const n = m.nodes[id];
  if (!n) return m;
  const next = { ...n, ...patch };
  if (patch.text !== undefined) next.text = patch.text.slice(0, LIMITS.text);
  if (patch.note !== undefined) next.note = patch.note.slice(0, LIMITS.note);
  if (patch.fold && !n.kids.length) next.fold = false;
  return put(m, next);
}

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
