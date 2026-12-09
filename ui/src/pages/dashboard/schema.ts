// Validation of a Dashboard document from storage (WRK-005; docs/bridge/dashboard.md): each widget's settings per
// kind (normalizeCfg), sizes within the kind's limits, unique ids, no overlaps, at most MAX_WIDGETS. A lazy chunk
// loaded beside workspace.get. Pure (unit tested in tests/dashboard.test.mjs).
import { isWidgetType, MAX_WIDGETS, newId, SPECS, type Cfg, type DashData, type Widget, type WidgetType } from './model';

const COLS = 12;

// ---------------------------------------------------------------- value helpers

const isObj = (v: unknown): v is Record<string, unknown> => typeof v === 'object' && v !== null && !Array.isArray(v);
// eslint-disable-next-line no-control-regex
const CONTROL = /[\u0000-\u0008\u000b\u000c\u000e-\u001f\u007f]/g;
export const str = (v: unknown, max: number, d = ''): string =>
  typeof v === 'string' ? v.replace(CONTROL, '').slice(0, max) : d;
const line = (v: unknown, max: number, d = ''): string => str(v, max, d).replace(/[\r\n\t]+/g, ' ');
export const num = (v: unknown, min: number, max: number, d: number): number =>
  typeof v === 'number' && Number.isFinite(v) ? Math.min(max, Math.max(min, v)) : d;
const int = (v: unknown, min: number, max: number, d: number) => Math.round(num(v, min, max, d));
const bool = (v: unknown, d = false): boolean => (typeof v === 'boolean' ? v : d);
const oneOf = <T extends string>(v: unknown, list: readonly T[], d: T): T => (list.includes(v as T) ? (v as T) : d);
const list = <T>(v: unknown, max: number, fn: (x: unknown) => T | null): T[] =>
  Array.isArray(v) ? v.slice(0, max).map(fn).filter((x): x is T => x !== null) : [];
const ID = /^[0-9a-z]{1,16}$/;
const ident = (v: unknown) => (typeof v === 'string' && ID.test(v) ? v : newId());

/** An http(s) address (trimmed; "example.com" gets https://), or "". */
export function webUrl(v: unknown): string {
  let s = typeof v === 'string' ? v.trim() : '';
  if (!s || s.length > 2048 || /[\s\u0000-\u001f]/.test(s)) return '';
  if (!/^[a-z][a-z0-9+.-]*:/i.test(s)) s = `https://${s.replace(/^\/+/, '')}`;
  try {
    const u = new URL(s);
    if ((u.protocol !== 'http:' && u.protocol !== 'https:') || !u.hostname || u.username || u.password) return '';
    return u.href;
  } catch {
    return '';
  }
}

const TZ = /^[A-Za-z_]+(?:\/[A-Za-z0-9_+-]+){0,2}$|^UTC$/;
export const timeZone = (v: unknown): string => (typeof v === 'string' && TZ.test(v) && v.length <= 64 ? v : '');
const CODE = /^[A-Z]{3}$/;
const COIN = /^[A-Z0-9]{2,10}$/;
const DATA_IMG = /^data:image\/(png|jpeg|gif|webp|x-icon|bmp|avif);base64,[A-Za-z0-9+/=]+$/;



// ---------------------------------------------------------------- settings per kind

