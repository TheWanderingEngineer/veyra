// The board's schema check (WRK-002; a chunk loaded with the document, beside the bridge call: the page budget):
// any stored value becomes a valid board, never an exception. Unknown or broken parts are dropped; cards in no list
// go to the archive; text is cut to the limits. Schema versions: v1 (0.3.0) has no card.open, read as closed; v2 adds
// it (./board.ts). A newer version than this one is read the same way (unknown fields are dropped).
import { parseTone } from '../../lib/tones';
import { DUE, LIMITS, VERSION, newId, type Board, type Card, type Check, type Column, type Label } from './board';

const isObj = (v: unknown): v is Record<string, unknown> => typeof v === 'object' && v !== null && !Array.isArray(v);
const str = (v: unknown, max: number) => (typeof v === 'string' ? v.slice(0, max) : '');
const ID = /^[a-z0-9]{1,24}$/;

export function newBoard(): Board {
  const col = (title: string, color: string): Column => ({ id: newId(), title, color, wip: 0, collapsed: false, cards: [] });
  return { v: VERSION, columns: [col('To do', ''), col('Doing', 'blue'), col('Done', 'green')], cards: {}, labels: [], archive: [] };
}

/** True for a stored value with nothing in it (a document just created): the page starts a new board. */
export const isEmptyData = (raw: Record<string, unknown>) => !Array.isArray(raw.columns);

function parseCard(v: unknown, id: string): Card | null {
  if (!isObj(v)) return null;
  const checks: Check[] = [];
  if (Array.isArray(v.checks))
    for (const c of v.checks.slice(0, LIMITS.checks))
      if (isObj(c) && typeof c.id === 'string' && ID.test(c.id)) checks.push({ id: c.id, text: str(c.text, LIMITS.title), done: c.done === true });
  const prio = typeof v.prio === 'number' && Number.isInteger(v.prio) && v.prio >= 0 && v.prio <= 4 ? v.prio : 0;
  return {
    id,
    title: str(v.title, LIMITS.title),
    desc: str(v.desc, LIMITS.desc),
    color: parseTone(v.color),
    labels: Array.isArray(v.labels) ? [...new Set(v.labels.filter((l): l is string => typeof l === 'string' && ID.test(l)))].slice(0, LIMITS.labels) : [],
    due: typeof v.due === 'string' && DUE.test(v.due) ? v.due : '',
    prio,
    checks,
    // v2: the expanded checklist (v1 boards: closed).
    open: v.open === true && checks.length > 0,
    created: typeof v.created === 'number' && Number.isFinite(v.created) ? v.created : 0,
    ...(typeof v.col === 'string' && ID.test(v.col) ? { col: v.col } : {}),
  };
}

/** Any stored value -> a valid board. Unknown or broken parts are dropped; cards in no list go to the archive. */
export function parseBoard(raw: unknown): Board {
  if (!isObj(raw) || isEmptyData(raw)) return newBoard();
  const cardsIn = isObj(raw.cards) ? raw.cards : {};
  const cards: Record<string, Card> = {};
  for (const [id, v] of Object.entries(cardsIn).slice(0, LIMITS.cards)) {
    if (!ID.test(id)) continue;
    const c = parseCard(v, id);
    if (c) cards[id] = c;
  }
  const used = new Set<string>();
  const take = (list: unknown) =>
    (Array.isArray(list) ? list : []).filter((id): id is string => typeof id === 'string' && !!cards[id] && !used.has(id) && !!used.add(id));
  const columns: Column[] = [];
  const colIds = new Set<string>();
  for (const c of (raw.columns as unknown[]).slice(0, LIMITS.columns)) {
    if (!isObj(c) || typeof c.id !== 'string' || !ID.test(c.id) || colIds.has(c.id)) continue;
    colIds.add(c.id);
    const wip = typeof c.wip === 'number' && Number.isInteger(c.wip) && c.wip > 0 ? Math.min(c.wip, LIMITS.wip) : 0;
    columns.push({ id: c.id, title: str(c.title, LIMITS.title), color: parseTone(c.color), wip, collapsed: c.collapsed === true, cards: take(c.cards) });
  }
  const archive = take(raw.archive);
  for (const id of Object.keys(cards)) if (!used.has(id)) archive.push(id);
  const labels: Label[] = [];
  if (Array.isArray(raw.labels))
    for (const l of raw.labels.slice(0, LIMITS.labels))
      if (isObj(l) && typeof l.id === 'string' && ID.test(l.id) && !labels.some((x) => x.id === l.id))
        labels.push({ id: l.id, name: str(l.name, LIMITS.label), color: parseTone(l.color) || 'grey' });
  const known = new Set(labels.map((l) => l.id));
  for (const c of Object.values(cards)) if (c.labels.some((l) => !known.has(l))) cards[c.id] = { ...c, labels: c.labels.filter((l) => known.has(l)) };
  return { v: VERSION, columns, cards, labels, archive };
}
