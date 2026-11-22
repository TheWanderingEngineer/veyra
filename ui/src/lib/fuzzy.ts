// Fuzzy matching and ranking for the command palette (KEY-003) and, later, the omnibox's command mode (OMN-011).
// Small on purpose; the scoring rules are covered by tests/fuzzy.test.mjs (`npm test`).
//
// Score of a query against one text (case-insensitive), highest first:
//   exact match 1000 > prefix 900 > substring at a word start 700 > other substring 500
//   > in-order subsequence 100..400 (word starts and consecutive letters count more, gaps less)
//   > no match (-1).
// A query with several words matches when every word matches (in any order); its score is the weakest word's.
// Shorter texts win ties within a rule (the closer the match covers the text, the better).

export const NO_MATCH = -1;

const isBoundary = (text: string, i: number): boolean => {
  if (i === 0) return true;
  const prev = text[i - 1];
  return prev === ' ' || prev === '-' || prev === '_' || prev === '.' || prev === '/' || prev === ':' || prev === '@';
};

/** True if word[from..] appears in order in text[start..]. */
function isSubsequence(word: string, from: number, text: string, start: number): boolean {
  let ti = start;
  for (let wi = from; wi < word.length; wi++) {
    ti = text.indexOf(word[wi], ti) + 1;
    if (ti === 0) return false;
  }
  return true;
}

/** Score of a single word (no spaces) against |text|. Both are already lowercase. */
function scoreWord(word: string, text: string): number {
  if (text === word) return 1000;
  const lengthPenalty = Math.min(99, text.length - word.length);
  if (text.startsWith(word)) return 900 - lengthPenalty;
  // First substring hit at a word start, else the first one anywhere.
  const first = text.indexOf(word);
  let at = first;
  while (at > 0 && !isBoundary(text, at)) at = text.indexOf(word, at + 1);
  if (at > 0) return 700 - lengthPenalty;
  if (first >= 0) return 500 - lengthPenalty;
  // Subsequence: every letter in order.
  let score = 100;
  let ti = 0;
  let prevMatch = -2;
  for (let wi = 0; wi < word.length; wi++) {
    const ch = word[wi];
    const next = text.indexOf(ch, ti);
    if (next < 0) return NO_MATCH;
    // Keep consecutive letters together; otherwise prefer the next word start for this letter, as long as the
    // rest of the word still fits after it.
    let found = next;
    if (next !== prevMatch + 1) {
      for (let j = next; j < text.length; j++) {
        if (text[j] === ch && isBoundary(text, j)) {
          if (isSubsequence(word, wi + 1, text, j + 1)) found = j;
          break;
        }
      }
    }
    if (isBoundary(text, found)) score += 30;
    if (found === prevMatch + 1) score += 15;
    score -= Math.min(10, found - ti);
    prevMatch = found;
    ti = found + 1;
  }
  return Math.max(1, Math.min(400, score - Math.floor(lengthPenalty / 4)));
}

/** How well |query| matches |text|: NO_MATCH (-1), 0 for an empty query, else 1..1000. */
export function fuzzyScore(query: string, text: string): number {
  const q = query.trim().toLowerCase();
  if (!q) return 0;
  const t = text.toLowerCase();
  if (t === q) return 1000;
  const words = q.split(/\s+/);
  if (words.length === 1) return scoreWord(q, t);
  // The whole query as one phrase counts first ("new tab" in "Open new tab").
  const phrase = t.indexOf(q);
  if (phrase >= 0) return (t.startsWith(q) ? 900 : 700) - Math.min(99, t.length - q.length);
  let weakest = Infinity;
  for (const w of words) {
    const s = scoreWord(w, t);
    if (s === NO_MATCH) return NO_MATCH;
    weakest = Math.min(weakest, s);
  }
  // Below a phrase hit of the same strength.
  return Math.max(1, weakest - 50);
}

export interface RankField {
  text: string;
  /** Multiplier for this field's score (title 1, URL or keywords less). */
  weight: number;
}

/**
 * Items that match |query|, best first. An item's score is its best field (score × weight) plus |boost(item)|;
 * equal scores keep the input order. An empty query keeps every item, ordered by boost only.
 */
export function rank<T>(items: readonly T[], query: string, fields: (item: T) => RankField[], boost: (item: T) => number = () => 0): T[] {
  const scored: { item: T; score: number; index: number }[] = [];
  items.forEach((item, index) => {
    let best = query.trim() ? NO_MATCH : 0;
    for (const f of fields(item)) {
      const s = fuzzyScore(query, f.text);
      if (s !== NO_MATCH) best = Math.max(best, s * f.weight);
    }
    if (best !== NO_MATCH) scored.push({ item, score: best + boost(item), index });
  });
  scored.sort((a, b) => b.score - a.score || a.index - b.index);
  return scored.map((s) => s.item);
}
