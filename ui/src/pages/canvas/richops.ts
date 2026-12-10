// Editing operations on canvas rich text (WRK-003) and the sanitizer that turns a DOM tree (the editor's own, or HTML
// pasted from elsewhere) into the model. Pure and unit tested (tests/canvas.test.mjs). Part of the lazily loaded
// editing chunk (lazy.ts): a canvas that is only looked at never needs it.
import {
  FONTS, MAX_BLOCKS, MAX_TEXT, MARK_KEYS, blockLen, blockText, clampPos, clampSize, cmpPos, emptyRich, endPos,
  isColor, isList, marksOf, normRuns, ordered, validMark, withRuns,
  type Align, type Block, type BlockKind, type FontKey, type MarkKey, type Marks, type Pos, type Rich, type Run,
} from './rich';

/** The runs split at offset |o|. */
export function splitRuns(runs: Run[], o: number): [Run[], Run[]] {
  const left: Run[] = [];
  const right: Run[] = [];
  let at = 0;
  for (const r of runs) {
    const end = at + r.t.length;
    if (end <= o) left.push(r);
    else if (at >= o) right.push(r);
    else {
      left.push({ ...r, t: r.t.slice(0, o - at) });
      right.push({ ...r, t: r.t.slice(o - at) });
    }
    at = end;
  }
  return [left, right];
}

/** The text between |s| and |e| as blocks (the first and last may be partial). */
export function fragment(rich: Rich, s: Pos, e: Pos): Rich {
  [s, e] = ordered(s, e);
  const out: Rich = [];
  for (let i = s.b; i <= e.b; i++) {
    const b = rich[i]!;
    let r = b.r;
    if (i === e.b) r = splitRuns(r, e.o)[0];
    if (i === s.b) r = splitRuns(r, s.o)[1];
    out.push({ ...b, r });
  }
  return out;
}

/** Removes the text between |s| and |e|; the first block keeps its kind. */
export function deleteRange(rich: Rich, s: Pos, e: Pos): { rich: Rich; pos: Pos } {
  [s, e] = ordered(s, e);
  const first = rich[s.b]!;
  const left = splitRuns(first.r, s.o)[0];
  const right = splitRuns(rich[e.b]!.r, e.o)[1];
  const merged = withRuns(first, [...left, ...right]);
  return { rich: [...rich.slice(0, s.b), merged, ...rich.slice(e.b + 1)], pos: { b: s.b, o: s.o } };
}

/** Inserts blocks |frag| at |p| (the first and last fragment blocks join the text around |p|). */
export function insertFragment(rich: Rich, p: Pos, frag: Rich): { rich: Rich; pos: Pos } {
  if (!frag.length) return { rich, pos: p };
  const cur = rich[p.b]!;
  const [left, right] = splitRuns(cur.r, p.o);
  if (frag.length === 1) {
    const ins = frag[0]!.r;
    const n = ins.reduce((x, r) => x + r.t.length, 0);
    // Pasting a whole list item or heading into an empty paragraph takes its kind.
    const kind = cur.k === 'p' && !left.length && !right.length ? { k: frag[0]!.k, ...(frag[0]!.l ? { l: frag[0]!.l } : {}) } : {};
    return { rich: [...rich.slice(0, p.b), withRuns({ ...cur, ...kind }, [...left, ...ins, ...right]), ...rich.slice(p.b + 1)], pos: { b: p.b, o: p.o + n } };
  }
  const head = frag[0]!;
  const tail = frag[frag.length - 1]!;
  const firstBlock = withRuns(left.length ? cur : { ...cur, k: head.k, ...(head.l ? { l: head.l } : {}) }, [...left, ...head.r]);
  const lastBlock = withRuns({ ...tail }, [...tail.r, ...right]);
  const out = [...rich.slice(0, p.b), firstBlock, ...frag.slice(1, -1).map((b) => withRuns(b, b.r)), lastBlock, ...rich.slice(p.b + 1)];
  return { rich: out, pos: { b: p.b + frag.length - 1, o: blockLen(tail) } };
}

