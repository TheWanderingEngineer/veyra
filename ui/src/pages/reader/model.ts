// The reader view's pure logic (PG-006; veyra://reader/, docs/bridge/readinglist.md): bridge replies, reader
// settings, reading time, text direction, and the allowlist the article goes through before it reaches the page
// (sanitize.ts walks the DOM with these rules). No DOM here: unit tested in ui/tests/readinglist.test.mjs.

export type ThemeChoice = 'system' | 'light' | 'sepia' | 'dark';
export type FontChoice = 'serif' | 'sans';
export type AlignChoice = 'start' | 'justify';

export interface ReaderPrefs {
  theme: ThemeChoice;
  font: FontChoice;
  /** Body text size in px, 15..28. */
  size: number;
  /** 0 narrow, 1 medium, 2 wide. */
  width: number;
  /** Line spacing: 0 compact, 1 normal, 2 airy. */
  spacing: number;
  align: AlignChoice;
}

export const DEFAULT_PREFS: ReaderPrefs = { theme: 'system', font: 'serif', size: 19, width: 1, spacing: 1, align: 'start' };
export const THEMES: readonly ThemeChoice[] = ['system', 'light', 'sepia', 'dark'];
export const MIN_SIZE = 15;
export const MAX_SIZE = 28;
/** Measure (characters per line) for each width step. */
export const WIDTHS = [58, 68, 80] as const;
/** Line height for each spacing step (Latin; Arabic adds ARABIC_EXTRA_LEADING). */
export const LEADINGS = [1.5, 1.68, 1.86] as const;
export const ARABIC_EXTRA_LEADING = 0.22;

export interface ItemState {
  id: string;
  read: boolean;
  permille: number;
  minutes: number;
  title: string;
}

export interface ArticleReply {
  url: string;
  html: string;
  title: string;
  site: string;
  lang: string;
  dir: '' | 'ltr' | 'rtl';
  private: boolean;
  /** Shown from the saved offline copy (veyra://reader/?id=). */
  offline: boolean;
  saved: boolean;
  savedMs: number;
  item: ItemState | null;
}

const isObj = (v: unknown): v is Record<string, unknown> => typeof v === 'object' && v !== null && !Array.isArray(v);
const str = (v: unknown, max: number): string => (typeof v === 'string' ? v.slice(0, max) : '');
const num = (v: unknown): number => (typeof v === 'number' && Number.isFinite(v) ? v : 0);
const clamp = (v: number, lo: number, hi: number) => Math.min(hi, Math.max(lo, v));
const ITEM_ID = /^[0-9a-f]{32}$/;
const MAX_HTML = 3 * 1024 * 1024;

export function isWebUrl(url: string): boolean {
  if (url.length > 4096) return false;
  try {
    const u = new URL(url);
    return (u.protocol === 'https:' || u.protocol === 'http:') && !!u.hostname;
  } catch {
    return false;
  }
}

export function parseDir(v: unknown): '' | 'ltr' | 'rtl' {
  const d = str(v, 8).toLowerCase();
  return d === 'rtl' || d === 'ltr' ? d : '';
}

export function parseItem(v: unknown): ItemState | null {
  if (!isObj(v) || typeof v.id !== 'string' || !ITEM_ID.test(v.id)) return null;
  return {
    id: v.id,
    read: v.read === true,
    permille: clamp(Math.round(num(v.permille)), 0, 1000),
    minutes: clamp(Math.round(num(v.minutes)), 0, 999),
    title: str(v.title, 512),
  };
}

