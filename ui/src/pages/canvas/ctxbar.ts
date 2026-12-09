// The canvas context bar's contents (WRK-003, part of the lazy editing chunk): text format commands (font, size,
// bold / italic / underline / strikethrough, text style, lists, color, highlight, alignment) and the styles and
// actions of the selected objects. ui.ts owns the bar and calls buildCtx when the kind of selection changes.
import { btn, h, icon, ICONS, menu, MOD as M, pop, type MenuItem } from './dom';
import { BASE, type Editor } from './editor';
import { allRange, formatState, kindSize, SIZES, type FormatOp } from './format';
import { hasText, type Obj } from './model';
import { FONTS, type BlockKind, type FontKey } from './rich';

Object.assign(ICONS, {
  bullets: '<path d="M9.5 7h10M9.5 12h10M9.5 17h10M5 7h.01M5 12h.01M5 17h.01"/>',
  numbers: '<path d="M10 7h10M10 12h10M10 17h10M4 5.2l1.4-.7V9M3.8 14.2c.4-.6 2.2-.8 2.2.4 0 1-2.2 2-2.2 2.9H6"/>',
  'align-start': '<path d="M4 6h16M4 10h10M4 14h16M4 18h10"/>',
  'align-c': '<path d="M4 6h16M7 10h10M4 14h16M7 18h10"/>',
  'align-e': '<path d="M4 6h16M10 10h10M4 14h16M10 18h10"/>',
  'head-a': '<path d="M19.5 12H4.5M9 7.5L4.5 12 9 16.5"/>',
  'head-b': '<path d="M4.5 12h15M15 7.5l4.5 4.5-4.5 4.5"/>',
  curve: '<path d="M4.5 17.5C8 7.5 16 7.5 19.5 17.5"/>',
  objalign: '<path d="M4.5 4v16M8 7h11v4H8zM8 14h7v4H8z"/>',
  marker: '<path d="M14.8 4.6l4.6 4.6-7.6 7.6H7.2v-4.6zM4.5 20h15"/>',
});

const COLORS = ['ink', 'grey', 'red', 'orange', 'yellow', 'green', 'teal', 'blue', 'purple', 'pink', 'accent'];
const COLOR_NAMES: Record<string, string> = { ink: 'Default', grey: 'Grey', red: 'Red', orange: 'Orange', yellow: 'Yellow', green: 'Green', teal: 'Teal', blue: 'Blue', purple: 'Purple', pink: 'Pink', accent: 'Accent', surface: 'White', none: 'None' };
const FONT_NAMES: Record<FontKey, string> = { sans: 'Sans', serif: 'Serif', mono: 'Mono', hand: 'Hand' };
const KIND_NAMES: Record<string, string> = { p: 'Text', h1: 'Heading 1', h2: 'Heading 2', h3: 'Heading 3' };
const MARK_NAMES = { b: 'Bold', i: 'Italic', u: 'Underline', s: 'Strikethrough' } as const;
const MARK_KEYS_LABEL = { b: 'B', i: 'I', u: 'U', s: 'Shift+X' } as const;
type Kind = 'cv' | 'fl' | 'st' | 'hl';

export function cssColor(c: string, kind: Kind = 'cv'): string {
  if (c.startsWith('#')) return c;
  if (c === 'surface') return 'var(--surface)';
  return `var(--${kind}-${c})`;
}

function swatches(p: HTMLElement, current: string | null | undefined, pick: (c: string | null) => void, close: () => void, extra: (string | null)[] = [], kind: Kind = 'cv'): void {
  const grid = h('div', { class: 'sw', role: 'group' });
  for (const c of [...extra, ...COLORS]) {
    const name = c === null ? 'none' : c;
    const b = h('button', { type: 'button', class: `s s-${name}`, 'aria-label': COLOR_NAMES[name], title: COLOR_NAMES[name], 'aria-pressed': String(current === c), onclick: () => (pick(c), close()) });
    if (c !== null) b.style.setProperty('--sc', cssColor(c, kind));
    grid.append(b);
  }
  p.append(grid);
}

export interface CtxApi {
  exportAs(format: 'png' | 'svg', selection: boolean): void;
}