/** The settings of a widget of |type|, every field present and valid (|cfg| may be anything). */
export function normalizeCfg(type: WidgetType, cfg: unknown): Cfg {
  const c = isObj(cfg) ? cfg : {};
  switch (type) {
    case 'clock':
      return {
        tz: timeZone(c.tz),
        hour12: oneOf(c.hour12, ['auto', '12', '24'] as const, 'auto'),
        seconds: bool(c.seconds),
        style: oneOf(c.style, ['digital', 'analog'] as const, 'digital'),
        zones: list(c.zones, 8, (z) => {
          if (!isObj(z) || !timeZone(z.tz)) return null;
          return { label: line(z.label, 40), tz: timeZone(z.tz) };
        }),
      };
    case 'calendar':
      return { weekStart: oneOf(c.weekStart, ['auto', 'mon', 'sun', 'sat'] as const, 'auto') };
    case 'countdown':
      return {
        label: line(c.label, 80),
        target: typeof c.target === 'string' && /^\d{4}-\d{2}-\d{2}(T\d{2}:\d{2})?$/.test(c.target) ? c.target : '',
      };
    case 'notes':
      return { html: str(c.html, 64 * 1024) };
    case 'todo':
      return {
        hideDone: bool(c.hideDone),
        items: list(c.items, 300, (i) => (isObj(i) ? { id: ident(i.id), text: line(i.text, 500), done: bool(i.done) } : null)),
      };
    case 'links':
      return {
        icons: bool(c.icons, true),
        items: list(c.items, 48, (i) => {
          if (!isObj(i)) return null;
          const url = webUrl(i.url);
          if (!url) return null;
          const icon = typeof i.icon === 'string' && i.icon.length <= 24 * 1024 && DATA_IMG.test(i.icon) ? i.icon : '';
          return { id: ident(i.id), url, title: line(i.title, 80), icon };
        }),
      };
    case 'watch':
      return {
        url: webUrl(c.url),
        selector: line(c.selector, 500),
        mode: oneOf(c.mode, ['text', 'number', 'image'] as const, 'text'),
        notify: oneOf(c.notify, ['off', 'change', 'below', 'above', 'contains'] as const, 'off'),
        threshold: line(c.threshold, 100),
        refreshMin: int(c.refreshMin, 1, 1440, 15),
      };
    case 'feed':
      return {
        url: webUrl(c.url),
        feedUrl: webUrl(c.feedUrl),
        count: int(c.count, 1, 20, 6),
        images: bool(c.images),
        refreshMin: int(c.refreshMin, 5, 1440, 30),
      };
    case 'json':
      return {
        url: webUrl(c.url),
        path: line(c.path, 200),
        prefix: line(c.prefix, 12),
        suffix: line(c.suffix, 12),
        decimals: int(c.decimals, -1, 8, -1),
        refreshMin: int(c.refreshMin, 1, 1440, 10),
      };
    case 'weather': {
      const p = isObj(c.place) ? c.place : null;
      const place =
        p && typeof p.lat === 'number' && typeof p.lon === 'number' && Math.abs(p.lat) <= 90 && Math.abs(p.lon) <= 180
          ? { name: line(p.name, 80), region: line(p.region, 80), lat: p.lat, lon: p.lon }
          : null;
      return { place, units: oneOf(c.units, ['metric', 'imperial'] as const, 'metric'), show: oneOf(c.show, ['hours', 'days'] as const, 'hours') };
    }
    case 'currency': {
      const base = typeof c.base === 'string' && CODE.test(c.base) ? c.base : 'USD';
      const targets = list(c.targets, 8, (t) => (typeof t === 'string' && CODE.test(t) && t !== base ? t : null));
      return { base, targets: [...new Set(targets)], amount: num(c.amount, 0.0001, 1e9, 1) };
    }
    case 'crypto': {
      const coins = list(c.coins, 8, (t) => (typeof t === 'string' && COIN.test(t) ? t : null));
      return {
        coins: [...new Set(coins)],
        fiat: typeof c.fiat === 'string' && CODE.test(c.fiat) ? c.fiat : 'USD',
        refreshMin: int(c.refreshMin, 1, 1440, 5),
      };
    }
    case 'meters':
      return {};
    case 'readinglist':
      return { count: int(c.count, 1, 20, 6) };
  }
}

/** The kind's default settings (a new widget). */
export function defaultCfg(type: WidgetType): Cfg {
  const base = normalizeCfg(type, {});
  if (type === 'currency') return { ...base, targets: ['EUR', 'GBP', 'JPY'] };
  if (type === 'crypto') return { ...base, coins: ['BTC', 'ETH'] };
  return base;
}

/** The cache of a live widget: an object of at most 64 KB (JSON), else empty. */
function normalizeCache(v: unknown): Cfg {
  if (!isObj(v)) return {};
  try {
    return JSON.stringify(v).length <= 64 * 1024 ? v : {};
  } catch {
    return {};
  }
}

// ---------------------------------------------------------------- the document

/** One widget from storage, or null if it is not one. Unknown kinds keep their settings untouched. */
export function normalizeWidget(v: unknown): Widget | null {
  if (!isObj(v) || typeof v.type !== 'string' || !/^[a-z]{1,24}$/.test(v.type)) return null;
  const known = isWidgetType(v.type) ? SPECS[v.type] : null;
  const minW = known?.minW ?? 1;
  const minH = known?.minH ?? 1;
  const maxW = Math.min(COLS, known?.maxW ?? COLS);
  const maxH = known?.maxH ?? 12;
  const w = int(v.w, minW, maxW, known?.w ?? 3);
  const h = int(v.h, minH, maxH, known?.h ?? 2);
  return {
    id: ident(v.id),
    type: v.type,
    x: int(v.x, 0, COLS - w, 0),
    y: int(v.y, 0, 400, 0),
    w,
    h,
    title: line(v.title, 60),
    cfg: known ? normalizeCfg(known.type, v.cfg) : isObj(v.cfg) ? v.cfg : {},
    cache: normalizeCache(v.cache),
  };
}

const overlaps = (a: Widget, b: Widget) => a.x < b.x + b.w && b.x < a.x + a.w && a.y < b.y + b.h && b.y < a.y + a.h;

/**
 * A document's data, valid: v 1, at most MAX_WIDGETS widgets with unique ids, none overlapping (a widget that
 * overlaps an earlier one moves below everything). Anything else in |v| is dropped.
 */
export function normalizeData(v: unknown): DashData {
  const raw = isObj(v) && Array.isArray(v.widgets) ? v.widgets : [];
  const out: Widget[] = [];
  const ids = new Set<string>();
  for (const r of raw) {
    if (out.length >= MAX_WIDGETS) break;
    const w = normalizeWidget(r);
    if (!w) continue;
    while (ids.has(w.id)) w.id = newId();
    ids.add(w.id);
    if (out.some((o) => overlaps(o, w))) w.y = out.reduce((m, o) => Math.max(m, o.y + o.h), 0);
    out.push(w);
  }
  return { v: 1, widgets: out };
}