/** A readinglist.article reply; throws when it is malformed. */
export function parseArticle(reply: unknown): ArticleReply {
  if (!isObj(reply) || typeof reply.url !== 'string' || !isWebUrl(reply.url) || typeof reply.html !== 'string') {
    throw new Error('malformed readinglist.article reply');
  }
  return {
    url: reply.url,
    html: reply.html.length > MAX_HTML ? '' : reply.html,
    title: str(reply.title, 1024),
    site: str(reply.site, 256),
    lang: /^[A-Za-z]{2,3}(-[A-Za-z0-9]{1,8})*$/.test(str(reply.lang, 35)) ? str(reply.lang, 35) : '',
    dir: parseDir(reply.dir),
    private: reply.private === true,
    offline: reply.offline === true,
    saved: reply.saved === true,
    savedMs: num(reply.savedMs),
    item: parseItem(reply.item),
  };
}

export function parsePrefs(reply: unknown): ReaderPrefs {
  const r = isObj(reply) ? reply : {};
  const theme = THEMES.includes(r.theme as ThemeChoice) ? (r.theme as ThemeChoice) : DEFAULT_PREFS.theme;
  const font: FontChoice = r.font === 'sans' || r.font === 'serif' ? r.font : DEFAULT_PREFS.font;
  const align: AlignChoice = r.align === 'justify' || r.align === 'start' ? r.align : DEFAULT_PREFS.align;
  const int = (v: unknown, lo: number, hi: number, d: number) =>
    typeof v === 'number' && Number.isFinite(v) ? clamp(Math.round(v), lo, hi) : d;
  return {
    theme,
    font,
    size: int(r.size, MIN_SIZE, MAX_SIZE, DEFAULT_PREFS.size),
    width: int(r.width, 0, 2, DEFAULT_PREFS.width),
    spacing: int(r.spacing, 0, 2, DEFAULT_PREFS.spacing),
    align,
  };
}

/** The theme after |t| (the "T" key). */
export function nextTheme(t: ThemeChoice): ThemeChoice {
  return THEMES[(THEMES.indexOf(t) + 1) % THEMES.length]!;
}

/** The theme the page shows: System follows the browser's light / dark mode. */
export function effectiveTheme(t: ThemeChoice, systemDark: boolean): Exclude<ThemeChoice, 'system'> {
  return t === 'system' ? (systemDark ? 'dark' : 'light') : t;
}

// Reading speed in characters per minute (the table Firefox's reader view uses; Persian and Urdu read like Arabic).
const CPM: Record<string, number> = {
  ar: 612, de: 920, es: 1025, en: 987, fi: 1078, fr: 998, he: 833, it: 950, jw: 357, nl: 978, pl: 916, pt: 913,
  ru: 986, sk: 885, sv: 917, tr: 1054, zh: 255, fa: 612, ur: 612,
};

/** Minutes to read |chars| characters of language |lang| (at least 1). Matches EstimateMinutes (C++). */
export function estimateMinutes(chars: number, lang: string): number {
  const cpm = CPM[lang.toLowerCase().split(/[-_]/)[0] ?? ''] ?? CPM.en!;
  return Math.max(1, Math.round(chars / cpm));
}

const RTL_CHARS = /[֐-׿؀-ۿ܀-ݏݐ-ݿࢠ-ࣿיִ-﷿ﹰ-﻿]/g;
const ARABIC_CHARS = /[؀-ۿݐ-ݿࢠ-ࣿﭐ-﷿ﹰ-﻿]/g;
const LETTERS = /\p{L}/gu;

/** "rtl" when most letters of |sample| are Hebrew / Arabic script, else "ltr". */
export function detectDir(sample: string): 'ltr' | 'rtl' {
  const text = sample.slice(0, 4000);
  const letters = text.match(LETTERS)?.length ?? 0;
  const rtl = text.match(RTL_CHARS)?.length ?? 0;
  return letters > 0 && rtl / letters > 0.4 ? 'rtl' : 'ltr';
}

