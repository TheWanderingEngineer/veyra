// The live background library's search and filters (NTP-006): pure functions over the catalog, no imports at run
// time and no side effects, so tests can load it on its own (tests/newtab-library.test.mjs).
//
// Search: every word typed must match a word of the clip's name, its tags or its collection's name (any order). A
// word matches exactly, as a prefix ("cof" -> coffee), as a plural or "-y" form of a shorter word ("cats" -> cat,
// "rainy" -> rain), or with one typo (from 4 letters on; two from 6 on: "fireplcae", "snwo"), but only when no clip has that
// word as typed ("nier" finds the NieR clip, not a pier through a typo). Name words count more
// than tags, tags more than the collection; the whole query inside the name counts most. Results keep the catalog
// order among equal scores (best first within a collection).
import type { LiveCollection, LiveItem } from './parse';

/** 'all', 'downloaded' (the clips on this device), 'favorites' (NTP-010, on this device or not) or a collection id. */
export type LibraryFilter = string;

export interface LibrarySection {
  /** Collection id, 'results' (a search over everything), 'downloaded' or 'favorites'. */
  id: string;
  name: string;
  description: string;
  items: LiveItem[];
}

/** Lowercase words of |text|: accents removed, anything but letters and digits splits. */
export function words(text: string): string[] {
  return text
    .normalize('NFKD')
    .replace(/[̀-ͯ]/g, '')
    .toLowerCase()
    .split(/[^a-z0-9]+/)
    .filter(Boolean);
}

/** Optimal string alignment distance (insertions, deletions, substitutions, swaps of neighbors), capped at |max|+1. */
export function editDistance(a: string, b: string, max = 2): number {
  if (Math.abs(a.length - b.length) > max) return max + 1;
  let prev2: number[] = [];
  let prev = Array.from({ length: b.length + 1 }, (_, j) => j);
  for (let i = 1; i <= a.length; i++) {
    const cur = [i];
    let best = i;
    for (let j = 1; j <= b.length; j++) {
      const cost = a[i - 1] === b[j - 1] ? 0 : 1;
      let d = Math.min(prev[j] + 1, cur[j - 1] + 1, prev[j - 1] + cost);
      if (i > 1 && j > 1 && a[i - 1] === b[j - 2] && a[i - 2] === b[j - 1]) d = Math.min(d, prev2[j - 2] + 1);
      cur.push(d);
      best = Math.min(best, d);
    }
    if (best > max) return max + 1;
    prev2 = prev;
    prev = cur;
  }
  return prev[b.length];
}

// Word pairs repeat a lot (tags are shared by many clips, and each keystroke asks again): remembered, bounded.
const memo = new Map<string, number>();
function memoScore(q: string, w: string): number {
  const key = q + ' ' + w;
  let v = memo.get(key);
  if (v === undefined) {
    if (memo.size > 20000) memo.clear();
    v = wordScore(q, w);
    memo.set(key, v);
  }
  return v;
}

/** How well one typed word matches one word of a clip: 0 (not at all) .. 10 (the same word). */
export function wordScore(q: string, w: string): number {
  if (!q || !w) return 0;
  if (w === q) return 10;
  if (w.startsWith(q)) return 8;
  // "cats" -> cat, "rainy" -> rain, "foxes" -> fox.
  if (w.length >= 3 && q.startsWith(w) && q.length - w.length <= 2) return 6;
  if (q.length < 4) return 0;
  const tolerance = q.length >= 6 ? 2 : 1;
  // A typo in a word being typed: compare with the start of the word, and with the whole word.
  const head = w.slice(0, q.length);
  if (editDistance(q, head, tolerance) <= tolerance || editDistance(q, w, tolerance) <= tolerance) return 4;
  return 0;
}

const NAME = 3;
const TAG = 2;
const COLLECTION = 1;

// The words of each clip, made once per catalog item (items are replaced, not changed, when their state changes).
interface ClipWords {
  name: string[];
  joined: string;
  tags: string[];
  collection: string[];
  collectionName: string;
}
const cache = new WeakMap<LiveItem, ClipWords>();
function clipWords(item: LiveItem, collectionName: string): ClipWords {
  let w = cache.get(item);
  if (!w || w.collectionName !== collectionName) {
    const name = words(item.name);
    w = { name, joined: name.join(' '), tags: words(item.tags), collection: words(collectionName), collectionName };
    cache.set(item, w);
  }
  return w;
}

/**
 * The words of |q| that some clip matches without a typo: for those, typos do not count (a typo match is a guess,
 * only made when nothing matches the word as typed).
 */
export function typedWords(items: readonly LiveItem[], collections: readonly LiveCollection[], q: string[]): Set<string> {
  const names = new Map(collections.map((c) => [c.id, c.name]));
  const out = new Set<string>();
  for (const word of q) {
    if (word.length < 4) continue; // no typos below 4 letters anyway
    for (const item of items) {
      const w = clipWords(item, names.get(item.collection) ?? '');
      const lists = [w.name, w.tags, w.collection];
      if (lists.some((list) => list.some((x) => memoScore(word, x) > 4))) {
        out.add(word);
        break;
      }
    }
  }
  return out;
}

/**
 * Score of |item| for |query| (0: no match). An empty query matches everything with score 1. |exact|: query words
 * whose typo matches do not count (typedWords).
 */
