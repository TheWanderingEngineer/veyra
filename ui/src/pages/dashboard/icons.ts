// Line icons of the Dashboard page's own controls (WRK-005); the widget kinds' icons are kinds.ts (lazy chunks only).
// The 24-unit grid of lib/icons.ts: stroke="currentColor", fill="none", 1.75 stroke (WIcon.svelte draws them).
// Only the icons of the first paint are here (the page's JS budget); the rest (icons-more.ts) join this table when a
// lazy part that uses them loads (the widgets' registry, the menus, sheets and dialogs import it).
const EAGER = {
  plus: ['M12 5v14', 'M5 12h14'],
  edit: ['M4.5 19.5l1-4 10-10 3 3-10 10z', 'M13.5 7.5l3 3'],
  done: ['M5 12.5l4.5 4.5L19 7.5'],
  refresh: ['M19.5 12a7.5 7.5 0 1 1-2.2-5.3', 'M19.5 4.5v4h-4'],
  offline: ['M3.5 3.5l17 17', 'M8.5 16a5 5 0 0 1 7 0', 'M5 12.5a10 10 0 0 1 4.5-2.5', 'M14.5 10a10 10 0 0 1 4.5 2.5', 'M2 9a15 15 0 0 1 4-2.6', 'M10.5 5.6A15 15 0 0 1 22 9', 'M12 19.5h.01'],
  more: ['M6 12h.01', 'M12 12h.01', 'M18 12h.01'],
} as const satisfies Record<string, readonly string[]>;

export type IconName = keyof typeof EAGER | keyof typeof import('./icons-more').MORE;
export const ICONS: Partial<Record<IconName, readonly string[]>> = { ...EAGER };