/** Inserts plain |text| (newlines split blocks) with |marks| at |p|. */
export function insertText(rich: Rich, p: Pos, text: string, marks: Marks = {}): { rich: Rich; pos: Pos } {
  const lines = text.replace(/\r\n?/g, '\n').split('\n');
  const cur = rich[p.b]!;
  const frag: Rich = lines.map((t, i) => ({ ...(i ? { k: isList(cur.k) ? cur.k : 'p' } : cur), r: t ? [{ ...marks, t }] : [] }) as Block);
  return insertFragment(rich, p, frag);
}

/** Enter at |p|: splits the block. An empty list item leaves the list instead; a heading's new line is a paragraph. */
export function splitBlock(rich: Rich, p: Pos): { rich: Rich; pos: Pos } {
  const cur = rich[p.b]!;
  if (isList(cur.k) && blockLen(cur) === 0) {
    // Enter on an empty item: out one level; at the top level the list ends.
    const { l, ...rest } = cur;
    const out: Block = l ? (l > 1 ? { ...rest, l: l - 1 } : rest) : { ...rest, k: 'p' };
    return { rich: [...rich.slice(0, p.b), out, ...rich.slice(p.b + 1)], pos: p };
  }
  const [left, right] = splitRuns(cur.r, p.o);
  const nextKind: BlockKind = cur.k.startsWith('h') && !right.length ? 'p' : cur.k;
  const second: Block = { ...cur, k: nextKind, r: right };
  if (!isList(nextKind)) delete second.l;
  return { rich: [...rich.slice(0, p.b), withRuns(cur, left), withRuns(second, right), ...rich.slice(p.b + 1)], pos: { b: p.b + 1, o: 0 } };
}

/** Backspace at the start of block |b|: a list item or heading becomes a paragraph first, then joins the one above. */
export function joinBackward(rich: Rich, b: number): { rich: Rich; pos: Pos } {
  const cur = rich[b]!;
  if (cur.k !== 'p') {
    const { l: _l, ...rest } = cur;
    return { rich: [...rich.slice(0, b), { ...rest, k: 'p' }, ...rich.slice(b + 1)], pos: { b, o: 0 } };
  }
  if (b === 0) return { rich, pos: { b: 0, o: 0 } };
  const prev = rich[b - 1]!;
  const o = blockLen(prev);
  return { rich: [...rich.slice(0, b - 1), withRuns(prev, [...prev.r, ...cur.r]), ...rich.slice(b + 1)], pos: { b: b - 1, o } };
}

/** Applies |fn| to the marks of every run inside [s, e). */
export function mapMarks(rich: Rich, s: Pos, e: Pos, fn: (m: Run) => Run): Rich {
  [s, e] = ordered(s, e);
  return rich.map((b, i) => {
    if (i < s.b || i > e.b) return b;
    const from = i === s.b ? s.o : 0;
    const to = i === e.b ? e.o : blockLen(b);
    if (from >= to) return b;
    const [left, rest] = splitRuns(b.r, from);
    const [mid, right] = splitRuns(rest, to - from);
    return withRuns(b, [...left, ...mid.map(fn), ...right]);
  });
}

const runsIn = (rich: Rich, s: Pos, e: Pos): Run[] => fragment(rich, s, e).flatMap((b) => b.r);

/** The marks shared by all text in [s, e); for an empty range, the marks typing there would get. */
export function marksIn(rich: Rich, s: Pos, e: Pos): Marks {
  [s, e] = ordered(s, e);
  if (cmpPos(s, e) === 0) {
    const b = rich[s.b]!;
    if (!b.r.length) return {};
    const [left, right] = splitRuns(b.r, s.o);
    return marksOf(left[left.length - 1] ?? right[0]!);
  }
  const runs = runsIn(rich, s, e);
  if (!runs.length) return {};
  const m = marksOf(runs[0]!);
  for (const r of runs.slice(1)) for (const k of MARK_KEYS) if (m[k] !== r[k]) delete m[k];
  return m;
}

