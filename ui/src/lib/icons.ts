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
  // The first path is the speaker body (TabList fills it).
  volume: ['M3.5 10v4a1 1 0 0 0 1 1h2.5l4.2 3.5a.8.8 0 0 0 1.3-.6V6.1a.8.8 0 0 0-1.3-.6L7 9H4.5a1 1 0 0 0-1 1z', 'M15.5 9a4.2 4.2 0 0 1 0 6', 'M18.5 6.5a7.8 7.8 0 0 1 0 11'],
  muted: ['M3.5 10v4a1 1 0 0 0 1 1h2.5l4.2 3.5a.8.8 0 0 0 1.3-.6V6.1a.8.8 0 0 0-1.3-.6L7 9H4.5a1 1 0 0 0-1 1z', 'M16 9.5l5 5', 'M21 9.5l-5 5'],
  chevron: ['M9 6l6 6-6 6'],
  // Stash (STH-*, VAULT_SPEC §12.4): a tray with an arrow into it.
  stash: ['M4 13.5V19h16v-5.5h-4.5l-1.2 2H9.7l-1.2-2zM12 4v8M8.5 8.5 12 12l3.5-3.5'],
} as const satisfies Record<string, readonly string[]>;

export type IconName = keyof typeof ICONS;