/** Fills |ctx| for the current selection (or the text being edited); returns the functions that refresh its state. */
export function buildCtx(ctx: HTMLElement, ed: Editor, api: CtxApi, refresh: () => void): (() => void)[] {
  const updaters: (() => void)[] = [];
  const sel = ed.selected();
  const sep = () => h('span', { class: 'sep', 'aria-hidden': 'true' });
  const first = <T extends Obj['type']>(...types: T[]) => ed.selected().find((o) => (types as string[]).includes(o.type)) as Extract<Obj, { type: T }> | undefined;

  const textState = () => {
    if (ed.session) {
      const [a, f] = ed.session.selection();
      const st = formatState(ed.session.rich, a, f);
      if (ed.session.pending) st.marks = ed.session.pending;
      return { ...st, base: ed.session.base };
    }
    const o = ed.selected().find(hasText);
    if (!o) return null;
    const [s, e] = allRange(o.text);
    return { ...formatState(o.text, s, e), base: BASE[o.type] ?? 16 };
  };
  const fmt = (op: FormatOp) => () => {
    ed.format(op);
    refresh();
  };
  const drop = (label: string, cls: string, fill: (p: HTMLElement, close: () => void) => void) => {
    const b = h('button', { class: `b drop ${cls}`, type: 'button', 'aria-label': label, title: label, 'aria-haspopup': 'dialog', 'aria-expanded': 'false' });
    b.onclick = () => pop(b, fill, label);
    return b;
  };

  if (ed.session || sel.some(hasText)) {
    const fontBtn = drop('Font', 'wide', (p, close) => {
      const cur = textState()?.marks.f ?? 'sans';
      for (const f of FONTS) p.append(h('button', { type: 'button', class: `mi f-${f}`, 'aria-pressed': String(cur === f), onclick: () => (close(), fmt({ set: 'f', value: f === 'sans' ? undefined : f })()) }, FONT_NAMES[f]));
    });
    const sizeBtn = drop('Text size', 'num', (p, close) => {
      const st = textState();
      const cur = st ? (st.marks.sz ?? kindSize(st.kind, st.base)) : 16;
      const list = h('div', { class: 'sizes' });
      for (const s of SIZES) list.append(h('button', { type: 'button', class: 'mi', 'aria-pressed': String(cur === s), onclick: () => (close(), fmt({ set: 'sz', value: s })()) }, String(s)));
      p.append(list);
    });
    const marks = (['b', 'i', 'u', 's'] as const).map((m) =>
      h('button', { class: `b mk mk-${m}`, type: 'button', 'aria-pressed': 'false', 'aria-label': MARK_NAMES[m], title: `${MARK_NAMES[m]} (${M}${MARK_KEYS_LABEL[m]})`, onclick: fmt({ mark: m }) }, m.toUpperCase()),
    );
    const kindBtn = drop('Text style', 'wide', (p, close) => {
      const cur = textState()?.kind;
      for (const k of ['p', 'h1', 'h2', 'h3'] as BlockKind[]) p.append(h('button', { type: 'button', class: `mi k-${k}`, 'aria-pressed': String(cur === k), onclick: () => (close(), fmt({ kind: k })()) }, KIND_NAMES[k]));
    });
    const ul = btn(`Bulleted list (${M}Shift+8)`, 'bullets', fmt({ kind: 'ul' }), { 'aria-pressed': 'false' });
    const ol = btn(`Numbered list (${M}Shift+7)`, 'numbers', fmt({ kind: 'ol' }), { 'aria-pressed': 'false' });
    const colorBtn = h('button', { class: 'b color', type: 'button', 'aria-label': 'Text color', title: 'Text color', 'aria-haspopup': 'dialog', 'aria-expanded': 'false' }, h('span', { class: 'a' }, 'A'), h('span', { class: 'cb' }));
    colorBtn.onclick = () => pop(colorBtn, (p, close) => swatches(p, textState()?.marks.c ?? 'ink', (c) => fmt({ set: 'c', value: c === 'ink' || !c ? undefined : c })(), close), 'Text color');
    const hlBtn = h('button', { class: 'b color hl', type: 'button', 'aria-label': 'Highlight', title: 'Highlight', 'aria-haspopup': 'dialog', 'aria-expanded': 'false' }, icon('marker'), h('span', { class: 'cb' }));
    hlBtn.onclick = () => pop(hlBtn, (p, close) => swatches(p, textState()?.marks.h ?? null, (c) => fmt({ set: 'h', value: c ?? undefined })(), close, [null], 'hl'), 'Highlight');
    const alignBtn = btn('Alignment', 'align-start', () => {
      const a = textState()?.align;
      fmt({ align: a === undefined ? 'c' : a === 'c' ? 'e' : undefined })();
    });
    ctx.append(fontBtn, sizeBtn, sep(), ...marks, sep(), kindBtn, ul, ol, sep(), colorBtn, hlBtn, alignBtn);
    updaters.push(() => {
      const st = textState();
      if (!st) return;
      const f = st.marks.f ?? 'sans';
      fontBtn.textContent = FONT_NAMES[f];
      fontBtn.className = `b drop wide f-${f}`;
      sizeBtn.textContent = String(st.marks.sz ?? kindSize(st.kind, st.base));
      kindBtn.textContent = KIND_NAMES[st.kind] ?? 'Text';
      (['b', 'i', 'u', 's'] as const).forEach((m, i) => marks[i]!.setAttribute('aria-pressed', String(!!st.marks[m])));
      ul.setAttribute('aria-pressed', String(st.kind === 'ul'));
      ol.setAttribute('aria-pressed', String(st.kind === 'ol'));
      colorBtn.style.setProperty('--c', st.marks.c ? cssColor(st.marks.c) : 'var(--text-primary)');
      hlBtn.style.setProperty('--c', st.marks.h ? cssColor(st.marks.h, 'hl') : 'transparent');
      alignBtn.replaceChildren(icon(st.align === 'c' ? 'align-c' : st.align === 'e' ? 'align-e' : 'align-start'));
    });
  }
  if (ed.session) return updaters;

  const chip = (label: string, get: () => string, open: (b: HTMLButtonElement) => void, cls = 'chip') => {
    const b = h('button', { class: `b ${cls}`, type: 'button', 'aria-label': label, title: label, 'aria-haspopup': 'dialog', 'aria-expanded': 'false' }, h('span', { class: 'dot' }));
    b.onclick = () => open(b);
    updaters.push(() => b.style.setProperty('--c', get()));
    return b;
  };
  const strokePanel = (b: HTMLButtonElement, kind: 'shape' | 'line' | 'pen') =>
    pop(b, (p, close) => {
      const o = first('rect', 'ellipse', 'diamond', 'line', 'pen');
      swatches(p, o && 'stroke' in o ? o.stroke : null, (c) => ed.style('stroke', c), close, kind === 'shape' ? [null] : []);
      const widths = h('div', { class: 'widths', role: 'group', 'aria-label': 'Thickness' });
      for (const w of kind === 'pen' ? [2, 3, 5, 8] : [1, 2, 4, 6]) {
        const ln = h('span', { class: 'ln' });
        ln.style.height = `${w}px`;
        widths.append(h('button', { type: 'button', class: 'mi w', 'aria-label': `Thickness ${w}`, 'aria-pressed': String(o?.sw === w), onclick: () => (ed.style('sw', w), close()) }, ln));
      }
      if (kind !== 'pen') {
        const dashed = !!(o && 'dash' in o && o.dash);
        widths.append(h('button', { type: 'button', class: 'mi w', 'aria-label': 'Dashed', 'aria-pressed': String(dashed), onclick: () => (ed.style('dash', !dashed), close()) }, h('span', { class: 'ln dash' })));
      }
      p.append(widths);
    }, 'Stroke');

  const types = new Set(sel.map((o) => o.type));
  const shape = types.has('rect') || types.has('ellipse') || types.has('diamond');
  if (ctx.childElementCount && (shape || types.has('sticky') || types.has('line') || types.has('pen'))) ctx.append(sep());
  if (types.has('sticky')) ctx.append(chip('Note color', () => cssColor(first('sticky')?.fill ?? 'yellow', 'st'), (b) => pop(b, (p, close) => swatches(p, first('sticky')?.fill, (c) => c && ed.style('fill', c), close, [], 'st'), 'Note color')));
  if (shape) {
    const fillOf = () => first('rect', 'ellipse', 'diamond')?.fill;
    ctx.append(chip('Fill', () => { const f = fillOf(); return f === null || f === undefined ? 'transparent' : cssColor(f, 'fl'); }, (b) => pop(b, (p, close) => swatches(p, fillOf(), (c) => ed.style('fill', c), close, [null, 'surface'], 'fl'), 'Fill')));
    ctx.append(chip('Outline', () => { const s = first('rect', 'ellipse', 'diamond')?.stroke; return s ? cssColor(s) : 'transparent'; }, (b) => strokePanel(b, 'shape'), 'chip ring'));
    const shapeBtn = btn('Shape', 'rect', () =>
      pop(shapeBtn, (p, close) => {
        const g = h('div', { class: 'row' });
        for (const [s, n] of [['rect', 'Rectangle'], ['ellipse', 'Ellipse'], ['diamond', 'Diamond']] as const) g.append(btn(n, s, () => (close(), ed.style('shape', s))));
        p.append(g);
      }, 'Shape'), { 'aria-haspopup': 'dialog', 'aria-expanded': 'false' });
    updaters.push(() => shapeBtn.replaceChildren(icon(first('rect', 'ellipse', 'diamond')?.type ?? 'rect')));
    ctx.append(shapeBtn);
  }
  if (types.has('line')) {
    ctx.append(chip('Line color', () => cssColor(first('line')?.stroke ?? 'ink'), (b) => strokePanel(b, 'line'), 'chip ring'));
    const ha = btn('Start arrow', 'head-a', () => ed.style('ha', first('line')?.ha === 'arrow' ? 'none' : 'arrow'), { 'aria-pressed': 'false' });
    const hb = btn('End arrow', 'head-b', () => ed.style('hb', first('line')?.hb === 'arrow' ? 'none' : 'arrow'), { 'aria-pressed': 'false' });
    const cv = btn('Curved', 'curve', () => {
      const curved = !!first('line')?.bend;
      ed.update(ed.sel, (o) => {
        if (o.type !== 'line') return o;
        const { bend: _b, ...rest } = o;
        return curved ? rest : { ...rest, bend: 40 };
      });
    }, { 'aria-pressed': 'false' });
    updaters.push(() => {
      const l = first('line');
      ha.setAttribute('aria-pressed', String(l?.ha === 'arrow'));
      hb.setAttribute('aria-pressed', String(l?.hb === 'arrow'));
      cv.setAttribute('aria-pressed', String(!!l?.bend));
    });
    ctx.append(ha, hb, cv);
  }
  if (types.has('pen')) ctx.append(chip('Ink color', () => cssColor(first('pen')?.stroke ?? 'ink'), (b) => strokePanel(b, 'pen'), 'chip ring'));
  if (ctx.childElementCount) ctx.append(sep());

  const count = sel.length;
  if (count > 1) {
    const al = btn('Align', 'objalign', () =>
      pop(al, (p, close) => menu(p, [
        ['Align left', () => ed.align('left')], ['Align center', () => ed.align('hcenter')], ['Align right', () => ed.align('right')], null,
        ['Align top', () => ed.align('top')], ['Align middle', () => ed.align('vcenter')], ['Align bottom', () => ed.align('bottom')], null,
        ['Distribute horizontally', () => ed.align('hdist')], ['Distribute vertically', () => ed.align('vdist')],
      ], close), 'Align'), { 'aria-haspopup': 'menu', 'aria-expanded': 'false' });
    ctx.append(al);
  }
  const more = btn('More', 'more', () =>
    pop(more, (p, close) => {
      const items: MenuItem[] = [
        ['Bring to front', () => ed.order('front'), `${M}Shift+]`], ['Bring forward', () => ed.order('up'), `${M}]`],
        ['Send backward', () => ed.order('down'), `${M}[`], ['Send to back', () => ed.order('back'), `${M}Shift+[`], null,
      ];
      if (count > 1) items.push(['Group', () => ed.group(true), `${M}G`]);
      if (ed.selected().some((o) => o.g)) items.push(['Ungroup', () => ed.group(false), `${M}Shift+G`]);
      items.push(['Duplicate', () => ed.duplicate(), `${M}D`], ['Export selection as PNG', () => api.exportAs('png', true)], null, ['Delete', () => ed.remove(ed.sel), 'Del']);
      menu(p, items, close);
    }, 'More'), { 'aria-haspopup': 'menu', 'aria-expanded': 'false' });
  ctx.append(more);
  return updaters;
}