export function scoreClip(item: LiveItem, query: string | string[], collectionName = '', exact?: ReadonlySet<string>): number {
  const q = typeof query === 'string' ? words(query) : query;
  if (!q.length) return 1;
  const w = clipWords(item, collectionName);
  const fields: [string[], number][] = [
    [w.name, NAME],
    [w.tags, TAG],
    [w.collection, COLLECTION],
  ];
  let total = 0;
  for (const word of q) {
    let best = 0;
    const typo = !exact?.has(word);
    for (const [list, weight] of fields) {
      for (const x of list) {
        const v = memoScore(word, x);
        if (v > 4 || typo) best = Math.max(best, v * weight);
      }
    }
    if (!best) return 0;
    total += best;
  }
  // The whole query inside the name ("rainy win" in "Cat at a rainy window").
  if (q.length > 1 && w.joined.includes(q.join(' '))) total += 15;
  return total;
}

/** The clips that match |query| within |filter|, best first (catalog order among equals). */
export function filterClips(
  items: readonly LiveItem[],
  collections: readonly LiveCollection[],
  query: string,
  filter: LibraryFilter,
  favorites: ReadonlySet<string> = new Set(),
): LiveItem[] {
  const names = new Map(collections.map((c) => [c.id, c.name]));
  const q = words(query);
  const exact = typedWords(items, collections, q);
  const scored: { item: LiveItem; score: number; index: number }[] = [];
  items.forEach((item, index) => {
    if (
      filter === 'downloaded'
        ? !item.video
        : filter === 'favorites'
          ? !favorites.has(item.id)
          : filter !== 'all' && item.collection !== filter
    ) {
      return;
    }
    const score = scoreClip(item, q, names.get(item.collection) ?? '', exact);
    if (score > 0) scored.push({ item, score, index });
  });
  scored.sort((a, b) => b.score - a.score || a.index - b.index);
  return scored.map((x) => x.item);
}

/** Matches of |query| per filter, for the counts next to "All", "Downloaded", "Favorites" and each collection. */
export function countClips(
  items: readonly LiveItem[],
  collections: readonly LiveCollection[],
  query: string,
  favorites: ReadonlySet<string> = new Set(),
): Record<string, number> {
  const names = new Map(collections.map((c) => [c.id, c.name]));
  const q = words(query);
  const exact = typedWords(items, collections, q);
  const counts: Record<string, number> = { all: 0, downloaded: 0, favorites: 0 };
  for (const c of collections) counts[c.id] = 0;
  for (const item of items) {
    if (!scoreClip(item, q, names.get(item.collection) ?? '', exact)) continue;
    counts.all++;
    if (item.video) counts.downloaded++;
    if (favorites.has(item.id)) counts.favorites++;
    if (item.collection in counts) counts[item.collection]++;
  }
  return counts;
}

/**
 * What the grid shows: with "All" and no search, one section per collection (display order; empty ones left out;
 * clips of an unknown collection last, under "More"); otherwise one section with the ranked matches.
 */
export function librarySections(
  items: readonly LiveItem[],
  collections: readonly LiveCollection[],
  query: string,
  filter: LibraryFilter,
  favorites: ReadonlySet<string> = new Set(),
): LibrarySection[] {
  const matches = filterClips(items, collections, query, filter, favorites);
  if (filter === 'all' && !words(query).length) {
    const out: LibrarySection[] = [];
    const known = new Set(collections.map((c) => c.id));
    for (const c of collections) {
      const list = matches.filter((x) => x.collection === c.id);
      if (list.length) out.push({ id: c.id, name: c.name, description: c.description, items: list });
    }
    const rest = matches.filter((x) => !known.has(x.collection));
    if (rest.length) out.push({ id: 'more', name: 'More', description: '', items: rest });
    return out;
  }
  const c = collections.find((x) => x.id === filter);
  if (c) return [{ id: c.id, name: c.name, description: c.description, items: matches }];
  if (filter === 'downloaded') {
    return [{ id: 'downloaded', name: 'Downloaded', description: 'On this device', items: matches }];
  }
  if (filter === 'favorites') {
    return [{ id: 'favorites', name: 'Favorites', description: 'Downloaded or not', items: matches }];
  }
  return [{ id: 'results', name: 'Results', description: '', items: matches }];
}

/**
 * Keyboard moves in the grid: the index reached from |from| by an arrow key, given each card's column (from the
 * layout). Left and right follow the reading direction (|rtl| swaps them) and wrap across rows; up and down keep the
 * column (the nearest one in a shorter row), across section breaks too. Home and End: first and last card.
 */
export function moveInGrid(columns: readonly number[], from: number, key: string, rtl = false): number {
  const n = columns.length;
  if (!n) return -1;
  const at = Math.max(0, Math.min(n - 1, from));
  const k = rtl && (key === 'ArrowLeft' || key === 'ArrowRight') ? (key === 'ArrowLeft' ? 'ArrowRight' : 'ArrowLeft') : key;
  if (k === 'Home') return 0;
  if (k === 'End') return n - 1;
  if (k === 'ArrowRight') return Math.min(n - 1, at + 1);
  if (k === 'ArrowLeft') return Math.max(0, at - 1);
  // Rows: a new row starts where the column does not grow.
  const row: number[] = [];
  let r = 0;
  for (let i = 0; i < n; i++) {
    if (i > 0 && columns[i] <= columns[i - 1]) r++;
    row.push(r);
  }
  const target = k === 'ArrowDown' ? row[at] + 1 : k === 'ArrowUp' ? row[at] - 1 : -1;
  if (target < 0 || target > row[n - 1]) return at;
  let best = -1;
  for (let i = 0; i < n; i++) {
    if (row[i] !== target) continue;
    if (best < 0 || Math.abs(columns[i] - columns[at]) < Math.abs(columns[best] - columns[at])) best = i;
  }
  return best < 0 ? at : best;
}
