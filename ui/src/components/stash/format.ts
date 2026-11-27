// Formatting shared by the Stash popover (sidebar, lazy chunk), the vault page and the settings section: sizes,
// countdowns ("Deletes in 52m", VAULT_SPEC §12.3), lifetimes and short dates (sizes: ./bytes.ts, re-exported). Pure:
// tests/stash.test.mjs and tests/vault.test.mjs. Nothing here is in the sidebar's startup bundle.

export { bytes } from './bytes';

const MIN = 60_000;
const HOUR = 60 * MIN;
const DAY = 24 * HOUR;

/**
 * The Stash countdown (VAULT_SPEC §12.3): under a minute "Deleting…", under an hour "Deletes in 52m", under a day
 * "Deletes in 5h", else "Deletes in 3d". |soon|: under an hour (shown in --warning). Both times are server times
 * (expiresMs from the item, nowMs from the reply, advanced by the page's monotonic clock).
 */
export function deletesIn(expiresMs: number, nowMs: number): { text: string; soon: boolean; gone: boolean } {
  const left = expiresMs - nowMs;
  if (left < MIN) return { text: 'Deleting…', soon: true, gone: left <= 0 };
  if (left < HOUR) return { text: `Deletes in ${Math.floor(left / MIN)}m`, soon: true, gone: false };
  if (left < DAY) return { text: `Deletes in ${Math.floor(left / HOUR)}h`, soon: false, gone: false };
  return { text: `Deletes in ${Math.floor(left / DAY)}d`, soon: false, gone: false };
}

/** Trash: "Deletes in 12 days" / "Deletes tomorrow" / "Deletes today". */
export function purgeIn(purgeMs: number, nowMs: number): string {
  const days = Math.floor((purgeMs - nowMs) / DAY);
  if (days >= 2) return `Deletes in ${days} days`;
  return days === 1 ? 'Deletes tomorrow' : 'Deletes today';
}

/** A Stash lifetime in words: "1 hour", "24 hours", "7 days", "90 minutes", "36 hours". */
export function ttlLabel(seconds: number): string {
  const s = Math.max(0, Math.round(seconds));
  const plural = (n: number, w: string) => `${n} ${w}${n === 1 ? '' : 's'}`;
  if (s % 86400 === 0 && s >= 2 * 86400) return plural(s / 86400, 'day');
  if (s % 3600 === 0) return plural(s / 3600, 'hour');
  return plural(Math.round(s / 60), 'minute');
}

/** Short form for the popover header: "24 h", "7 d", "1 h", "90 min". */
export function ttlShort(seconds: number): string {
  const s = Math.max(0, Math.round(seconds));
  if (s % 86400 === 0 && s >= 2 * 86400) return `${s / 86400} d`;
  if (s % 3600 === 0) return `${s / 3600} h`;
  return `${Math.round(s / 60)} min`;
}

/** "just now", "5 min ago", "3 h ago", "2 days ago", then the date. */
export function ago(ms: number, nowMs: number): string {
  const d = nowMs - ms;
  if (d < MIN) return 'just now';
  if (d < HOUR) return `${Math.floor(d / MIN)} min ago`;
  if (d < DAY) return `${Math.floor(d / HOUR)} h ago`;
  if (d < 7 * DAY) {
    const n = Math.floor(d / DAY);
    return n === 1 ? 'yesterday' : `${n} days ago`;
  }
  return shortDate(ms, nowMs);
}

const timeFmt = new Intl.DateTimeFormat(undefined, { hour: '2-digit', minute: '2-digit' });
const dayFmt = new Intl.DateTimeFormat(undefined, { month: 'short', day: 'numeric' });
const yearFmt = new Intl.DateTimeFormat(undefined, { year: 'numeric', month: 'short', day: 'numeric' });
const fullFmt = new Intl.DateTimeFormat(undefined, { dateStyle: 'long', timeStyle: 'short' });

const sameDay = (a: number, b: number) => new Date(a).toDateString() === new Date(b).toDateString();

/** The Stash meta line's time: "14:02" today, "Nov 26" this year, else "Nov 26, 2025". */
export function shortDate(ms: number, nowMs: number): string {
  if (sameDay(ms, nowMs)) return timeFmt.format(ms);
  return new Date(ms).getFullYear() === new Date(nowMs).getFullYear() ? dayFmt.format(ms) : yearFmt.format(ms);
}

/** Properties: "November 26, 2026 at 14:02". */
export const fullDate = (ms: number): string => (ms > 0 ? fullFmt.format(ms) : 'Unknown');