/** Bold, italic, underline or strikethrough on [s, e): removed if all of it has the mark, else added. */
export function toggleMark(rich: Rich, s: Pos, e: Pos, key: 'b' | 'i' | 'u' | 's'): Rich {
  const runs = runsIn(rich, s, e);
  const all = runs.length > 0 && runs.every((r) => r[key]);
  return setMark(rich, s, e, key, all ? undefined : true);
}

/** Sets (or with undefined removes) one mark on [s, e). Invalid values are ignored. */
export function setMark<K extends MarkKey>(rich: Rich, s: Pos, e: Pos, key: K, value: Marks[K] | undefined): Rich {
  if (value !== undefined && !validMark(key, value)) return rich;
  return mapMarks(rich, s, e, (r) => {
    const n = { ...r };
    if (value === undefined) delete n[key];
    else (n as Record<string, unknown>)[key] = key === 'sz' ? clampSize(value as number) : value;
    return n;
  });
}

/** The blocks [bs..be] become |k|; if all already are of kind |k|, they become paragraphs. */
export function setKind(rich: Rich, bs: number, be: number, k: BlockKind): Rich {
  const all = rich.slice(bs, be + 1).every((b) => b.k === k);
  const next: BlockKind = all && k !== 'p' ? 'p' : k;
  return rich.map((b, i) => {
    if (i < bs || i > be) return b;
    const n: Block = { ...b, k: next };
    if (!isList(next)) delete n.l;
    return n;
  });
}

export function setAlign(rich: Rich, bs: number, be: number, a: Align | undefined): Rich {
  return rich.map((b, i) => {
    if (i < bs || i > be) return b;
    const n = { ...b };
    if (a) n.a = a;
    else delete n.a;
    return n;
  });
}

/** Tab / Shift+Tab in a list: nesting level +-1 (0..4). Null when nothing in range is a list. */
export function indent(rich: Rich, bs: number, be: number, d: 1 | -1): Rich | null {
  let any = false;
  const out = rich.map((b, i) => {
    if (i < bs || i > be || !isList(b.k)) return b;
    any = true;
    const l = Math.min(4, Math.max(0, (b.l ?? 0) + d));
    const n = { ...b };
    if (l) n.l = l;
    else delete n.l;
    return n;
  });
  return any ? out : null;
}

/** Markdown-style shortcuts typed at the start of a paragraph ("- ", "1. ", "# "...): the block's new kind. */
export function autoFormat(rich: Rich, p: Pos): { rich: Rich; pos: Pos } | null {
  const b = rich[p.b]!;
  if (b.k !== 'p') return null;
  const k = listMarker(rich, p.b, blockText(b).slice(0, p.o), true);
  if (!k) return null;
  const [, rest] = splitRuns(b.r, p.o);
  return { rich: rich.map((x, i) => (i === p.b ? withRuns(asKind(x, k, rich[p.b - 1]), rest) : x)), pos: { b: p.b, o: 0 } };
}

/**
 * The kind a typed start of a line asks for: "- ", "* ", "+ ", "• ", "– " a bullet; "1. ", "1) ", "1- " a number
 * ("2. " and on only right after a numbered item, which it continues); "# " to "### " a heading. `whole`: the text is
 * exactly the marker and its space; otherwise the marker starts the text and more follows (the Enter shortcut).
 */
