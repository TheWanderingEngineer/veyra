// Day grouping and time labels for the history page (local time zone).

const dayFormat = new Intl.DateTimeFormat(undefined, { weekday: 'long', year: 'numeric', month: 'long', day: 'numeric' });
const timeFormat = new Intl.DateTimeFormat(undefined, { hour: '2-digit', minute: '2-digit' });

/** Key of the local calendar day (months 0-based; only used for grouping and element ids). */
export function dayKey(ms: number): string {
  const d = new Date(ms);
  return `${d.getFullYear()}-${d.getMonth()}-${d.getDate()}`;
}

/** "Today · Saturday, November 21, 2026", "Yesterday - ...", or the full date. */
export function dayLabel(ms: number, now = Date.now()): string {
  const key = dayKey(ms);
  const full = dayFormat.format(ms);
  if (key === dayKey(now)) return `Today · ${full}`;
  const n = new Date(now);
  if (key === dayKey(new Date(n.getFullYear(), n.getMonth(), n.getDate() - 1).getTime())) return `Yesterday · ${full}`;
  return full;
}

export const timeLabel = (ms: number): string => timeFormat.format(ms);

/** Presets of the "Delete browsing history" dialog. ms null: everything. */
export const RANGES: { id: string; label: string; ms: number | null }[] = [
  { id: 'hour', label: 'Last hour', ms: 3_600_000 },
  { id: 'day', label: 'Last 24 hours', ms: 86_400_000 },
  { id: 'week', label: 'Last 7 days', ms: 7 * 86_400_000 },
  { id: 'month', label: 'Last 4 weeks', ms: 28 * 86_400_000 },
  { id: 'all', label: 'All time', ms: null },
];
