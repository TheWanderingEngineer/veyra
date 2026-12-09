// Line icons of the Dashboard page's own controls (WRK-005); the widget kinds' icons are kinds.ts (lazy chunks only).
// The 24-unit grid of lib/icons.ts: stroke="currentColor", fill="none", 1.75 stroke (WIcon.svelte draws them).
export const ICONS = {
  plus: ['M12 5v14', 'M5 12h14'],
  edit: ['M4.5 19.5l1-4 10-10 3 3-10 10z', 'M13.5 7.5l3 3'],
  done: ['M5 12.5l4.5 4.5L19 7.5'],
  settings: [
    'M12 9a3 3 0 1 0 0 6a3 3 0 1 0 0-6z',
    'M19 12a7 7 0 0 0-.1-1.2l2-1.6-2-3.4-2.4 1a7 7 0 0 0-2-1.2L14 3h-4l-.5 2.6a7 7 0 0 0-2 1.2l-2.4-1-2 3.4 2 1.6A7 7 0 0 0 5 12a7 7 0 0 0 .1 1.2l-2 1.6 2 3.4 2.4-1a7 7 0 0 0 2 1.2L10 21h4l.5-2.6a7 7 0 0 0 2-1.2l2.4 1 2-3.4-2-1.6A7 7 0 0 0 19 12z',
  ],
  close: ['M6.5 6.5l11 11', 'M17.5 6.5l-11 11'],
  trash: ['M5 7h14', 'M9.5 7V4.5h5V7', 'M6.5 7l1 12.5h9l1-12.5', 'M10.5 10.5v6', 'M13.5 10.5v6'],
  refresh: ['M19.5 12a7.5 7.5 0 1 1-2.2-5.3', 'M19.5 4.5v4h-4'],
  open: ['M13.5 4.5h6v6', 'M19.5 4.5l-8 8', 'M17 13.5v6h-12.5v-12.5h6'],
  up: ['M12 18.5v-13', 'M6.5 11L12 5.5l5.5 5.5'],
  down: ['M12 5.5v13', 'M6.5 13l5.5 5.5 5.5-5.5'],
  pick: ['M5 3.5l13 6.5-5.5 1.5L11 17z', 'M13 12l5 5'],
  grip: ['M9 6h.01', 'M15 6h.01', 'M9 12h.01', 'M15 12h.01', 'M9 18h.01', 'M15 18h.01'],
  back: ['M14.5 6l-6 6 6 6'],
  search: ['M10.5 4a6.5 6.5 0 1 0 0 13a6.5 6.5 0 1 0 0-13z', 'M15.5 15.5l4 4'],
  layout: ['M4 4h7v9H4z', 'M13 4h7v5h-7z', 'M13 11h7v9h-7z', 'M4 15h7v5H4z'],
  bell: ['M6.5 16.5V11a5.5 5.5 0 0 1 11 0v5.5l1.5 2h-14z', 'M10 20.5h4'],
  offline: ['M3.5 3.5l17 17', 'M8.5 16a5 5 0 0 1 7 0', 'M5 12.5a10 10 0 0 1 4.5-2.5', 'M14.5 10a10 10 0 0 1 4.5 2.5', 'M2 9a15 15 0 0 1 4-2.6', 'M10.5 5.6A15 15 0 0 1 22 9', 'M12 19.5h.01'],
} as const satisfies Record<string, readonly string[]>;

export type IconName = keyof typeof ICONS;
