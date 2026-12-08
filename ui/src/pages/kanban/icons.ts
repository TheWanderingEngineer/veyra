// Stroke icons of the workspace pages (24-unit grid, drawn by I.svelte with stroke="currentColor"): the ones the
// pages draw at once; the others are in ./icons-more.ts (lazy chunks only: the page budget).
export const P = {
  plus: 'M12 5v14M5 12h14',
  undo: 'M9 14 4 9l5-5M4 9h10.5a5.5 5.5 0 0 1 0 11H11',
  redo: 'M15 14l5-5-5-5M20 9H9.5a5.5 5.5 0 0 0 0 11H13',
  archive: 'M4 5h16v4H4zM5.5 9v10h13V9M10 13h4',
  search: 'M11 5a6 6 0 1 0 0 12a6 6 0 1 0 0-12zM15.5 15.5 20 20',
  more: 'M6 12h.01M12 12h.01M18 12h.01',
  pencil: 'M4 20h4L19 9l-4-4L4 16zM13.5 6.5l4 4',
  calendar: 'M5 6h14v13H5zM5 10h14M9 4v4M15 4v4',
  check: 'M5 5h14v14H5zM8.5 12l2.5 2.5 4.5-5',
  text: 'M5 7h14M5 12h14M5 17h9',
  flag: 'M6 20V4M6 5h11l-2 4 2 4H6',
  fit: 'M4 9V4h5M15 4h5v5M20 15v5h-5M9 20H4v-5',
  minus: 'M5 12h14',
  download: 'M12 4v11M7.5 10.5 12 15l4.5-4.5M5 19h14',
  note: 'M6 4h9l4 4v12H6zM14 4v5h5M9 13h7M9 16.5h5',
} as const;
