// Minimal original stroke icons on a 24-unit grid (straight edges to match the Fold mark).
// Placeholder until the icon-set ADR (UI-004) picks Lucide or Phosphor. Rendered with
// stroke="currentColor", fill="none", 1.75 stroke width (see .icon in app.css).
export const ICONS = {
  back: ['M19 12H5', 'M11 18l-6-6 6-6'],
  forward: ['M5 12h14', 'M13 6l6 6-6 6'],
  reload: ['M20 12a8 8 0 1 1-2.34-5.66L20 8.5', 'M20 3.5v5h-5'],
  stop: ['M6.5 6.5l11 11', 'M17.5 6.5l-11 11'],
  close: ['M7.5 7.5l9 9', 'M16.5 7.5l-9 9'],
  plus: ['M12 5v14', 'M5 12h14'],
  lock: ['M7 11h10a2 2 0 0 1 2 2v5a2 2 0 0 1-2 2H7a2 2 0 0 1-2-2v-5a2 2 0 0 1 2-2z', 'M8.5 11V8a3.5 3.5 0 0 1 7 0v3'],
  info: ['M12 3.5a8.5 8.5 0 1 0 0 17a8.5 8.5 0 1 0 0-17z', 'M12 11v5', 'M12 7.75h.01'],
  search: ['M11 5a6 6 0 1 0 0 12a6 6 0 1 0 0-12z', 'M15.5 15.5L20 20'],
  ambient: ['M4 10v4', 'M8 7v10', 'M12 4v16', 'M16 8v8', 'M20 11v2'],
  puzzle: ['M5.5 8.5H9a2 2 0 0 1 4 0h3.5V12a2 2 0 0 1 0 4v3.5h-11z'],
  settings: ['M4 7h9', 'M17 7h3', 'M4 17h3', 'M11 17h9', 'M15 4.5v5', 'M9 14.5v5'],
  // Tab audio (TAB-004/005): speaker, and speaker with a cross when muted.
  volume: ['M4 9.5h3.5L12 6v12l-4.5-3.5H4z', 'M15.5 9.5a3.5 3.5 0 0 1 0 5', 'M18 7a7 7 0 0 1 0 10'],
  muted: ['M4 9.5h3.5L12 6v12l-4.5-3.5H4z', 'M16 10l4 4', 'M20 10l-4 4'],
  chevron: ['M9 6l6 6-6 6'],
} as const satisfies Record<string, readonly string[]>;

export type IconName = keyof typeof ICONS;
