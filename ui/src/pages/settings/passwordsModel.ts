// Pure part of the Passwords section's data layer (docs/bridge/passwords.md): reply parsers and the list helpers
// (grouping by site, search, health counts). No imports, so tests/passwords.test.mjs loads it as is. Every reply and
// event is untrusted input: anything malformed throws (whole replies) or is dropped (single list items).

export type VaultState = 'ok' | 'locked' | 'keystore' | 'unavailable';
export type Reauth = 'windows' | 'mac' | 'none';
export type CsvFormat = 'chrome' | 'firefox' | 'bitwarden' | '1password' | 'safari' | 'generic';

export interface Status {
  state: VaultState;
  count: number;
  neverCount: number;
  offerToSave: boolean;
  generatorLength: number;
  generatorSymbols: boolean;
  reauth: Reauth;
  reauthUntilMs: number;
  /** Settings › Passwords › "Ask again after": how long one confirmation counts (OSM-004). */
  reauthGraceMinutes: GraceMinutes;
}

export type GraceMinutes = 1 | 5 | 15;
export const GRACE_CHOICES: readonly GraceMinutes[] = [1, 5, 15];
export const GRACE_OPTIONS: readonly (readonly [GraceMinutes, string])[] = GRACE_CHOICES.map((m) => [m, `${m} min`] as const);

export interface Entry {
  id: string;
  origin: string;
  host: string;
  username: string;
  createdMs: number;
  modifiedMs: number;
  usedMs: number;
  timesUsed: number;
  hasNotes: boolean;
  weak: boolean;
  reused: boolean;
}

export interface Revealed {
  id: string;
  password: string;
  notes: string;
  history: { password: string; replacedMs: number }[];
}

export interface ImportResult {
  added: number;
  updated: number;
  skipped: number;
  failed: number;
  format: CsvFormat;
}

/** Limits of the bridge (passwords.add / passwords.update). */
export const URL_MAX = 2048;
export const USERNAME_MAX = 1024;
export const PASSWORD_MAX = 1024;
export const NOTES_MAX = 4096;
export const GEN_MIN = 8;
export const GEN_MAX = 64;

export const FORMAT_NAMES: Record<CsvFormat, string> = {
  chrome: 'Chrome',
  firefox: 'Firefox',
  bitwarden: 'Bitwarden',
  '1password': '1Password',
  safari: 'Safari',
  generic: 'CSV',
};

type Obj = Record<string, unknown>;
const isObj = (v: unknown): v is Obj => typeof v === 'object' && v !== null && !Array.isArray(v);
const count = (v: unknown): number => (typeof v === 'number' && Number.isSafeInteger(v) && v >= 0 ? v : 0);
const time = (v: unknown): number => (typeof v === 'number' && Number.isFinite(v) && v > 0 ? v : 0);
const ID = /^[0-9a-f]{32}$/;
export const isEntryId = (v: unknown): v is string => typeof v === 'string' && ID.test(v);

export function parseStatus(v: unknown): Status {
  if (!isObj(v) || (v.state !== 'ok' && v.state !== 'locked' && v.state !== 'keystore' && v.state !== 'unavailable')) {
    throw new Error('malformed passwords status');
  }
  const len = v.generatorLength;
  return {
    state: v.state,
    count: count(v.count),
    neverCount: count(v.neverCount),
    offerToSave: v.offerToSave !== false,
    generatorLength: typeof len === 'number' && Number.isInteger(len) && len >= GEN_MIN && len <= GEN_MAX ? len : 20,
    generatorSymbols: v.generatorSymbols !== false,
    reauth: v.reauth === 'windows' || v.reauth === 'mac' ? v.reauth : 'none',
    reauthUntilMs: time(v.reauthUntilMs),
    reauthGraceMinutes: v.reauthGraceMinutes === 1 || v.reauthGraceMinutes === 15 ? v.reauthGraceMinutes : 5,
  };
}

/** One Entry; null when it is not one (an http(s) origin, an id, a host). */
export function parseEntry(v: unknown): Entry | null {
  if (!isObj(v) || !isEntryId(v.id) || typeof v.origin !== 'string' || typeof v.host !== 'string') return null;
  if (!/^https?:\/\/[^/]+$/i.test(v.origin) || v.origin.length > URL_MAX || !v.host || v.host.length > 260) return null;
  return {
    id: v.id,
    origin: v.origin,
    host: v.host,
    username: typeof v.username === 'string' ? v.username.slice(0, USERNAME_MAX) : '',
    createdMs: time(v.createdMs),
    modifiedMs: time(v.modifiedMs),
    usedMs: time(v.usedMs),
    timesUsed: count(v.timesUsed),
    hasNotes: v.hasNotes === true,
    weak: v.weak === true,
    reused: v.reused === true,
  };
}

/** A reply that must be one Entry (add, update, undoDelete). */
export function parseEntryReply(v: unknown): Entry {
  const e = parseEntry(v);
  if (!e) throw new Error('malformed password entry');
  return e;
}

export function parseList(v: unknown): Entry[] {
  if (!isObj(v) || !Array.isArray(v.entries)) throw new Error('malformed passwords list');
  const out: Entry[] = [];
  const seen = new Set<string>();
  for (const raw of v.entries.slice(0, 100_000)) {
    const e = parseEntry(raw);
    if (e && !seen.has(e.id)) {
      seen.add(e.id);
      out.push(e);
    }
  }
  return out;
}

const secret = (v: unknown): v is string => typeof v === 'string' && v.length <= PASSWORD_MAX;

