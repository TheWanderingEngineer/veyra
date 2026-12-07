// Ghost tabs (TAB-017) and the undo notice (TAB-016): pure helpers for the tab menu, the hover card and the undo
// toast (lib/tabsPlus2.ts), unit tested in ui/tests/tabsplus2.test.mjs. The durations are the C++ list
// (app/core/tabs/ghost_tabs.h kGhostDurations) and the setting's choices (tabs.ghostDuration).

export interface GhostDuration {
  /** The setting's value. */
  id: string;
  minutes: number;
  label: string;
}

export const GHOST_DURATIONS: readonly GhostDuration[] = [
  { id: '30m', minutes: 30, label: '30 minutes' },
  { id: '1h', minutes: 60, label: '1 hour' },
  { id: '6h', minutes: 360, label: '6 hours' },
  { id: '12h', minutes: 720, label: '12 hours' },
  { id: '1d', minutes: 1440, label: '1 day' },
  { id: '3d', minutes: 4320, label: '3 days' },
  { id: '1w', minutes: 10080, label: '1 week' },
  { id: '1mo', minutes: 43200, label: '1 month' },
];

/** "in 5 minutes", "in about 3 hours", "in 2 days", "soon" (the hover card: when a ghost tab closes if unused). */
export function closesIn(closesAt: number, now: number): string {
  const min = Math.round((closesAt - now) / 60000);
  if (min < 2) return 'soon';
  if (min < 60) return `in ${min} minutes`;
  const h = Math.round(min / 60);
  if (h < 2) return 'in about an hour';
  if (h < 36) return `in about ${h} hours`;
  return `in ${Math.round(h / 24)} days`;
}

/** The hover card's line for a ghost tab; '' for other tabs. */
export function ghostLine(ghost: number | undefined, now: number): string {
  return ghost && ghost > 0 ? `Ghost tab · closes ${closesIn(ghost, now)} unless used` : '';
}

/** The "tabs.undo" event (docs/bridge/tabs-undo.md), checked; null if malformed. */
export interface UndoNotice {
  canUndo: boolean;
  text: string;
  label: string;
  toast: boolean;
  toastMs: number;
}

export function parseUndo(d: Record<string, unknown>): UndoNotice | null {
  if (typeof d.canUndo !== 'boolean') return null;
  const ms = Number(d.toastMs);
  return {
    canUndo: d.canUndo,
    text: typeof d.text === 'string' ? d.text.slice(0, 80) : '',
    label: typeof d.label === 'string' ? d.label.slice(0, 80) : '',
    toast: d.toast === true,
    toastMs: Number.isFinite(ms) && ms >= 1000 && ms <= 30000 ? ms : 8000,
  };
}
