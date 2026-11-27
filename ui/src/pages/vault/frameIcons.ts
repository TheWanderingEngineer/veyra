// The icons of the vault page's frame (navigation and top bar): the startup bundle's share of
// components/stash/icons.ts (same paths; the rest loads with the lazy parts that draw them).
export const FRAME_ICONS = {
  home: ['M4 11l8-6.5 8 6.5', 'M6 9.5V19.5h12V9.5', 'M10 19.5v-5h4v5'],
  folder: ['M3.5 6.5a1 1 0 0 1 1-1h5l2 2h8a1 1 0 0 1 1 1v9a1 1 0 0 1-1 1h-15a1 1 0 0 1-1-1z'],
  stash: ['M4 13.5V19h16v-5.5h-4.5l-1.2 2H9.7l-1.2-2zM12 4v8M8.5 8.5 12 12l3.5-3.5'],
  collections: ['M4.5 4.5h6v6h-6z', 'M13.5 4.5h6v6h-6z', 'M4.5 13.5h6v6h-6z', 'M13.5 13.5h6v6h-6z'],
  recent: ['M12 4a8 8 0 1 1 0 16a8 8 0 1 1 0-16z', 'M12 8v4.5l3 1.8'],
  trash: ['M5 7h14', 'M10 7V5h4v2', 'M7 7l1 12.5h8l1-12.5', 'M10.5 10.5v5.5', 'M13.5 10.5v5.5'],
  settings: ['M4 7h9', 'M17 7h3', 'M4 17h3', 'M11 17h9', 'M15 4.5v5', 'M9 14.5v5'],
  search: ['M11 5a6 6 0 1 0 0 12a6 6 0 1 0 0-12z', 'M15.5 15.5L20 20'],
  close: ['M7.5 7.5l9 9', 'M16.5 7.5l-9 9'],
  grid: ['M4.5 4.5h6v6h-6z', 'M13.5 4.5h6v6h-6z', 'M4.5 13.5h6v6h-6z', 'M13.5 13.5h6v6h-6z'],
  list: ['M9 6h10.5', 'M9 12h10.5', 'M9 18h10.5', 'M4.5 6h.01', 'M4.5 12h.01', 'M4.5 18h.01'],
  sort: ['M7 4.5v15', 'M3.5 16L7 19.5l3.5-3.5', 'M13 7h7', 'M13 12h5', 'M13 17h3'],
  panel: ['M4.5 4.5h15v15h-15z', 'M14.5 4.5v15'],
  plus: ['M12 5v14', 'M5 12h14'],
  chevron: ['M9 6l6 6-6 6'],
  tag: ['M4.5 4.5h7l8 8-7 7-8-8z', 'M8.5 8.5h.01'],
} as const satisfies Record<string, readonly string[]>;

export type FrameIconName = keyof typeof FRAME_ICONS;
