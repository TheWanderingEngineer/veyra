// The mind map document (WRK-004): schema v1, validation of stored data (never throws: cycles, unknown or unreachable
// nodes are dropped: ./tree.ts), and every edit as a pure function returning a new map (lib/undo.ts keeps old maps
// as steps). The validation and the rarer edits are in ./tree.ts (a chunk loaded with the document: the page budget).
//
// data = { v: 1, root: id, nodes: { [id]: { id, text, kids: id[], fold, color, note, side } } }
// `side` ('l' | 'r' | '') pins a main branch (a child of the root) to one side; '' lets the layout balance it.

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

export const isObj = (v: unknown): v is Record<string, unknown> => typeof v === 'object' && v !== null && !Array.isArray(v);
export const ID = /^[a-z0-9]{1,24}$/;

export function newId(taken: (id: string) => boolean = () => false): string {
  for (;;) {
    const id = Array.from(crypto.getRandomValues(new Uint8Array(6)), (b) => (b % 36).toString(36)).join('');
    if (!taken(id)) return id;
  }
}

export const node = (id: string, text: string): MNode => ({ id, text, kids: [], fold: false, color: '', note: '', side: '' });

export function newMap(title = 'Central idea'): MindMap {
  const id = newId();
  return { v: VERSION, root: id, nodes: { [id]: node(id, title) } };
}

export const isEmptyData = (raw: Record<string, unknown>) => !isObj(raw.nodes);

export const toJson = (m: MindMap) => m as unknown as Record<string, unknown>;

// ------------------------------------------------------------------ reading

/** child id -> parent id. */
export function parents(m: MindMap): Map<string, string> {
  const out = new Map<string, string>();
  for (const n of Object.values(m.nodes)) for (const k of n.kids) out.set(k, n.id);
  return out;
}

// ------------------------------------------------------------------ edits

const taken = (m: MindMap) => (id: string) => !!m.nodes[id];
export const put = (m: MindMap, ...changed: MNode[]): MindMap => {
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
