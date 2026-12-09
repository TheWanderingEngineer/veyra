// What each widget kind is (WRK-005): the picker's line about it, its group, and the fixed web services it talks
// to (shown before it is added, in its settings and on the starter layouts). Lazy parts only. Pure; no runtime
// imports.
import type { WidgetType } from './model';

export type Category = 'time' | 'tools' | 'web' | 'veyra';

export interface About {
  blurb: string;
  category: Category;
  /** Fixed services (widgets with addresses the user gives: none here). */
  hosts?: string[];
}

export const ABOUT: Record<WidgetType, About> = {
  clock: { blurb: 'The time and date, with clocks for other places', category: 'time' },
  calendar: { blurb: 'This month at a glance', category: 'time' },
  countdown: { blurb: 'Days and hours until a date', category: 'time' },
  notes: { blurb: 'Quick notes with bold, italics and lists', category: 'tools' },
  todo: { blurb: 'Things to do, ticked off as you go', category: 'tools' },
  links: { blurb: 'Your sites, one click away', category: 'tools' },
  watch: { blurb: 'Any part of a web page: a price, a chapter, a stock status', category: 'web' },
  feed: { blurb: 'The latest posts of a site, blog, subreddit or channel', category: 'web' },
  json: { blurb: 'One value from a web service (JSON)', category: 'web' },
  weather: { blurb: 'Now and the next hours or days', category: 'web', hosts: ['api.open-meteo.com', 'geocoding-api.open-meteo.com'] },
  currency: { blurb: 'Exchange rates of the European Central Bank', category: 'web', hosts: ['api.frankfurter.dev'] },
  crypto: { blurb: 'Spot prices, display only', category: 'web', hosts: ['api.coinbase.com'] },
  meters: { blurb: "Veyra's own CPU, memory and network", category: 'veyra' },
  readinglist: { blurb: 'What you saved to read later', category: 'veyra' },
};
