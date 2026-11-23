// Line glyphs for StatePanel.svelte (UI-009): SVG paths on a 24 px grid, stroked like lib/icons.ts. The empty tray
// and the error circle are built into StatePanel.
export const GLYPH = {
  search: 'M11 5a6 6 0 1 0 0 12a6 6 0 1 0 0-12zM15.5 15.5L20 20',
  history: 'M12 4a8 8 0 1 1-7.4 5M4 4v5h5M12 8v4l3 2',
  folder: 'M3.5 6.5a1 1 0 0 1 1-1h5l2 2h8a1 1 0 0 1 1 1v9a1 1 0 0 1-1 1h-15a1 1 0 0 1-1-1z',
  download: 'M12 4v11M7.5 10.5L12 15l4.5-4.5M5 19h14',
  trash: 'M5 7h14M10 7V5h4v2M7 7l1 12h8l1-12',
  sites: 'M12 3.5a8.5 8.5 0 1 0 0 17a8.5 8.5 0 1 0 0-17zM3.5 12h17M12 3.5c2.5 2.5 3.5 5.5 3.5 8.5s-1 6-3.5 8.5c-2.5-2.5-3.5-5.5-3.5-8.5s1-6 3.5-8.5z',
} as const;