export function parseRevealed(v: unknown, id: string): Revealed {
  if (!isObj(v) || v.id !== id || !secret(v.password)) throw new Error('malformed reveal reply');
  const history = Array.isArray(v.history)
    ? v.history
        .filter((h): h is Obj => isObj(h) && secret(h.password) && h.password.length > 0)
        .slice(0, 50)
        .map((h) => ({ password: h.password as string, replacedMs: time(h.replacedMs) }))
    : [];
  return { id, password: v.password, notes: typeof v.notes === 'string' ? v.notes.slice(0, NOTES_MAX) : '', history };
}

export function parseNever(v: unknown): string[] {
  if (!isObj(v) || !Array.isArray(v.origins)) throw new Error('malformed never-saved list');
  return v.origins.filter((o): o is string => typeof o === 'string' && o.length > 0 && o.length <= URL_MAX).slice(0, 10_000);
}

/** `{cancelled: true}` of import / export. */
export const isCancelled = (v: unknown): boolean => isObj(v) && v.cancelled === true;

export function parseImport(v: unknown): ImportResult | null {
  if (isCancelled(v)) return null;
  if (!isObj(v) || typeof v.added !== 'number') throw new Error('malformed import reply');
  const f = v.format;
  return {
    added: count(v.added),
    updated: count(v.updated),
    skipped: count(v.skipped),
    failed: count(v.failed),
    format: typeof f === 'string' && f in FORMAT_NAMES ? (f as CsvFormat) : 'generic',
  };
}

/** The exported count, or null when the user cancelled. */
export function parseExport(v: unknown): number | null {
  if (isCancelled(v)) return null;
  if (!isObj(v) || v.ok !== true) throw new Error('malformed export reply');
  return count(v.count);
}

export function parseGenerated(v: unknown): string {
  if (!isObj(v) || typeof v.password !== 'string' || !/^[\x21-\x7e]{8,128}$/.test(v.password)) {
    throw new Error('malformed generated password');
  }
  return v.password;
}

/** Milliseconds until the browser clears the clipboard (copy / copyGenerated). */
export function parseCopy(v: unknown): number {
  if (!isObj(v) || v.ok !== true) throw new Error('malformed copy reply');
  const ms = v.clearMs;
  return typeof ms === 'number' && Number.isFinite(ms) && ms > 0 && ms <= 600_000 ? ms : 30_000;
}

export function parseCleared(v: unknown): number {
  if (!isObj(v) || typeof v.deleted !== 'number') throw new Error('malformed clearAll reply');
  return count(v.deleted);
}

// ------------------------------------------------------------------ list helpers

export interface SiteGroup {
  host: string;
  entries: Entry[];
}

/** The site's name for sorting: its host without "www.". */
const siteKey = (host: string) => host.toLowerCase().replace(/^www\./, '');

/** Entries grouped by host, sites in alphabetical order (without "www."), usernames in order within a site. */
export function groupBySite(entries: readonly Entry[]): SiteGroup[] {
  const map = new Map<string, Entry[]>();
  for (const e of entries) {
    const key = e.host.toLowerCase();
    const list = map.get(key);
    if (list) list.push(e);
    else map.set(key, [e]);
  }
  const groups = [...map.values()].map((list) => ({
    host: list[0]!.host,
    entries: list.sort((a, b) => a.username.localeCompare(b.username) || a.origin.localeCompare(b.origin)),
  }));
  return groups.sort((a, b) => siteKey(a.host).localeCompare(siteKey(b.host)) || a.host.localeCompare(b.host));
}

export type HealthFilter = 'all' | 'weak' | 'reused';

/** Entries whose host, origin or username holds every word of |query|, limited to the health filter. */
export function filterEntries(entries: readonly Entry[], query: string, filter: HealthFilter = 'all'): Entry[] {
  const words = query.toLowerCase().split(/\s+/).filter(Boolean);
  return entries.filter((e) => {
    if (filter === 'weak' && !e.weak) return false;
    if (filter === 'reused' && !e.reused) return false;
    if (!words.length) return true;
    const hay = `${e.host} ${e.origin} ${e.username}`.toLowerCase();
    return words.every((w) => hay.includes(w));
  });
}

export interface Health {
  weak: number;
  reused: number;
  /** Entries with at least one problem. */
  atRisk: number;
}

export function healthOf(entries: readonly Entry[]): Health {
  let weak = 0;
  let reused = 0;
  let atRisk = 0;
  for (const e of entries) {
    if (e.weak) weak++;
    if (e.reused) reused++;
    if (e.weak || e.reused) atRisk++;
  }
  return { weak, reused, atRisk };
}

/**
 * What the user typed as a site, as the URL passwords.add expects: "example.com" becomes "https://example.com".
 * Other schemes are left alone (the browser answers 400 for them).
 */
export function normalizeUrl(typed: string): string {
  const t = typed.trim();
  if (!t) return '';
  return /^[a-z][a-z0-9+.-]*:/i.test(t) && !/^[^:/]+:\d+(\/|$)/.test(t) ? t : `https://${t}`;
}

/** The bridge error code of a failed call (PageBridgeError, or the dev mock's errors), else 0. */
export function codeOf(e: unknown): number {
  const c = typeof e === 'object' && e !== null ? (e as { code?: unknown }).code : undefined;
  return typeof c === 'number' ? c : 0;
}

/** "Imported from a Chrome file: 12 added, 3 updated, 1 skipped." (the parts that are not 0). */
export function importSummary(r: ImportResult): string {
  const parts = [
    r.added && `${r.added} added`,
    r.updated && `${r.updated} updated`,
    r.skipped && `${r.skipped} skipped (already saved)`,
    r.failed && `${r.failed} could not be read`,
  ].filter(Boolean);
  const from = r.format === 'generic' ? 'a CSV file' : `a ${FORMAT_NAMES[r.format]} file`;
  return parts.length ? `Imported from ${from}: ${parts.join(', ')}.` : `Nothing to import in ${from}.`;
}
