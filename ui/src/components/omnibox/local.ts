// Omnibox logic that runs on the device without the bridge (lazy chunk, with the dropdown): keyword lookup for the
// "Search YouTube" chip (OMN-006) and quick answers (OMN-010: calculator and unit conversions, computed locally).
// No imports, so `npm test` loads it directly (tests/omnibox.test.mjs).
//
// The keyword list comes from `search.keywords` (docs/bridge/search.md). This module only decides when the chip
// appears; what Enter opens is resolved by the browser process (app/core/url_input.h), which is authoritative.

export interface Keyword {
  keyword: string;
  name: string;
}

const isObj = (v: unknown): v is Record<string, unknown> => typeof v === 'object' && v !== null && !Array.isArray(v);
/** Same character rules as the native side (url_input.h); anything else is dropped. */
const KEYWORD = /^[a-z0-9._-]{1,32}$/;

/** Search keywords from a `search.keywords` reply (plain bookmark keywords open a page: no chip for them). */
export function parseKeywords(reply: unknown): Keyword[] {
  if (!isObj(reply) || !Array.isArray(reply.keywords)) throw new Error('malformed search.keywords reply');
  const out: Keyword[] = [];
  for (const k of reply.keywords) {
    if (!isObj(k) || typeof k.keyword !== 'string' || typeof k.name !== 'string' || k.search !== true) continue;
    if (!KEYWORD.test(k.keyword) || out.some((o) => o.keyword === k.keyword)) continue;
    out.push({ keyword: k.keyword, name: k.name.slice(0, 64) || k.keyword });
  }
  return out;
}

/** The search keyword |text| is exactly (one word, any case), or null. */
export function keywordFor(text: string, keywords: readonly Keyword[]): Keyword | null {
  const word = text.trim().toLowerCase();
  if (!word || /\s/.test(word)) return null;
  return keywords.find((k) => k.keyword === word) ?? null;
}

/** Search suggestions from a `search.suggest` reply: strings only, trimmed, no control characters, at most 8. */
export function parseRemote(reply: unknown): string[] {
  if (!isObj(reply) || !Array.isArray(reply.items)) throw new Error('malformed search.suggest reply');
  const out: string[] = [];
  for (const s of reply.items) {
    // eslint-disable-next-line no-control-regex
    if (typeof s !== 'string' || !s.trim() || s.length > 256 || /[\u0000-\u001f\u007f]/.test(s)) continue;
    if (!out.includes(s.trim())) out.push(s.trim());
    if (out.length >= 8) break;
  }
  return out;
}

// ------------------------------------------------------------------ quick answers (OMN-010)

/** Formats a result: up to 10 significant digits, no exponent for ordinary sizes. */
export function formatNumber(n: number): string {
  if (!Number.isFinite(n)) return '';
  if (Object.is(n, -0)) n = 0;
  const abs = Math.abs(n);
  if (abs !== 0 && (abs >= 1e15 || abs < 1e-9)) return n.toPrecision(10).replace(/\.?0+e/, 'e');
  return String(Number(n.toPrecision(10)));
}

/**
 * Evaluates arithmetic: numbers, + - * / % ^ (power, right-associative), parentheses, unary minus. Returns null for
 * anything else (no identifiers, no eval). Division by zero and overflow give null.
 */
export function evaluate(expr: string): number | null {
  const src = expr.replace(/\s+/g, '').replace(/×/g, '*').replace(/÷/g, '/');
  if (!src || src.length > 200) return null;
  let i = 0;
  const peek = () => src[i];
  const number = (): number | null => {
    const m = /^(\d+\.?\d*|\.\d+)(e[+-]?\d+)?/i.exec(src.slice(i));
    if (!m) return null;
    i += m[0].length;
    return Number(m[0]);
  };
  let depth = 0;
  const primary = (): number | null => {
    if (peek() === '(') {
      if (++depth > 32) return null;
      i++;
      const v = sum();
      if (v === null || peek() !== ')') return null;
      i++;
      depth--;
      return v;
    }
    if (peek() === '-' || peek() === '+') {
      const neg = src[i++] === '-';
      const v = power();
      return v === null ? null : neg ? -v : v;
    }
    return number();
  };
  const power = (): number | null => {
    const base = primary();
    if (base === null) return null;
    if (peek() !== '^') return base;
    i++;
    const exp = power();
    return exp === null ? null : base ** exp;
  };
  const product = (): number | null => {
    let v = power();
    while (v !== null && (peek() === '*' || peek() === '/' || peek() === '%')) {
      const op = src[i++];
      const r = power();
      if (r === null) return null;
      if ((op === '/' || op === '%') && r === 0) return null;
      v = op === '*' ? v * r : op === '/' ? v / r : v % r;
    }
    return v;
  };
  const sum = (): number | null => {
    let v = product();
    while (v !== null && (peek() === '+' || peek() === '-')) {
      const op = src[i++];
      const r = product();
      if (r === null) return null;
      v = op === '+' ? v + r : v - r;
    }
    return v;
  };
  const v = sum();
  return v !== null && i === src.length && Number.isFinite(v) ? v : null;
}

