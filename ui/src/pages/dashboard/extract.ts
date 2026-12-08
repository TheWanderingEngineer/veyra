// Reading values out of what the browser fetched for the Dashboard (WRK-005): a JSON path ("data.price",
// "items[0].name"), numbers as web pages write them ("1.299,00 €"), text cleanup, change and alert rules, and a CSS
// selector for an element picked on a page. Pure (no DOM: the selector code works on any element-like object), unit
// tested in tests/dashboard.test.mjs; no imports.

// ---------------------------------------------------------------- JSON path

/** "data.items[0]['a b'].price" -> ['data', 'items', 0, 'a b', 'price']; a leading "$." is allowed. null if malformed. */
export function parsePath(path: string): (string | number)[] | null {
  let s = path.trim();
  if (s.startsWith('$')) s = s.slice(1);
  const out: (string | number)[] = [];
  let i = 0;
  while (i < s.length) {
    const c = s[i]!;
    if (c === '.') {
      i++;
      if (i >= s.length || s[i] === '.' || s[i] === '[') return null;
      continue;
    }
    if (c === '[') {
      const close = s.indexOf(']', i);
      if (close < 0) return null;
      const inner = s.slice(i + 1, close).trim();
      i = close + 1;
      const q = /^(['"])(.*)\1$/.exec(inner);
      if (q) out.push(q[2]!);
      else if (/^-?\d+$/.test(inner)) out.push(Number(inner));
      else return null;
      continue;
    }
    let j = i;
    while (j < s.length && s[j] !== '.' && s[j] !== '[') j++;
    out.push(s.slice(i, j).trim());
    i = j;
  }
  return out;
}

/** The value at |path| in |data| (negative indexes count from the end), or undefined. */
export function getPath(data: unknown, path: string): unknown {
  const steps = parsePath(path);
  if (!steps) return undefined;
  let cur: unknown = data;
  for (const step of steps) {
    if (cur === null || cur === undefined) return undefined;
    if (typeof step === 'number') {
      if (!Array.isArray(cur)) return undefined;
      cur = cur[step < 0 ? cur.length + step : step];
    } else if (typeof cur === 'object' && Object.prototype.hasOwnProperty.call(cur, step)) {
      cur = (cur as Record<string, unknown>)[step];
    } else if (Array.isArray(cur) && step === 'length') {
      cur = cur.length;
    } else {
      return undefined;
    }
  }
  return cur;
}

/** A JSON value as one line of text (numbers and strings as they are; objects shortened). */
export function valueText(v: unknown): string {
  if (v === undefined) return '';
  if (v === null) return 'null';
  if (typeof v === 'string') return cleanText(v);
  if (typeof v === 'number' || typeof v === 'boolean') return String(v);
  return cleanText(JSON.stringify(v));
}

// ---------------------------------------------------------------- numbers and text

/** Whitespace collapsed, trimmed, at most |max| characters. */
export function cleanText(s: string, max = 500): string {
  const t = s.replace(/[\s ​]+/g, ' ').trim();
  return t.length > max ? `${t.slice(0, max - 1)}…` : t;
}

/**
 * The first number in |text| as a page shows it: "1,299.00", "1.299,00", "12 345,67", "€ 18.99", "−3.5 %", "$1.2K" is
 * 1.2 (suffixes are not scaled). Both separators: the last one is the decimal point; one separator used twice or
 * more: thousands; a single comma before exactly three digits: thousands; otherwise a decimal point.
 */
export function parseNumber(text: string): number | null {
  // Separators only between digits; a space or apostrophe only before a group of exactly three.
  const m = /([-−–]?)\s*(\d+(?:[.,]\d+|[ '  ]\d{3}(?!\d))*)/.exec(text);
  if (!m) return null;
  const neg = m[1] !== '';
  let s = m[2]!.replace(/[\s'  ]/g, '');
  const dots = (s.match(/\./g) ?? []).length;
  const commas = (s.match(/,/g) ?? []).length;
  if (dots && commas) {
    const dec = s.lastIndexOf('.') > s.lastIndexOf(',') ? '.' : ',';
    const thou = dec === '.' ? ',' : '.';
    s = s.split(thou).join('').replace(dec, '.');
  } else if (commas) {
    s = commas > 1 || /,\d{3}$/.test(s) ? s.replace(/,/g, '') : s.replace(',', '.');
  } else if (dots > 1) {
    s = s.replace(/\./g, '');
  }
  const n = Number(s);
  if (!Number.isFinite(n)) return null;
  return neg ? -n : n;
}

/** |n| with |decimals| places (-1: as many as it has, at most 8) and the locale's grouping. */
export function formatNumber(n: number, decimals = -1, locale?: string): string {
  const opts: Intl.NumberFormatOptions =
    decimals >= 0 ? { minimumFractionDigits: decimals, maximumFractionDigits: decimals } : { maximumFractionDigits: Math.abs(n) >= 100 ? 2 : 8 };
  return new Intl.NumberFormat(locale, opts).format(n);
}

/** A price-like number: 2 places from 1 up, more significant digits below (0.0001234). */
export function formatPrice(n: number, locale?: string): string {
  const abs = Math.abs(n);
  const opts: Intl.NumberFormatOptions =
    abs >= 1 || abs === 0 ? { minimumFractionDigits: 2, maximumFractionDigits: 2 } : { maximumSignificantDigits: 4 };
  return new Intl.NumberFormat(locale, opts).format(n);
}

// ---------------------------------------------------------------- change rules

export type NotifyRule = 'off' | 'change' | 'below' | 'above' | 'contains';

/**
 * Whether a watched value that went from |prev| to |next| should notify under |rule|: "change" on any change,
 * "below" / "above" when the number crosses the threshold (not again while it stays there), "contains" when the
 * text starts to contain the threshold text (case-insensitive). Never for the first value seen (prev null).
 */
export function shouldNotify(rule: NotifyRule, threshold: string, prev: string | null, next: string): boolean {
  if (rule === 'off' || prev === null || prev === next) return false;
  if (rule === 'change') return true;
  if (rule === 'contains') {
    const t = threshold.trim().toLowerCase();
    return !!t && next.toLowerCase().includes(t) && !prev.toLowerCase().includes(t);
  }
  const limit = parseNumber(threshold);
  const a = parseNumber(prev);
  const b = parseNumber(next);
  if (limit === null || b === null) return false;
  if (rule === 'below') return b < limit && (a === null || a >= limit);
  return b > limit && (a === null || a <= limit);
}

/** Up, down or same for two shown values (by their numbers; "" when either has none). */
export function direction(prev: string | null, next: string): 'up' | 'down' | '' {
  if (prev === null) return '';
  const a = parseNumber(prev);
  const b = parseNumber(next);
  if (a === null || b === null || a === b) return '';
  return b > a ? 'up' : 'down';
}

// ---------------------------------------------------------------- CSS selectors for a picked element

/** What selectorFor needs of an element (a DOM Element has all of it). */
export interface ElementLike {
  tagName: string;
  id: string;
  classList: Iterable<string>;
  parentElement: ElementLike | null;
  children: ArrayLike<ElementLike>;
}

/** CSS.escape for identifiers (the subset ids and class names need). */
export function cssIdent(s: string): string {
  let out = '';
  for (let i = 0; i < s.length; i++) {
    const c = s[i]!;
    const code = c.charCodeAt(0);
    if (/[a-zA-Z_\u0080-￿-]/.test(c) || (/\d/.test(c) && i > 0 && !(i === 1 && s[0] === '-'))) out += c;
    else if (/\d/.test(c)) out += `\\${code.toString(16)} `;
    else out += `\\${c}`;
  }
  return out;
}

const STATE = /^(active|current|selected|open|opened|closed|hover|focus|focused|visible|hidden|show|shown|in|fade|disabled|loading|loaded|ready|js|no-js)$|^(is|has)-/i;
/** A class or id that is likely the same on the next visit (not generated, not a state). */
export function isStableName(s: string): boolean {
  if (!/^[a-zA-Z][\w-]{0,40}$/.test(s) || STATE.test(s)) return false;
  if (/^(css|sc|jsx|svelte|astro|emotion|styled|chakra|tw)-/i.test(s)) return false;
  if (/\d{3,}/.test(s) || /[0-9][a-zA-Z]+[0-9]/.test(s)) return false;
  return (s.match(/[A-Z]/g) ?? []).length < 4 || /^[A-Z][a-z]+([A-Z][a-z]+)*$/.test(s);
}

function step(el: ElementLike): string {
  const tag = el.tagName.toLowerCase();
  const classes = [...el.classList].filter(isStableName).slice(0, 2);
  let s = tag + classes.map((c) => `.${cssIdent(c)}`).join('');
  const parent = el.parentElement;
  if (parent) {
    const same = Array.from(parent.children).filter((c) => c.tagName === el.tagName);
    const matching = same.filter((c) => classes.every((k) => [...c.classList].includes(k)));
    if (matching.length > 1) s += `:nth-of-type(${same.indexOf(el) + 1})`;
  }
  return s;
}

/**
 * A selector that finds |el| in its document again: the closest ancestor with a stable id (or the document's body)
 * and the steps down from it (tag, up to two stable classes, :nth-of-type where siblings look alike), then shortened
 * from the top while |count(selector)| still finds exactly one element. |count| is document.querySelectorAll's
 * length in the page; without it nothing is shortened.
 */
export function selectorFor(el: ElementLike, count?: (selector: string) => number): string {
  const steps: string[] = [];
  let cur: ElementLike | null = el;
  while (cur) {
    const tag = cur.tagName.toLowerCase();
    if (tag === 'body' || tag === 'html') {
      steps.unshift(tag);
      break;
    }
    if (cur.id && isStableName(cur.id) && (!count || count(`#${cssIdent(cur.id)}`) === 1)) {
      steps.unshift(`#${cssIdent(cur.id)}`);
      break;
    }
    steps.unshift(step(cur));
    cur = cur.parentElement;
  }
  if (!count) return steps.join(' > ');
  // Shorter is sturdier: drop steps from the top while it still names exactly this one element.
  let best = steps;
  for (let k = 1; k < steps.length; k++) {
    const shorter = steps.slice(k);
    if (count(shorter.join(' > ')) === 1) best = shorter;
    else break;
  }
  return best.join(' > ');
}
