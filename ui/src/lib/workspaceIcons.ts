// Line icons of the workspace tab kinds (WRK-001) and the sidebar "new" menu's other items, on the 24-unit grid of
// lib/icons.ts (straight edges, stroke="currentColor", fill="none", 1.75 stroke). The sidebar menu draws them as
// SVG; the pages draw the same paths into their tab icon (lib/workspaceFavicon.ts).
export const WS_ICONS = {
  // Three columns of cards.
  kanban: ['M4.5 4.5h4v15h-4z', 'M10.5 4.5h4v10h-4z', 'M16.5 4.5h3v7h-3z'],
  // A board on its stand.
  canvas: ['M3.5 4.5h17v11h-17z', 'M12 15.5v2.5', 'M8 20.5l4-2.5 4 2.5', 'M7 11.5l3-3 2.5 2 3.5-3.5'],
  // A centre and four branches.
  mindmap: [
    'M12 9.5a2.5 2.5 0 1 0 0 5a2.5 2.5 0 1 0 0-5z',
    'M5.5 4.5a2 2 0 1 0 0 4a2 2 0 1 0 0-4z',
    'M18.5 4.5a2 2 0 1 0 0 4a2 2 0 1 0 0-4z',
    'M5.5 15.5a2 2 0 1 0 0 4a2 2 0 1 0 0-4z',
    'M18.5 15.5a2 2 0 1 0 0 4a2 2 0 1 0 0-4z',
    'M7.2 7.6l2.9 2.6',
    'M16.8 7.6l-2.9 2.6',
    'M7.2 16.4l2.9-2.6',
    'M16.8 16.4l-2.9-2.6',
  ],
  // Four tiles of different sizes.
  dashboard: ['M4 4h7v9H4z', 'M13 4h7v5h-7z', 'M13 11h7v9h-7z', 'M4 15h7v5H4z'],
  // A timer.
  pomodoro: ['M12 6.5a7 7 0 1 0 0 14a7 7 0 1 0 0-14z', 'M12 13.5V10', 'M10 3h4', 'M18.2 7.3l1.3-1.3'],
  // A safe with its dial.
  vault: ['M4 4.5h16v14H4z', 'M12 8.5a3 3 0 1 0 0 6a3 3 0 1 0 0-6z', 'M12 11.5h.01', 'M7 18.5v2', 'M17 18.5v2'],
  // As lib/icons.ts.
  stash: ['M4 13.5V19h16v-5.5h-4.5l-1.2 2H9.7l-1.2-2zM12 4v8M8.5 8.5 12 12l3.5-3.5'],
  newTab: ['M12 5v14', 'M5 12h14'],
  customize: ['M4 7h9', 'M17 7h3', 'M4 17h3', 'M11 17h9', 'M15 4.5v5', 'M9 14.5v5'],
} as const satisfies Record<string, readonly string[]>;

export type WsIconName = keyof typeof WS_ICONS;