/** True when |sample| is mostly Arabic script (Arabic, Persian, Urdu): the Arabic fonts and leading apply. */
export function isArabicScript(sample: string, lang: string): boolean {
  if (/^(ar|fa|ur|ps|ku|sd|ug)(-|$)/i.test(lang)) return true;
  const text = sample.slice(0, 4000);
  const letters = text.match(LETTERS)?.length ?? 0;
  const arabic = text.match(ARABIC_CHARS)?.length ?? 0;
  return letters > 0 && arabic / letters > 0.4;
}

/** Scroll position as permille of the scrollable height (1000 when nothing scrolls). */
export function progressOf(scrollTop: number, scrollHeight: number, viewport: number): number {
  const range = scrollHeight - viewport;
  if (range <= 1) return 1000;
  return clamp(Math.round((scrollTop / range) * 1000), 0, 1000);
}

/** The end of the article counts as read from here on (and the item is marked read). */
export const READ_AT = 985;
/** Resume reading position only between these (not at the very top, not at the end). */
export function resumes(permille: number): boolean {
  return permille >= 20 && permille < READ_AT;
}

// ------------------------------------------------------------------ article allowlist

/** Elements kept as they are (attributes filtered with attrAllowed). */
const KEEP = new Set([
  'a', 'abbr', 'b', 'bdi', 'bdo', 'blockquote', 'br', 'caption', 'cite', 'code', 'col', 'colgroup', 'dd', 'del',
  'details', 'dfn', 'div', 'dl', 'dt', 'em', 'figcaption', 'figure', 'h1', 'h2', 'h3', 'h4', 'h5', 'h6', 'hr', 'i',
  'img', 'ins', 'kbd', 'li', 'mark', 'ol', 'p', 'pre', 'q', 's', 'samp', 'section', 'article', 'small', 'span',
  'strong', 'sub', 'summary', 'sup', 'table', 'tbody', 'td', 'tfoot', 'th', 'thead', 'time', 'tr', 'u', 'ul', 'var',
  'wbr', 'header', 'footer', 'aside', 'main', 'center', 'font', 'big', 'tt', 'strike',
]);
/** Elements dropped with everything in them. */
const DROP = new Set([
  'script', 'style', 'noscript', 'template', 'iframe', 'frame', 'frameset', 'object', 'embed', 'applet', 'form',
  'input', 'button', 'select', 'option', 'textarea', 'svg', 'math', 'canvas', 'video', 'audio', 'source', 'track',
  'link', 'meta', 'base', 'title', 'head', 'dialog', 'portal', 'slot', 'map', 'area', 'nav', 'label', 'fieldset',
  'legend', 'output', 'progress', 'meter', 'datalist', 'optgroup', 'param', 'picture-in-picture',
]);

export type TagRule = 'keep' | 'drop' | 'unwrap';

/** What happens to an element: kept, dropped with its contents, or replaced by its children. */
export function tagRule(tag: string): TagRule {
  const t = tag.toLowerCase();
  if (DROP.has(t)) return 'drop';
  if (KEEP.has(t)) return 'keep';
  return 'unwrap';
}

const ATTRS: Record<string, readonly string[]> = {
  a: ['href', 'title'],
  img: ['src', 'alt', 'title', 'width', 'height'],
  td: ['colspan', 'rowspan'],
  th: ['colspan', 'rowspan', 'scope'],
  col: ['span'],
  colgroup: ['span'],
  ol: ['start', 'reversed', 'type'],
  li: ['value'],
  time: ['datetime'],
  abbr: ['title'],
  q: ['cite'],
  blockquote: [],
  details: ['open'],
};
const GLOBAL_ATTRS = ['dir', 'lang'];

/**
 * The cleaned value of attribute |name| on |tag|, or null to drop it. URLs must be absolute http(s) (img: https or
 * a data: image); sizes are small numbers.
 */
