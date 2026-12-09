// Line icons of the Dashboard's widget kinds (WRK-005): the picker, the settings sheet, the starter maps and the
// widgets' empty states (lazy chunks only; the page's own controls are icons.ts). KIcon.svelte draws them.
import type { WidgetType } from './model';

export const KIND_ICONS: Record<WidgetType, readonly string[]> = {
  clock: ['M12 3.5a8.5 8.5 0 1 0 0 17a8.5 8.5 0 1 0 0-17z', 'M12 7.5V12l3 2'],
  calendar: ['M4.5 6h15v13.5h-15z', 'M4.5 10h15', 'M8.5 4v4', 'M15.5 4v4'],
  countdown: ['M7 3.5h10', 'M7 20.5h10', 'M8 3.5c0 4 8 5 8 8.5s-8 4.5-8 8.5', 'M16 3.5c0 4-8 5-8 8.5s8 4.5 8 8.5'],
  notes: ['M5.5 3.5h9l4 4v13h-13z', 'M14.5 3.5v4h4', 'M8.5 12h7', 'M8.5 15.5h7', 'M8.5 8.5h3'],
  todo: ['M4.5 6.5l1.5 1.5 2.5-3', 'M11 6.5h8.5', 'M4.5 12.5l1.5 1.5 2.5-3', 'M11 12.5h8.5', 'M5 18.5h3', 'M11 18.5h8.5'],
  links: ['M10 14a4 4 0 0 0 5.7 0l3-3a4 4 0 0 0-5.7-5.7l-1 1', 'M14 10a4 4 0 0 0-5.7 0l-3 3a4 4 0 0 0 5.7 5.7l1-1'],
  watch: ['M2.5 12s3.5-6.5 9.5-6.5 9.5 6.5 9.5 6.5-3.5 6.5-9.5 6.5S2.5 12 2.5 12z', 'M12 9.5a2.5 2.5 0 1 0 0 5a2.5 2.5 0 1 0 0-5z'],
  feed: ['M5 4.5a14.5 14.5 0 0 1 14.5 14.5', 'M5 10.5a8.5 8.5 0 0 1 8.5 8.5', 'M5.5 18a.5.5 0 1 0 1 0a.5.5 0 1 0-1 0z'],
  json: [
    'M8.5 4.5c-2 0-2.5 1-2.5 2.5v2.5c0 1.2-.8 2.5-2 2.5 1.2 0 2 1.3 2 2.5V17c0 1.5.5 2.5 2.5 2.5',
    'M15.5 4.5c2 0 2.5 1 2.5 2.5v2.5c0 1.2.8 2.5 2 2.5-1.2 0-2 1.3-2 2.5V17c0 1.5-.5 2.5-2.5 2.5',
  ],
  weather: ['M8 3.5V5', 'M3.5 8.5H5', 'M4.8 5.3l1 1', 'M11.2 5.3l-1 1', 'M5.6 11a3 3 0 1 1 5-3', 'M8 19.5h9a3.5 3.5 0 0 0 .4-7 5 5 0 0 0-9.6 1.2A3 3 0 0 0 8 19.5z'],
  currency: ['M4.5 8.5h14l-3.5-3.5', 'M19.5 15.5h-14l3.5 3.5'],
  crypto: ['M12 3.5a8.5 8.5 0 1 0 0 17a8.5 8.5 0 1 0 0-17z', 'M9.5 8h4a2 2 0 0 1 0 4h-4z', 'M9.5 12h4.5a2 2 0 0 1 0 4H9.5z', 'M9.5 8v8', 'M11 6.5V8', 'M11 16v1.5'],
  meters: ['M3 12h4l2.5-6 5 12 2.5-6H21'],
  readinglist: ['M4.5 5h5.5a2 2 0 0 1 2 2v12.5a2 2 0 0 0-2-2H4.5z', 'M19.5 5H14a2 2 0 0 0-2 2v12.5a2 2 0 0 1 2-2h5.5z'],
};
