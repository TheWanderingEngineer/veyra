// Import from another browser (IMP-001..003): the replies of import.detect / import.run checked, and the report the
// user reads ("142 bookmarks, 3,210 history entries, 12 duplicates skipped"). Used by Settings → Import and the
// welcome page (ImportPanel.svelte). Contract: docs/bridge/import.md.

export interface SourceProfile {
  id: string;
  browser: string;
  browserName: string;
  name: string;
  bookmarks: boolean;
  history: boolean;
  engines: boolean;
}

export interface PartReport {
  found: number;
  added: number;
  duplicates: number;
  skipped: number;
  error: string;
}

export interface ImportReport {
  bookmarks: PartReport | null;
  history: PartReport | null;
  engines: PartReport | null;
  undo: string;
}

const isObj = (v: unknown): v is Record<string, unknown> => typeof v === 'object' && v !== null && !Array.isArray(v);
const str = (v: unknown): string => (typeof v === 'string' ? v : '');
const count = (v: unknown): number => (typeof v === 'number' && Number.isFinite(v) && v > 0 ? Math.floor(v) : 0);

export function parseProfiles(v: unknown): SourceProfile[] {
  if (!isObj(v) || !Array.isArray(v.profiles)) return [];
  const out: SourceProfile[] = [];
  for (const p of v.profiles) {
    if (!isObj(p) || !str(p.id) || !str(p.browserName)) continue;
    out.push({
      id: str(p.id),
      browser: str(p.browser),
      browserName: str(p.browserName),
      name: str(p.name),
      bookmarks: p.bookmarks === true,
      history: p.history === true,
      engines: p.engines === true,
    });
  }
  return out;
}

function parsePart(v: unknown): PartReport | null {
  if (!isObj(v)) return null;
  return { found: count(v.found), added: count(v.added), duplicates: count(v.duplicates), skipped: count(v.skipped), error: str(v.error) };
}

export function parseReport(v: unknown): ImportReport | null {
  if (!isObj(v)) return null;
  return { bookmarks: parsePart(v.bookmarks), history: parsePart(v.history), engines: parsePart(v.engines), undo: str(v.undo) };
}

/** "Chrome" when it is the browser's only profile, else "Chrome · Work". */
export function profileLabel(p: SourceProfile, all: readonly SourceProfile[]): string {
  const several = all.filter((x) => x.browser === p.browser).length > 1;
  return several && p.name ? `${p.browserName} · ${p.name}` : p.browserName;
}

const n = (x: number): string => x.toLocaleString('en-US');
const plural = (x: number, one: string, many: string): string => `${n(x)} ${x === 1 ? one : many}`;

/** The sentences of a finished import: what was added, what was skipped, what failed. */
export function reportText(r: ImportReport): { added: string; skipped: string; errors: string[] } {
  const parts: string[] = [];
  if (r.bookmarks && !r.bookmarks.error) parts.push(plural(r.bookmarks.added, 'bookmark', 'bookmarks'));
  if (r.history && !r.history.error) parts.push(plural(r.history.added, 'history entry', 'history entries'));
  if (r.engines && !r.engines.error) parts.push(plural(r.engines.added, 'search engine', 'search engines'));
  const dup = (r.bookmarks?.duplicates ?? 0) + (r.history?.duplicates ?? 0) + (r.engines?.duplicates ?? 0);
  const skipped = (r.bookmarks?.skipped ?? 0) + (r.history?.skipped ?? 0);
  const notes: string[] = [];
  if (dup) notes.push(plural(dup, 'duplicate', 'duplicates'));
  if (skipped) notes.push(plural(skipped, 'unsupported item', 'unsupported items'));
  const errors = [r.bookmarks?.error, r.history?.error, r.engines?.error].filter((e): e is string => !!e);
  return {
    added: parts.length ? `Imported ${joinAnd(parts)}.` : '',
    skipped: notes.length ? `${capital(joinAnd(notes))} skipped.` : '',
    errors,
  };
}

const capital = (s: string): string => s.charAt(0).toUpperCase() + s.slice(1);

function joinAnd(parts: string[]): string {
  if (parts.length < 2) return parts.join('');
  return `${parts.slice(0, -1).join(', ')} and ${parts[parts.length - 1]}`;
}
