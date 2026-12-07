// Intent search (UI-023): "make text bigger", "stop sites tracking me", "الوضع الليلي" -> the best settings rows and
// browser actions. On-device and instant: every target is a small document (label, keywords, text) indexed by
// concepts (folded, stemmed words, synonyms merged: ./text.ts, ./lexicon.ts). A query scores each document by how
// much of the query it covers (rare words weigh more, a word in the label more than one in the keywords), with
// typo-tolerant and prefix matches counting a little less; curated phrases (lexicon INTENTS) add a strong boost.
// Used by veyra://settings/ (search box) and the command palette. Pure: unit tested (ui/tests/intent.test.mjs).
import { INTENTS, LABELS, PHRASES, STOPWORDS, SYNONYMS } from './lexicon';
import { fold, stem, within1, words } from './text';

/** Something search can lead to: "setting:<row or section id>" or "cmd:<command id>". */
export interface Doc {
  target: string;
  label: string;
  /** Where it lives (section title, command category). */
  detail: string;
  keywords: string;
  text: string;
}

export interface Hit {
  target: string;
  label: string;
  detail: string;
  score: number;
}

const SYN = new Map<string, string>();
for (const group of SYNONYMS) {
  const head = stem(group[0]!);
  for (const w of group) {
    for (const part of words(w)) {
      const s = stem(part);
      if (!SYN.has(s)) SYN.set(s, head);
    }
  }
}

const FOLDED_PHRASES = PHRASES.map(([from, to]) => [fold(from), to] as const);

/** The concepts of a text: phrases joined, stop words dropped, words stemmed, synonyms merged. */
export function concepts(text: string): string[] {
  let t = ` ${fold(text)} `;
  for (const [from, to] of FOLDED_PHRASES) t = t.split(from).join(` ${to} `);
  const out: string[] = [];
  for (const w of words(t)) {
    if (STOPWORDS.has(w)) continue;
    const s = stem(w);
    if (STOPWORDS.has(s)) continue;
    out.push(SYN.get(s) ?? s);
  }
  return out;
}

const FIELD = { label: 1, keywords: 0.8, text: 0.6 };
const NEAR = 0.75; // A prefix or one-typo match.
const MIN_SCORE = 0.45;
/** A hit must reach this share of the best hit's score. */
const RELATIVE_MIN = 0.25;

interface Entry {
  doc: Doc;
  terms: Map<string, number>;
}

export interface Index {
  entries: Entry[];
  byTarget: Map<string, Entry>;
  df: Map<string, number>;
  vocab: string[];
  intents: { concepts: string[]; targets: string[] }[];
}

export function buildIndex(docs: Doc[]): Index {
  const entries: Entry[] = [];
  const df = new Map<string, number>();
  const byTarget = new Map<string, Entry>();
  for (const doc of docs) {
    if (byTarget.has(doc.target)) continue;
    const terms = new Map<string, number>();
    const add = (text: string, weight: number) => {
      for (const c of concepts(text)) terms.set(c, Math.max(terms.get(c) ?? 0, weight));
    };
    add(doc.text, FIELD.text);
    add(doc.detail, FIELD.text);
    add(doc.keywords, FIELD.keywords);
    add(doc.label, FIELD.label);
    for (const c of terms.keys()) df.set(c, (df.get(c) ?? 0) + 1);
    const entry = { doc, terms };
    entries.push(entry);
    byTarget.set(doc.target, entry);
  }
  const intents = INTENTS.flatMap((i) =>
    i.q.map((q) => ({ concepts: [...new Set(concepts(q))], targets: i.t.filter((t) => byTarget.has(t)) })),
  ).filter((i) => i.concepts.length && i.targets.length);
  return { entries, byTarget, df, vocab: [...df.keys()], intents };
}

/** Best targets for |query|, highest score first (at most |limit|). */
export function searchIntents(index: Index, query: string, limit = 8): Hit[] {
  const q = [...new Set(concepts(query))];
  if (!q.length || !index.entries.length) return [];
  const n = index.entries.length;
  // Each query concept: its weight (rarer = heavier), and the nearby vocabulary (prefix or one typo).
  const parts = q.map((c) => {
    const near = new Set<string>();
    if (c.length >= 3) {
      for (const v of index.vocab) {
        if (v === c) continue;
        if ((c.length >= 4 && v.startsWith(c)) || (v.length >= 4 && c.startsWith(v)) || (c.length >= 4 && v.length >= 4 && within1(c, v))) {
          near.add(v);
        }
      }
    }
    const df = index.df.get(c) ?? 0;
    const known = df > 0 || near.size > 0;
    // Words nothing knows count less (a stray word lowers the score without sinking it).
    const weight = known ? Math.log((n + 1) / (df + 1)) + 0.5 : 0.6;
    return { c, near, weight };
  });
  const total = parts.reduce((s, p) => s + p.weight, 0);
  const scores = new Map<Entry, number>();
  for (const e of index.entries) {
    let got = 0;
    for (const p of parts) {
      let best = e.terms.get(p.c) ?? 0;
      if (best < FIELD.label) for (const v of p.near) best = Math.max(best, (e.terms.get(v) ?? 0) * NEAR);
      got += p.weight * best;
    }
    if (got > 0) scores.set(e, got / total);
  }
  // Curated phrases: all of the phrase's concepts are in the query.
  const qs = new Set(q);
  for (const intent of index.intents) {
    if (!intent.concepts.every((c) => qs.has(c))) continue;
    const boost = 1 + intent.concepts.length / 10 + intent.concepts.length / q.length / 2;
    intent.targets.forEach((t, i) => {
      const e = index.byTarget.get(t)!;
      // The phrase's first target first.
      scores.set(e, Math.max(scores.get(e) ?? 0, 0) + boost - i * 0.05);
    });
  }
  // Hits far below the best one are noise next to it ("hardware": the other System rows), not matches.
  const top = Math.max(0, ...scores.values());
  return [...scores]
    .filter(([, s]) => s >= MIN_SCORE && s >= top * RELATIVE_MIN)
    .sort((a, b) => b[1] - a[1] || a[0].doc.label.length - b[0].doc.label.length)
    .slice(0, limit)
    .map(([e, score]) => ({ target: e.doc.target, label: e.doc.label, detail: e.doc.detail, score }));
}

// ------------------------------------------------------------------ documents from the app's own metadata

interface SectionLike {
  id: string;
  title: string;
  description: string;
  entries?: { id: string; text: string }[];
}

/** Every settings row with a search entry (sections.ts), or the section itself when it has none. */
export function sectionDocs(sections: readonly SectionLike[]): Doc[] {
  return sections.flatMap((s) => {
    const entries = s.entries?.length ? s.entries : [{ id: s.id, text: '' }];
    return entries.map((e) => ({
      target: `setting:${e.id}`,
      label: LABELS[e.id] ?? (entries.length === 1 ? s.title : labelFrom(e.text, s.title)),
      detail: s.title,
      keywords: e.text,
      text: `${s.title} ${s.description}`,
    }));
  });
}

/** A label for a row nobody named yet: its section and the first words of its search text. */
function labelFrom(text: string, section: string): string {
  const head = text.split(/\s+/).slice(0, 3).join(' ');
  return head ? `${section}: ${head}` : section;
}

/** Palette commands (the command registry, palette.list) or the Settings page's own actions. */
export function commandDocs(commands: readonly { id: string; title: string; category: string; keywords: string }[]): Doc[] {
  return commands.map((c) => ({ target: `cmd:${c.id}`, label: c.title, detail: c.category, keywords: c.keywords, text: '' }));
}
