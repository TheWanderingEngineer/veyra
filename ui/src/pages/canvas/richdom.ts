// Rich text (rich.ts) to DOM for the canvas, and back to selection positions. Rendering is canonical: one element
// per block (p, h1-h3, li inside nested ul/ol), one span per marked run, styles set through the CSSOM (the strict
// CSP blocks style attributes in markup, not element.style). The returned index maps model positions to DOM points.
import { TOKENS, type Marks, type Pos, type Rich } from './rich';

export interface RichIndex {
  blocks: { el: HTMLElement; texts: { node: Text; start: number }[] }[];
}

const isToken = (c: string) => (TOKENS as readonly string[]).includes(c);
export const colorCss = (c: string) => (c === 'surface' ? 'var(--surface)' : isToken(c) ? `var(--cv-${c})` : c);
const highlightCss = (c: string) => (isToken(c) ? `var(--hl-${c})` : c);

export function styleRun(el: HTMLElement, m: Marks): void {
  const s = el.style;
  if (m.b) s.fontWeight = '700';
  if (m.i) s.fontStyle = 'italic';
  if (m.u || m.s) s.textDecorationLine = [m.u && 'underline', m.s && 'line-through'].filter(Boolean).join(' ');
  if (m.sz) s.fontSize = `${m.sz}px`;
  if (m.f) s.fontFamily = `var(--cf-${m.f})`;
  if (m.c) s.color = colorCss(m.c);
  if (m.h) s.backgroundColor = highlightCss(m.h);
}

/** Replaces the contents of |root| with |rich|. */
export function renderRich(root: HTMLElement, rich: Rich): RichIndex {
  const doc = root.ownerDocument;
  root.textContent = '';
  const index: RichIndex = { blocks: [] };
  const stack: { el: HTMLElement; k: string; last: HTMLElement | null }[] = [];
  for (const b of rich) {
    let el: HTMLElement;
    if (b.k === 'ul' || b.k === 'ol') {
      const l = b.l ?? 0;
      while (stack.length > l + 1 || (stack.length === l + 1 && stack[l]!.k !== b.k)) stack.pop();
      while (stack.length < l + 1) {
        const list = doc.createElement(b.k);
        const top = stack[stack.length - 1];
        (top ? (top.last ?? top.el) : root).append(list);
        stack.push({ el: list, k: b.k, last: null });
      }
      el = doc.createElement('li');
      const top = stack[stack.length - 1]!;
      top.el.append(el);
      top.last = el;
    } else {
      stack.length = 0;
      el = doc.createElement(b.k);
      root.append(el);
    }
    el.dir = 'auto';
    if (b.a) el.style.textAlign = b.a === 'c' ? 'center' : 'end';
    const texts: { node: Text; start: number }[] = [];
    let at = 0;
    for (const r of b.r) {
      const t = doc.createTextNode(r.t);
      const marked = r.b || r.i || r.u || r.s || r.sz || r.f || r.c || r.h;
      if (marked) {
        const span = doc.createElement('span');
        styleRun(span, r);
        span.append(t);
        el.append(span);
      } else el.append(t);
      texts.push({ node: t, start: at });
      at += r.t.length;
    }
    if (!b.r.length) el.append(doc.createElement('br'));
    index.blocks.push({ el, texts });
  }
  return index;
}

/** The DOM point of model position |p| (at a boundary between runs: the end of the earlier run). */
export function domPoint(index: RichIndex, p: Pos): { node: Node; offset: number } {
  const b = index.blocks[Math.min(Math.max(0, p.b), index.blocks.length - 1)];
  if (!b) return { node: document.body, offset: 0 };
  for (const t of b.texts) if (p.o <= t.start + t.node.length) return { node: t.node, offset: Math.max(0, p.o - t.start) };
  const last = b.texts[b.texts.length - 1];
  return last ? { node: last.node, offset: last.node.length } : { node: b.el, offset: 0 };
}

/** Selects [s, e] (e is the focus) in the rendered text. */
export function selectRange(index: RichIndex, s: Pos, e: Pos): void {
  const sel = getSelection();
  if (!sel) return;
  const a = domPoint(index, s);
  const f = domPoint(index, e);
  sel.setBaseAndExtent(a.node, a.offset, f.node, f.offset);
}
