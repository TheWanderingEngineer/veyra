// The rich-text model of the canvas (WRK-003): text boxes, sticky notes and shapes hold `Rich`, never HTML. Blocks
// (paragraph, heading 1-3, bulleted / numbered list item) of runs with marks (bold, italic, underline, strikethrough,
// size, font, color, highlight). This file is the model and its validation (loaded with the page); the editing
// operations and the HTML sanitizer are richops.ts (the lazily loaded editing chunk). Pure, unit tested
// (tests/canvas.test.mjs).

export type FontKey = 'sans' | 'serif' | 'mono' | 'hand';
export const FONTS: readonly FontKey[] = ['sans', 'serif', 'mono', 'hand'];
export interface Marks {
  b?: true;
  i?: true;
  u?: true;
  s?: true;
  /** Font size in px (6..200). */
  sz?: number;
  f?: FontKey;
  /** Text color: a palette token (TOKENS) or #rrggbb. */
  c?: string;
  /** Highlight: a palette token or #rrggbb. */
  h?: string;
}
export type MarkKey = keyof Marks;
export interface Run extends Marks {
  t: string;
}
export type BlockKind = 'p' | 'h1' | 'h2' | 'h3' | 'ul' | 'ol';
export const BLOCK_KINDS: readonly BlockKind[] = ['p', 'h1', 'h2', 'h3', 'ul', 'ol'];
export type Align = 'c' | 'e';
export interface Block {
  k: BlockKind;
  /** Alignment: centered or end (start when absent). */
  a?: Align;
  /** List nesting level 0..4 (lists only). */
  l?: number;
  r: Run[];
}
export type Rich = Block[];
/** A place in the text: block index and character offset in that block. */
export interface Pos {
  b: number;
  o: number;
}

export const MAX_TEXT = 100_000;
export const MAX_BLOCKS = 5_000;
export const MARK_KEYS: readonly MarkKey[] = ['b', 'i', 'u', 's', 'sz', 'f', 'c', 'h'];
export const TOKENS = ['ink', 'grey', 'red', 'orange', 'yellow', 'green', 'teal', 'blue', 'purple', 'pink', 'accent'] as const;
export const isColor = (v: unknown): v is string =>
  typeof v === 'string' && ((TOKENS as readonly string[]).includes(v) || /^#[0-9a-f]{6}$/.test(v));
export const isList = (k: BlockKind) => k === 'ul' || k === 'ol';
export const clampSize = (n: number) => Math.min(200, Math.max(6, Math.round(n)));

export const emptyRich = (): Rich => [{ k: 'p', r: [] }];
export const blockText = (b: Block) => b.r.map((r) => r.t).join('');
export const blockLen = (b: Block) => b.r.reduce((n, r) => n + r.t.length, 0);
export const plainText = (rich: Rich) => rich.map(blockText).join('\n');
export const isEmpty = (rich: Rich) => rich.every((b) => blockLen(b) === 0) && rich.length <= 1;

export function marksOf(r: Marks): Marks {
  const m: Marks = {};
  for (const k of MARK_KEYS) if (r[k] !== undefined) (m as Record<string, unknown>)[k] = r[k];
  return m;
}
export const sameMarks = (a: Marks, b: Marks) => MARK_KEYS.every((k) => a[k] === b[k]);

/** Merges neighbouring runs with equal marks and drops empty runs. */
export function normRuns(runs: Run[]): Run[] {
  const out: Run[] = [];
  for (const r of runs) {
    if (!r.t) continue;
    const last = out[out.length - 1];
    if (last && sameMarks(last, r)) out[out.length - 1] = { ...last, t: last.t + r.t };
    else out.push(r);
  }
  return out;
}
export const withRuns = (b: Block, r: Run[]): Block => ({ ...b, r: normRuns(r) });

export const cmpPos = (a: Pos, b: Pos) => a.b - b.b || a.o - b.o;
export const ordered = (a: Pos, b: Pos): [Pos, Pos] => (cmpPos(a, b) <= 0 ? [a, b] : [b, a]);
export const endPos = (rich: Rich): Pos => ({ b: rich.length - 1, o: blockLen(rich[rich.length - 1]!) });
/** Clamps |p| into |rich|. */
export function clampPos(rich: Rich, p: Pos): Pos {
  const b = Math.min(Math.max(0, p.b), rich.length - 1);
  return { b, o: Math.min(Math.max(0, p.o), blockLen(rich[b]!)) };
}

export function validMark(key: MarkKey, v: unknown): boolean {
  if (key === 'sz') return typeof v === 'number' && Number.isFinite(v);
  if (key === 'f') return FONTS.includes(v as FontKey);
  if (key === 'c' || key === 'h') return isColor(v);
  return v === true;
}

/** Validates stored rich text; null when it is not rich text at all. Bad parts are dropped, never thrown. */
export function parseRich(v: unknown): Rich | null {
  if (!Array.isArray(v)) return null;
  const out: Rich = [];
  let total = 0;
  for (const raw of v.slice(0, MAX_BLOCKS)) {
    if (typeof raw !== 'object' || raw === null) continue;
    const o = raw as Record<string, unknown>;
    const b: Block = { k: BLOCK_KINDS.includes(o.k as BlockKind) ? (o.k as BlockKind) : 'p', r: [] };
    if (o.a === 'c' || o.a === 'e') b.a = o.a;
    if (isList(b.k) && typeof o.l === 'number' && o.l >= 1) b.l = Math.min(4, Math.floor(o.l));
    for (const rr of Array.isArray(o.r) ? o.r : []) {
      if (typeof rr !== 'object' || rr === null || typeof (rr as Run).t !== 'string') continue;
      const src = rr as Record<string, unknown>;
      const t = (src.t as string).replace(/[\r\n]/g, ' ').slice(0, Math.max(0, MAX_TEXT - total));
      if (!t) continue;
      total += t.length;
      const run: Run = { t };
      for (const k of MARK_KEYS) {
        const val = src[k];
        if (val === undefined) continue;
        if (k === 'sz' && typeof val === 'number' && Number.isFinite(val)) run.sz = clampSize(val);
        else if (k !== 'sz' && validMark(k, val)) (run as unknown as Record<string, unknown>)[k] = val;
      }
      b.r.push(run);
    }
    b.r = normRuns(b.r);
    out.push(b);
  }
  return out.length ? out : emptyRich();
}
