// The Dashboard's starter layouts (WRK-005), offered on an empty dashboard (Starters.svelte, a lazy chunk). Pure
// (unit tested in tests/dashboard.test.mjs).
import { newId, type Cfg, type Widget, type WidgetType } from './model';
import { ABOUT } from './about';
import { defaultCfg, normalizeData, webUrl } from './schema';

export interface Starter {
  id: string;
  name: string;
  blurb: string;
  widgets: { type: WidgetType; x: number; y: number; w: number; h: number; cfg?: Cfg }[];
}

const nextWeekday = (day: number, hour: number): string => {
  const d = new Date();
  d.setDate(d.getDate() + ((day - d.getDay() + 7) % 7 || 7));
  const p = (n: number) => String(n).padStart(2, '0');
  return `${d.getFullYear()}-${p(d.getMonth() + 1)}-${p(d.getDate())}T${p(hour)}:00`;
};

export const FEEDS = {
  hackernews: 'https://news.ycombinator.com/rss',
  bbcWorld: 'https://feeds.bbci.co.uk/news/world/rss.xml',
  bbcBusiness: 'https://feeds.bbci.co.uk/news/business/rss.xml',
};

export function starters(): Starter[] {
  return [
    {
      id: 'morning',
      name: 'Morning',
      blurb: 'Time, weather, your day and the news',
      widgets: [
        { type: 'clock', x: 0, y: 0, w: 4, h: 2 },
        { type: 'weather', x: 4, y: 0, w: 5, h: 3 },
        { type: 'calendar', x: 9, y: 0, w: 3, h: 4 },
        { type: 'todo', x: 0, y: 2, w: 4, h: 4, cfg: { items: [{ text: 'Plan the three things that matter today' }, { text: 'A glass of water' }] } },
        { type: 'feed', x: 4, y: 3, w: 5, h: 4, cfg: { url: FEEDS.bbcWorld } },
        { type: 'notes', x: 9, y: 4, w: 3, h: 3 },
      ],
    },
    {
      id: 'work',
      name: 'Work',
      blurb: 'Clocks for your team, tasks, notes and a deadline',
      widgets: [
        { type: 'clock', x: 0, y: 0, w: 4, h: 3, cfg: { zones: [{ label: 'London', tz: 'Europe/London' }, { label: 'New York', tz: 'America/New_York' }, { label: 'Tokyo', tz: 'Asia/Tokyo' }] } },
        { type: 'todo', x: 4, y: 0, w: 4, h: 5 },
        { type: 'notes', x: 8, y: 0, w: 4, h: 5 },
        { type: 'countdown', x: 0, y: 3, w: 4, h: 2, cfg: { label: 'Weekend', target: nextWeekday(5, 17) } },
        { type: 'links', x: 0, y: 5, w: 8, h: 2 },
        { type: 'meters', x: 8, y: 5, w: 4, h: 2 },
      ],
    },
    {
      id: 'markets',
      name: 'Markets & news',
      blurb: 'Prices, exchange rates and headlines',
      widgets: [
        { type: 'crypto', x: 0, y: 0, w: 4, h: 3, cfg: { coins: ['BTC', 'ETH', 'SOL'] } },
        { type: 'currency', x: 4, y: 0, w: 4, h: 3, cfg: { targets: ['EUR', 'GBP', 'JPY'] } },
        { type: 'clock', x: 8, y: 0, w: 4, h: 3, cfg: { zones: [{ label: 'New York', tz: 'America/New_York' }, { label: 'London', tz: 'Europe/London' }] } },
        { type: 'feed', x: 0, y: 3, w: 6, h: 5, cfg: { url: FEEDS.bbcBusiness } },
        { type: 'feed', x: 6, y: 3, w: 6, h: 5, cfg: { url: FEEDS.hackernews } },
      ],
    },
  ];
}

/** The widgets of a starter layout, ready to store. */
export function starterWidgets(s: Starter): Widget[] {
  return normalizeData({
    widgets: s.widgets.map((w) => ({ ...w, id: newId(), title: '', cfg: { ...defaultCfg(w.type), ...(w.cfg ?? {}) }, cache: {} })),
  }).widgets;
}

/** Every web host a starter layout talks to (its widgets' fixed services and feed addresses). */
export function starterHosts(s: Starter): string[] {
  const hosts = new Set<string>();
  for (const w of s.widgets) {
    for (const h of ABOUT[w.type].hosts ?? []) if (!h.startsWith('geocoding')) hosts.add(h);
    const url = w.cfg ? webUrl(w.cfg.url) : '';
    if (url) hosts.add(new URL(url).hostname);
  }
  return [...hosts];
}