export function attrValue(tag: string, name: string, value: string): string | null {
  const t = tag.toLowerCase();
  const n = name.toLowerCase();
  if (GLOBAL_ATTRS.includes(n)) {
    if (n === 'dir') return parseDir(value) || null;
    return /^[A-Za-z]{2,3}(-[A-Za-z0-9]{1,8})*$/.test(value) ? value : null;
  }
  if (!(ATTRS[t] ?? []).includes(n)) return null;
  switch (n) {
    case 'href':
      return isWebUrl(value) ? value : null;
    case 'src':
      return imageSrc(value);
    case 'cite':
      return isWebUrl(value) ? value : null;
    case 'width':
    case 'height':
    case 'colspan':
    case 'rowspan':
    case 'span':
    case 'start':
    case 'value': {
      const v = value.trim();
      return /^-?\d{1,5}$/.test(v) ? v : null;
    }
    case 'type':
      return /^[1aAiI]$/.test(value) ? value : null;
    case 'reversed':
    case 'open':
      return '';
    case 'scope':
      return /^(row|col|rowgroup|colgroup)$/.test(value) ? value : null;
    case 'datetime':
      return value.slice(0, 64);
    default:
      return value.slice(0, 512);
  }
}

/** An image source the reader may load: https, or a small inline raster image. */
export function imageSrc(value: string): string | null {
  const v = value.trim();
  if (/^data:image\/(png|jpe?g|gif|webp|avif);base64,[A-Za-z0-9+/=\s]+$/i.test(v)) return v.length <= 512 * 1024 ? v : null;
  try {
    const u = new URL(v);
    return u.protocol === 'https:' && v.length <= 4096 ? u.href : null;
  } catch {
    return null;
  }
}

/** The largest candidate of a srcset (for images whose src is a placeholder). */
export function bestFromSrcset(srcset: string, base?: string): string | null {
  let best: { url: string; w: number } | null = null;
  for (const part of srcset.split(/,\s+/)) {
    const [url, desc = '1x'] = part.trim().split(/\s+/);
    if (!url) continue;
    const m = /^(\d+(?:\.\d+)?)([wx])$/.exec(desc);
    const w = m ? Number(m[1]) * (m[2] === 'x' ? 1000 : 1) : 1;
    if (!best || w > best.w) best = { url, w };
  }
  if (!best) return null;
  let url = best.url;
  if (base) {
    try {
      url = new URL(url, base).href;
    } catch {
      /* Kept as it is (refused below unless absolute). */
    }
  }
  return imageSrc(url);
}

/** How a click on an article link opens: here, a background tab, a foreground tab or a new window. */
export function linkDisposition(e: { button: number; ctrlKey: boolean; metaKey: boolean; shiftKey: boolean }): string {
  if (e.button === 1 || e.ctrlKey || e.metaKey) return e.shiftKey ? 'tab' : 'background';
  if (e.shiftKey) return 'window';
  return 'current';
}

/** "12 min read" / "1 min read". */
export function minutesLabel(m: number): string {
  return `${Math.max(1, m)} min read`;
}

/** Host without "www." for the header ("example.com"). */
export function siteOf(url: string): string {
  try {
    return new URL(url).hostname.replace(/^www\./, '');
  } catch {
    return '';
  }
}

const TITLE_SEPARATORS = [' | ', ' - ', ' – ', ' — ', ' · ', ' :: ', ' » '];

/**
 * |title| without the site name many sites add ("The story | Example News", "Example News - The story") when the
 * name is |site| or the page's host; the browser's rule too (app/features/readinglist/core/page_snapshot.cc).
 */
export function stripSiteName(title: string, site: string, url: string): string {
  const names = [site, siteOf(url)].map((n) => n.trim().toLowerCase()).filter(Boolean);
  const lower = title.toLowerCase();
  for (const sep of TITLE_SEPARATORS) {
    for (const name of names) {
      if (lower.length <= sep.length + name.length) continue;
      if (lower.endsWith(sep + name)) return title.slice(0, title.length - sep.length - name.length);
      if (lower.startsWith(name + sep)) return title.slice(name.length + sep.length);
    }
  }
  return title;
}
