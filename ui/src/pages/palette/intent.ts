// Intent search in the command palette (UI-023, KEY-003), a lazy chunk the palette loads when it opens (page JS
// budget): every settings row of veyra://settings/ (pages/settings/sections.ts) as a "Settings: …" row, and the
// best matches for plain-language queries ("make text bigger", "أين التنزيلات") moved to the top of the results.
// The engine is src/lib/intent/ (shared with the Settings search box).
import { fuzzyScore } from '../../lib/fuzzy';
import { buildIndex, commandDocs, searchIntents, sectionDocs, type Index } from '../../lib/intent/engine';
import { SECTIONS } from '../settings/sections';
import { bridge, type Listing, type Prefix, type Row } from './model';

const docs = sectionDocs(SECTIONS);

/** Every settings row, opened with palette.openSettings (veyra://settings/#<row>: it scrolls there and flashes). */
export const settings: Row[] = docs.map((d) => {
  const id = d.target.slice(8);
  return {
    key: d.target,
    kind: 'setting' as const,
    title: `Settings: ${d.label}`,
    detail: d.detail === d.label ? 'Settings' : `Settings · ${d.detail}`,
    keys: [],
    extra: d.keywords,
    boost: -2,
    act: () => bridge.call('palette.openSettings', { section: id }),
  };
});

let built: { listing: Listing; index: Index } | null = null;
const indexFor = (listing: Listing) => {
  if (built?.listing !== listing) {
    const commands = listing.commands.filter((c) => c.palette && c.id !== 'palette.open');
    built = { listing, index: buildIndex([...docs, ...commandDocs(commands)]) };
  }
  return built.index;
};

const STRONG = 0.6; // Only confident matches move up.

/**
 * |out| (the fuzzy-ranked rows) with the intent matches for |q| first: after the top row when that row's title
 * already matches the query well (a typed command name stays first), else at the very top.
 */
export function withIntents(out: Row[], rows: Row[], listing: Listing, prefix: Prefix, q: string): Row[] {
  if (prefix !== '' && prefix !== '>' && prefix !== '/') return out;
  const byKey = new Map(rows.map((r) => [r.key, r]));
  const found = searchIntents(indexFor(listing), q, 6)
    .filter((h) => h.score >= STRONG && (prefix === '' || h.target.startsWith(prefix === '>' ? 'cmd:' : 'setting:')))
    .map((h) => byKey.get(h.target))
    .filter((r): r is Row => !!r);
  if (!found.length) return out;
  const keep = out[0] && out[0].kind !== 'info' && fuzzyScore(q, out[0].title) >= 700 ? [out[0]] : [];
  const seen = new Set<string>();
  return [...keep, ...found, ...out].filter((r) => !seen.has(r.key) && !!seen.add(r.key)).slice(0, 60);
}
