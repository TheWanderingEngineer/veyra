// Line icons of the Quick Wheel (UI-060), original, on the 24-unit grid of lib/icons.ts (straight edges, round
// caps). The wheel draws them a little heavier than the toolbar (2 instead of 1.75) so they stay crisp on glass.
// Names are the catalog's icon names (app/features/wheel/core/wheel_model.cc).
export const WHEEL_ICONS: Record<string, readonly string[]> = {
  plus: ['M12 5v14', 'M5 12h14'],
  back: ['M19 12H5', 'M11 18l-6-6 6-6'],
  forward: ['M5 12h14', 'M13 6l6 6-6 6'],
  reload: ['M20 12a8 8 0 1 1-2.34-5.66L20 8.5', 'M20 3.5v5h-5'],
  // A tab coming back: an arrow curling back over a tab.
  reopen: ['M4 9.5h9.5a5 5 0 0 1 0 10H9', 'M7.5 6L4 9.5 7.5 13'],
  // The command key.
  command: [
    'M9 9V7a2 2 0 1 0-2 2h2zM9 9h6M15 9V7a2 2 0 1 1 2 2h-2zM15 9v6M15 15h2a2 2 0 1 1-2 2v-2zM15 15H9M9 15v2a2 2 0 1 1-2-2h2zM9 15V9',
  ],
  history: ['M12 4a8 8 0 1 1-7.4 5', 'M4 4.5v4.5h4.5', 'M12 8v4.5l3 2'],
  download: ['M12 4v11', 'M7.5 10.5L12 15l4.5-4.5', 'M5 19.5h14'],
  vault: ['M4 4.5h16v14H4z', 'M12 8.5a3 3 0 1 0 0 6a3 3 0 1 0 0-6z', 'M12 11.5h.01', 'M7 18.5v2', 'M17 18.5v2'],
  stash: ['M4 13.5V19h16v-5.5h-4.5l-1.2 2H9.7l-1.2-2z', 'M12 4v8', 'M8.5 8.5L12 12l3.5-3.5'],
  pin: ['M9 4h6', 'M10 4v5l-3 4h10l-3-4V4', 'M12 13v7'],
  mute: ['M4 10v4h3l4.5 3.5v-11L7 10z', 'M16 9.5l5 5', 'M21 9.5l-5 5'],
  duplicate: ['M8.5 8.5h11v11h-11z', 'M15.5 8.5V4.5h-11v11h4'],
  close: ['M7 7l10 10', 'M17 7L7 17'],
  // A ghost.
  ghost: ['M6 20V11a6 6 0 0 1 12 0v9l-2-1.5-2 1.5-2-1.5-2 1.5-2-1.5z', 'M10 10.5h.01', 'M14 10.5h.01'],
  // A mask.
  private: ['M3.5 9.5c3-1.5 14-1.5 17 0c0 4-2 6.5-4.5 6.5c-2 0-2.5-2-4-2s-2 2-4 2c-2.5 0-4.5-2.5-4.5-6.5z', 'M8 11.5h1.5', 'M14.5 11.5H16'],
  timer: ['M12 6.5a7 7 0 1 0 0 14a7 7 0 1 0 0-14z', 'M12 13.5V10', 'M10 3h4', 'M18.2 7.3l1.3-1.3'],
  skip: ['M5 6l8 6-8 6z', 'M18 6v12'],
  settings: ['M4 7h9', 'M17 7h3', 'M4 17h3', 'M11 17h9', 'M15 4.5v5', 'M9 14.5v5'],
  camera: ['M4 8h3.5L9 5.5h6L16.5 8H20v11H4z', 'M12 10.5a3 3 0 1 0 0 6a3 3 0 1 0 0-6z'],
  send: ['M4 12L20 4l-5 16-3.5-6.5z', 'M11.5 13.5L20 4'],
  link: ['M10 14a4 4 0 0 0 5.66 0l3-3a4 4 0 0 0-5.66-5.66l-1 1', 'M14 10a4 4 0 0 0-5.66 0l-3 3a4 4 0 0 0 5.66 5.66l1-1'],
  bookmark: ['M6.5 4h11v16L12 15.5 6.5 20z'],
  glasses: ['M3.5 14a3.5 3.5 0 1 0 7 0a3.5 3.5 0 1 0-7 0', 'M13.5 14a3.5 3.5 0 1 0 7 0a3.5 3.5 0 1 0-7 0', 'M10.5 13.5c1-.8 2-.8 3 0', 'M3.8 12.5L6 6.5', 'M20.2 12.5L18 6.5'],
  translate: ['M4 6h9', 'M8.5 4v2', 'M11 6c-1 4-3.5 6.5-6.5 8', 'M6.5 9c1.2 2 3 3.5 5 4.5', 'M12.5 20l3.75-9 3.75 9', 'M13.8 17h4.9'],
  search: ['M11 5a6 6 0 1 0 0 12a6 6 0 1 0 0-12z', 'M15.5 15.5L20 20'],
  open: ['M13 4.5h6.5V11', 'M19.5 4.5L11 13', 'M17 14v5.5H4.5V7H10'],
  layers: ['M12 4l8.5 4.5L12 13 3.5 8.5z', 'M3.5 12.5L12 17l8.5-4.5', 'M3.5 16.5L12 21l8.5-4.5'],
  window: ['M3.5 5h17v14h-17z', 'M3.5 9h17'],
  image: ['M4 5h16v14H4z', 'M9 9.5h.01', 'M4 16l4.5-4.5 4 4 2.5-2.5L20 18'],
  copy: ['M8.5 8.5h11v11h-11z', 'M15.5 8.5V4.5h-11v11h4'],
  save: ['M5 4h11l3 3v13H5z', 'M8 4v5h7V4', 'M8 20v-6h8v6'],
  pip: ['M3.5 5.5h17v13h-17z', 'M12 11.5h6v5h-6z'],
  speed: ['M4.5 17a8 8 0 1 1 15 0', 'M12 13l4-4', 'M12 13h.01'],
  clock: ['M12 4a8 8 0 1 0 0 16a8 8 0 1 0 0-16z', 'M12 8v4.5l3 2'],
};

export const FALLBACK_ICON: readonly string[] = ['M12 6a6 6 0 1 0 0 12a6 6 0 1 0 0-12z'];
