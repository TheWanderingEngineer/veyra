// The table of the Dashboard's widget chunks (WRK-005; widgets.ts loads it on first use) and which kinds still need
// their settings before they can show anything.
import type { Component } from 'svelte';
import './icons-more';
import type { Widget, WidgetType } from './model';
import type { WidgetProps } from './widgets';

type Loader = () => Promise<{ default: Component<WidgetProps> }>;

export const LOADERS: Record<WidgetType, Loader> = {
  clock: () => import('./widgets/Clock.svelte'),
  calendar: () => import('./widgets/Calendar.svelte'),
  countdown: () => import('./widgets/Countdown.svelte'),
  notes: () => import('./widgets/Notes.svelte'),
  todo: () => import('./widgets/Todo.svelte'),
  links: () => import('./widgets/Links.svelte'),
  watch: () => import('./widgets/Watch.svelte'),
  feed: () => import('./widgets/Feed.svelte'),
  json: () => import('./widgets/JsonValue.svelte'),
  weather: () => import('./widgets/Weather.svelte'),
  currency: () => import('./widgets/Currency.svelte'),
  crypto: () => import('./widgets/Crypto.svelte'),
  meters: () => import('./widgets/MetersWidget.svelte'),
  readinglist: () => import('./widgets/ReadingList.svelte'),
};

/** Whether a widget still needs its settings before it can show anything. */
export function needsSetup(w: Widget): boolean {
  switch (w.type) {
    case 'watch':
      return !w.cfg.url || !w.cfg.selector;
    case 'feed':
    case 'json':
      return !w.cfg.url;
    case 'weather':
      return !w.cfg.place;
    default:
      return false;
  }
}