// Unit factors to a base unit per dimension (length: metre, mass: kilogram, volume: litre). Temperatures convert
// with offsets below.
const UNITS: Record<string, [dim: string, factor: number, label: string]> = {
  mm: ['len', 0.001, 'mm'], cm: ['len', 0.01, 'cm'], m: ['len', 1, 'm'], km: ['len', 1000, 'km'],
  in: ['len', 0.0254, 'in'], inch: ['len', 0.0254, 'in'], inches: ['len', 0.0254, 'in'],
  ft: ['len', 0.3048, 'ft'], feet: ['len', 0.3048, 'ft'], foot: ['len', 0.3048, 'ft'],
  yd: ['len', 0.9144, 'yd'], mi: ['len', 1609.344, 'mi'], mile: ['len', 1609.344, 'mi'], miles: ['len', 1609.344, 'mi'],
  mg: ['mass', 1e-6, 'mg'], g: ['mass', 0.001, 'g'], kg: ['mass', 1, 'kg'], t: ['mass', 1000, 't'],
  oz: ['mass', 0.028349523125, 'oz'], lb: ['mass', 0.45359237, 'lb'], lbs: ['mass', 0.45359237, 'lb'],
  ml: ['vol', 0.001, 'ml'], l: ['vol', 1, 'l'], gal: ['vol', 3.785411784, 'gal'], floz: ['vol', 0.0295735295625, 'fl oz'],
  c: ['temp', 0, '°C'], '°c': ['temp', 0, '°C'], f: ['temp', 0, '°F'], '°f': ['temp', 0, '°F'], k: ['temp', 0, 'K'],
};

const toKelvin = (v: number, u: string) => (u === 'k' ? v : u.endsWith('f') ? (v - 32) * (5 / 9) + 273.15 : v + 273.15);
const fromKelvin = (v: number, u: string) => (u === 'k' ? v : u.endsWith('f') ? (v - 273.15) * (9 / 5) + 32 : v - 273.15);

/** "10 km in mi", "5 kg to lb", "100 f to c": the converted value with its unit, or null. */
export function convert(text: string): string | null {
  const m = /^\s*(-?\d+(?:\.\d+)?)\s*([a-z°]+)\s+(?:in|to|as)\s+([a-z°]+)\s*$/i.exec(text);
  if (!m) return null;
  const value = Number(m[1]);
  const from = m[2].toLowerCase();
  const to = m[3].toLowerCase();
  const a = UNITS[from];
  const b = UNITS[to];
  if (!a || !b || a[0] !== b[0]) return null;
  const result = a[0] === 'temp' ? fromKelvin(toKelvin(value, from), to) : (value * a[1]) / b[1];
  const s = formatNumber(result);
  return s ? `${s} ${b[2]}` : null;
}

/**
 * The quick answer for |text|, or null: "=2^10" (or plain arithmetic with an operator, like "12*7") -> "1024";
 * unit conversions -> "6.213711922 mi". Plain numbers and single words never produce an answer.
 */
export function quickAnswer(text: string): string | null {
  const t = text.trim();
  if (t.startsWith('=')) {
    const v = evaluate(t.slice(1));
    return v === null ? null : formatNumber(v);
  }
  if (/^[\d\s.+\-*/^%()×÷]+$/.test(t) && /\d\s*[+\-*/^%×÷]\s*[\d(.-]/.test(t)) {
    const v = evaluate(t);
    return v === null ? null : formatNumber(v);
  }
  return convert(t);
}