export function listMarker(rich: Rich, b: number, text: string, whole: boolean): BlockKind | null {
  const m = (whole ? /^(?:([-*+•–])|(\d{1,3})[.)-]|(#{1,3})) $/ : /^(?:([-*+•–])|(\d{1,3})[.)-]) +\S/).exec(text);
  if (!m) return null;
  if (m[2] && m[2] !== '1' && rich[b - 1]?.k !== 'ol') return null;
  return m[1] ? 'ul' : m[2] ? 'ol' : (`h${m[3]!.length}` as BlockKind);
}

/** Block |x| as kind |k|; a list item takes the nesting level of a list item of the same kind just above it. */
function asKind(x: Block, k: BlockKind, above: Block | undefined): Block {
  const n: Block = { ...x, k };
  delete n.l;
  if (isList(k) && above && isList(above.k) && above.l) n.l = above.l;
  return n;
}

/**
 * Enter at the end of a paragraph that starts with a list marker typed without the shortcut ("1- milk", "- eggs":
 * the space came first, or the text was pasted): it becomes a list item and the new line continues the list.
 */
export function listOnEnter(rich: Rich, p: Pos): { rich: Rich; pos: Pos } | null {
  const b = rich[p.b]!;
  if (b.k !== 'p' || p.o !== blockLen(b)) return null;
  const text = blockText(b);
  const k = listMarker(rich, p.b, text, false);
  if (!k) return null;
  const cut = /^\S+ +/.exec(text)![0].length;
  const [, rest] = splitRuns(b.r, cut);
  const item = withRuns(asKind(b, k, rich[p.b - 1]), rest);
  const next: Block = { ...item, r: [] };
  return { rich: [...rich.slice(0, p.b), item, next, ...rich.slice(p.b + 1)], pos: { b: p.b + 1, o: 0 } };
}

/** Plain text to blocks: lines starting with "- ", "* " or "• " become bullets, "1. " numbers. */
export function fromPlain(text: string, marks: Marks = {}): Rich {
  const lines = text.replace(/\r\n?/g, '\n').slice(0, MAX_TEXT).split('\n').slice(0, MAX_BLOCKS);
  return lines.map((line) => {
    const bullet = /^(\s*)[-*•]\s+(.*)$/.exec(line);
    const num = bullet ? null : /^(\s*)\d+[.)]\s+(.*)$/.exec(line);
    const m = bullet ?? num;
    const t = m ? m[2]! : line;
    const b: Block = { k: bullet ? 'ul' : num ? 'ol' : 'p', r: t ? [{ ...marks, t }] : [] };
    const lvl = m ? Math.min(4, Math.floor(m[1]!.replace(/\t/g, '  ').length / 2)) : 0;
    if (lvl) b.l = lvl;
    return b;
  });
}

// ---------------------------------------------------------------------------------------------- the sanitizer

/** The parts of a DOM node the sanitizer reads (real DOM nodes fit; tests pass plain objects). */
export interface NodeLike {
  nodeType: number;
  nodeName: string;
  nodeValue: string | null;
  childNodes: ArrayLike<NodeLike>;
  getAttribute?(name: string): string | null;
}
export interface DomPoint {
  node: unknown;
  offset: number;
}

const SKIP = new Set(['SCRIPT', 'STYLE', 'HEAD', 'TITLE', 'META', 'LINK', 'TEMPLATE', 'IFRAME', 'OBJECT', 'EMBED', 'IMG', 'SVG', 'CANVAS', 'VIDEO', 'AUDIO', 'NOSCRIPT', 'SELECT', 'INPUT', 'TEXTAREA', 'BUTTON']);
const BLOCKS = new Set(['P', 'DIV', 'H1', 'H2', 'H3', 'H4', 'H5', 'H6', 'LI', 'BLOCKQUOTE', 'PRE', 'SECTION', 'ARTICLE', 'HEADER', 'FOOTER', 'MAIN', 'ASIDE', 'NAV', 'FIGURE', 'FIGCAPTION', 'DT', 'DD', 'TR', 'TABLE', 'ADDRESS', 'HR', 'DL']);
const FONT_SIZES = [10, 13, 16, 18, 24, 32, 48];

/** "color: red; font-weight: 700" -> {color: "red", "font-weight": "700"} (lowercase names). */
export function parseStyle(s: string | null | undefined): Record<string, string> {
  const out: Record<string, string> = {};
  if (!s) return out;
  for (const part of s.split(';')) {
    const i = part.indexOf(':');
    if (i > 0) out[part.slice(0, i).trim().toLowerCase()] = part.slice(i + 1).trim();
  }
  return out;
}

/** A CSS color as #rrggbb (hex, rgb()/rgba(), a few names), or null. Fully transparent: null. */
export function cssColorToHex(v: string): string | null {
  v = v.trim().toLowerCase();
  const named: Record<string, string> = { black: '#000000', white: '#ffffff', red: '#ff0000', blue: '#0000ff', green: '#008000', yellow: '#ffff00', orange: '#ffa500', purple: '#800080', gray: '#808080', grey: '#808080' };
  if (named[v]) return named[v]!;
  let m = /^#([0-9a-f]{3}|[0-9a-f]{6})$/.exec(v);
  if (m) return m[1]!.length === 3 ? `#${[...m[1]!].map((c) => c + c).join('')}` : v;
  m = /^rgba?\(\s*([\d.]+)[\s,]+([\d.]+)[\s,]+([\d.]+)(?:\s*[,/]\s*([\d.]+%?))?\s*\)$/.exec(v);
  if (!m) return null;
  if (m[4] !== undefined && parseFloat(m[4]) === 0) return null;
  return `#${[m[1], m[2], m[3]].map((x) => Math.min(255, Math.round(parseFloat(x!))).toString(16).padStart(2, '0')).join('')}`;
}

/** Colors pasted from elsewhere: plain black, white and greys are the source's default text, so they are dropped. */
function externalColor(v: string): string | null {
  const hex = cssColorToHex(v);
  if (!hex) return null;
  const [r, g, b] = [1, 3, 5].map((i) => parseInt(hex.slice(i, i + 2), 16));
  return Math.max(r!, g!, b!) - Math.min(r!, g!, b!) < 24 ? null : hex;
}

const tokenIn = (v: string, prefix: string) => {
  const m = new RegExp(`var\\(--${prefix}-([a-z]+)\\)`).exec(v);
  return m && isColor(m[1]) ? m[1]! : null;
};

function fontKey(v: string, external: boolean): FontKey | null {
  const own = /var\(--cf-([a-z]+)\)/.exec(v);
  if (own) return FONTS.includes(own[1] as FontKey) ? (own[1] as FontKey) : null;
  if (!external) return null;
  v = v.toLowerCase();
  if (/mono|courier|consolas|menlo|monaco|code/.test(v)) return 'mono';
  if (/cursive|comic|ink free|segoe print|bradley|noteworthy|marker/.test(v)) return 'hand';
  if (/(^|[\s,'"])serif|georgia|times|garamond|cambria|charter|palatino|book/.test(v)) return 'serif';
  return null;
}

function cssSize(v: string): number | null {
  const m = /^([\d.]+)(px|pt)$/.exec(v.trim());
  if (!m) return null;
  const n = parseFloat(m[1]!) * (m[2] === 'pt' ? 4 / 3 : 1);
  return Number.isFinite(n) && n > 0 ? clampSize(n) : null;
}

/** The marks an element adds (or, with null values, removes) for its contents. */
function elementMarks(el: NodeLike, external: boolean): Record<string, unknown> {
  const m: Record<string, unknown> = {};
  const name = el.nodeName.toUpperCase();
  const attr = (n: string) => el.getAttribute?.(n) ?? null;
  if (name === 'B' || name === 'STRONG' || name === 'TH') m.b = true;
  if (name === 'I' || name === 'EM' || name === 'CITE' || name === 'DFN') m.i = true;
  if (name === 'U' || name === 'INS') m.u = true;
  if (name === 'S' || name === 'STRIKE' || name === 'DEL') m.s = true;
  if (name === 'CODE' || name === 'KBD' || name === 'SAMP' || name === 'TT' || name === 'PRE') m.f = 'mono';
  if (name === 'MARK') m.h = 'yellow';
  if (name === 'FONT') {
    const face = attr('face');
    const f = face ? fontKey(face, true) : null;
    if (f) m.f = f;
    const size = Number(attr('size'));
    if (size >= 1 && size <= 7) m.sz = FONT_SIZES[size - 1];
    const color = attr('color');
    const c = color ? (external ? externalColor(color) : cssColorToHex(color)) : null;
    if (c) m.c = c;
  }
  const st = parseStyle(attr('style'));
  const weight = st['font-weight'];
  if (weight) m.b = /bold/.test(weight) || Number(weight) >= 600 ? true : null;
  const style = st['font-style'];
  if (style) m.i = /italic|oblique/.test(style) ? true : null;
  const deco = st['text-decoration-line'] ?? st['text-decoration'];
  if (deco) {
    if (/underline/.test(deco)) m.u = true;
    if (/line-through/.test(deco)) m.s = true;
    if (/none/.test(deco)) m.u = m.s = null;
  }
  if (st['font-size']) {
    const sz = cssSize(st['font-size']);
    if (sz) m.sz = sz;
  }
  if (st['font-family']) {
    const f = fontKey(st['font-family'], external);
    if (f) m.f = f;
  }
  if (st.color) {
    const c = tokenIn(st.color, 'cv') ?? (external ? externalColor(st.color) : cssColorToHex(st.color));
    if (c) m.c = c;
  }
  const bg = st['background-color'] ?? st.background;
  if (bg) {
    const h = tokenIn(bg, 'hl') ?? tokenIn(bg, 'cv') ?? (external ? externalColor(bg) : cssColorToHex(bg));
    if (h) m.h = h;
  }
  return m;
}

function blockKindOf(name: string): BlockKind | null {
  if (name === 'H1') return 'h1';
  if (name === 'H2') return 'h2';
  if (/^H[3-6]$/.test(name)) return 'h3';
  return null;
}

/**
 * A DOM tree to rich text. |external|: HTML from the clipboard (collapses white space like HTML, drops the source's
 * default black/white/grey colors and unknown fonts). |points|: DOM selection points to translate into positions.
 */
export function fromDom(root: NodeLike, opts: { external?: boolean; points?: DomPoint[] } = {}): { rich: Rich; pos: (Pos | null)[] } {
  const external = !!opts.external;
  const points = opts.points ?? [];
  const pos: (Pos | null)[] = points.map(() => null);
  const blocks: Rich = [];
  let cur: Block | null = null;
  let pendingBreak = false;
  let waiting: number[] = []; // points that resolve to the start of the next block
  let total = 0;
  interface Ctx {
    k: BlockKind;
    l: number;
    a?: Align;
  }
  const ctx: Ctx[] = [{ k: 'p', l: 0 }];
  const lists: BlockKind[] = [];
  let pre = 0;

  const newBlock = () => {
    const c = ctx[ctx.length - 1]!;
    const b: Block = { k: c.k, r: [] };
    if (c.a) b.a = c.a;
    if (isList(c.k) && c.l) b.l = Math.min(4, c.l);
    if (blocks.length < MAX_BLOCKS) blocks.push(b);
    cur = b;
    for (const i of waiting) pos[i] = { b: blocks.length - 1, o: 0 };
    waiting = [];
    return b;
  };
  const mark = (i: number) => {
    if (cur && !pendingBreak) pos[i] = { b: blocks.length - 1, o: blockLen(cur) };
    else waiting.push(i);
  };
  const markAt = (node: unknown, index: number) => points.forEach((pt, i) => pt.node === node && pt.offset === index && mark(i));

  const text = (node: NodeLike, marks: Marks) => {
    let t = node.nodeValue ?? '';
    const hits = points.map((pt, i) => (pt.node === node ? i : -1)).filter((i) => i >= 0);
    if (external && !pre) {
      t = t.replace(/[\t\n\r ]+/g, ' ');
      if (!cur || pendingBreak || blockText(cur).endsWith(' ')) t = t.replace(/^ /, '');
    }
    if (!t && !hits.length) return;
    if (!t.length && hits.length && !cur) newBlock();
    const lines = pre || !external ? t.split('\n') : [t];
    lines.forEach((line, li) => {
      if (li > 0) pendingBreak = true;
      if (pendingBreak || !cur) {
        pendingBreak = false;
        newBlock();
      }
      const piece = line.slice(0, Math.max(0, MAX_TEXT - total));
      if (li === 0) for (const i of hits) pos[i] = { b: blocks.length - 1, o: blockLen(cur!) + Math.min(points[i]!.offset, piece.length) };
      if (piece) {
        total += piece.length;
        cur!.r.push({ ...marks, t: piece });
      }
    });
  };

  const walk = (node: NodeLike, marks: Marks) => {
    if (node.nodeType === 3) return text(node, marks);
    if (node.nodeType !== 1 && node.nodeType !== 11 && node.nodeType !== 9) return;
    const name = node.nodeName.toUpperCase();
    if (SKIP.has(name)) return;
    if (name === 'BR') {
      if (!cur || pendingBreak) newBlock();
      pendingBreak = true;
      return;
    }
    const isBlock = BLOCKS.has(name) || name === 'UL' || name === 'OL';
    const st = node.nodeType === 1 ? parseStyle(node.getAttribute?.('style')) : {};
    const m: Marks = { ...marks };
    if (node.nodeType === 1) {
      for (const [k, v] of Object.entries(elementMarks(node, external))) {
        if (v === null) delete (m as Record<string, unknown>)[k];
        else (m as Record<string, unknown>)[k] = v;
      }
    }
    if (name === 'PRE') pre++;
    let pushed = false;
    const before = blocks.length;
    if (isBlock) {
      cur = null;
      pendingBreak = false;
      const parent = ctx[ctx.length - 1]!;
      const alignSrc = st['text-align'] ?? node.getAttribute?.('align') ?? '';
      const align: Align | undefined = /center/.test(alignSrc) ? 'c' : /right|end/.test(alignSrc) ? 'e' : parent.a;
      if (name === 'UL' || name === 'OL') lists.push(name === 'UL' ? 'ul' : 'ol');
      else {
        const heading = blockKindOf(name);
        const k: BlockKind = name === 'LI' ? (lists[lists.length - 1] ?? 'ul') : (heading ?? (isList(parent.k) ? parent.k : 'p'));
        const c: Ctx = { k, l: name === 'LI' ? Math.max(0, lists.length - 1) : parent.l };
        if (align) c.a = align;
        ctx.push(c);
        pushed = true;
      }
    }
    const kids = node.childNodes;
    for (let i = 0; i < kids.length; i++) {
      markAt(node, i);
      walk(kids[i]!, m);
    }
    markAt(node, kids.length);
    if (name === 'PRE') pre--;
    if (isBlock) {
      if (pushed && blocks.length === before && !(external && name !== 'P' && name !== 'LI')) newBlock();
      if (pushed) ctx.pop();
      else lists.pop();
      cur = null;
      pendingBreak = false;
    }
  };
  walk(root, {});
  for (const b of blocks) b.r = normRuns(b.r);
  let out = blocks;
  if (external) {
    out = out.filter((b, i) => blockLen(b) > 0 || (i > 0 && blockLen(out[i - 1]!) > 0));
    while (out.length && blockLen(out[out.length - 1]!) === 0) out.pop();
    for (const b of out) {
      const last = b.r[b.r.length - 1];
      if (last && last.t.endsWith(' ')) b.r = normRuns([...b.r.slice(0, -1), { ...last, t: last.t.replace(/ +$/, '') }]);
    }
  }
  if (!out.length) out = emptyRich();
  const end = endPos(out);
  return { rich: out, pos: pos.map((p) => (p ? clampPos(out, p) : end)) };
}
