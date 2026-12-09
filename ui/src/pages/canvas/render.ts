// The canvas scene (WRK-003): one DOM element per object inside the "world" layer (which the view transform moves
// and scales). Only objects near the visible area are mounted (culling keeps 1,000+ objects smooth); an element is
// rebuilt only when its object (or, for a connector, an object it is bound to) changed reference. Pointer events
// never reach these elements: the editor hit-tests with geometry (geom.ts). The text box being edited keeps its
// DOM (the text editor owns it).
import { bounds, intersects, lineEnds, smoothPath, type Lookup, type Pt, type Rect } from './geom';
import type { LineObj, Obj } from './model';
import { colorCss, renderRich, type RichIndex } from './richdom';

const SVG = 'http://www.w3.org/2000/svg';
interface Mounted {
  el: HTMLElement | SVGSVGElement;
  obj: Obj;
  deps?: (Obj | undefined)[];
  rt?: HTMLElement;
  index?: RichIndex;
}

const svg = <K extends keyof SVGElementTagNameMap>(tag: K, attrs: Record<string, string | number> = {}) => {
  const e = document.createElementNS(SVG, tag);
  for (const [k, v] of Object.entries(attrs)) e.setAttribute(k, String(v));
  return e;
};
export const fillCss = (c: string | null, kind: 'shape' | 'sticky') =>
  c === null ? 'transparent' : c === 'surface' ? 'var(--surface)' : c.startsWith('#') ? c : `var(--${kind === 'sticky' ? 'st' : 'fl'}-${c})`;
const px = (n: number) => `${Math.round(n * 100) / 100}px`;

/** The SVG path of an arrow or dot head at |tip| coming from |from|. */
export function headPath(kind: string, tip: Pt, from: Pt, sw: number): string {
  if (kind === 'none') return '';
  const ang = Math.atan2(tip.y - from.y, tip.x - from.x);
  if (kind === 'dot') {
    const r = 2 + sw;
    return `M${tip.x - r} ${tip.y}a${r} ${r} 0 1 0 ${r * 2} 0a${r} ${r} 0 1 0 ${-r * 2} 0`;
  }
  const len = 7 + sw * 2.2;
  const p = (d: number) => `${tip.x - len * Math.cos(ang + d)} ${tip.y - len * Math.sin(ang + d)}`;
  return `M${p(0.5)}L${tip.x} ${tip.y}L${p(-0.5)}`;
}

/** An SVG path for a line (and its heads), in coordinates relative to |o|. */
export function linePaths(l: LineObj, get: Lookup, o: Pt = { x: 0, y: 0 }): { body: string; heads: string; dots: string } {
  const e = lineEnds(l, get);
  const a = { x: e.a.x - o.x, y: e.a.y - o.y };
  const b = { x: e.b.x - o.x, y: e.b.y - o.y };
  const c = e.c ? { x: e.c.x - o.x, y: e.c.y - o.y } : null;
  const body = c ? `M${a.x} ${a.y}Q${c.x} ${c.y} ${b.x} ${b.y}` : `M${a.x} ${a.y}L${b.x} ${b.y}`;
  const heads: string[] = [];
  const dots: string[] = [];
  for (const [kind, tip, from] of [
    [l.ha, a, c ?? b],
    [l.hb, b, c ?? a],
  ] as const) (kind === 'dot' ? dots : heads).push(headPath(kind, tip, from, l.sw));
  return { body, heads: heads.join(''), dots: dots.join('') };
}

export function shapeSvg(o: Extract<Obj, { type: 'rect' | 'ellipse' | 'diamond' }>): SVGSVGElement {
  const s = svg('svg', { class: 'shape', width: o.w, height: o.h, 'aria-hidden': 'true' });
  const i = o.sw / 2;
  const w = Math.max(0, o.w - o.sw);
  const h = Math.max(0, o.h - o.sw);
  const el =
    o.type === 'rect'
      ? svg('rect', { x: i, y: i, width: w, height: h, rx: Math.min(12, w / 4, h / 4) })
      : o.type === 'ellipse'
        ? svg('ellipse', { cx: o.w / 2, cy: o.h / 2, rx: w / 2, ry: h / 2 })
        : svg('path', { d: `M${o.w / 2} ${i}L${o.w - i} ${o.h / 2}L${o.w / 2} ${o.h - i}L${i} ${o.h / 2}Z` });
  el.setAttribute('stroke-width', String(o.stroke ? o.sw : 0));
  if (o.dash) el.setAttribute('stroke-dasharray', `${o.sw * 3} ${o.sw * 2.5}`);
  s.append(el);
  return s;
}

/** Builds (or rebuilds) the element of |o|. */
function build(o: Obj, get: Lookup, prev?: Mounted): Mounted {
  if (o.type === 'line') {
    const r = bounds(o, get);
    const pad = 12 + o.sw * 3;
    const s = (prev?.el instanceof SVGSVGElement ? prev.el : svg('svg')) as SVGSVGElement;
    s.textContent = '';
    s.setAttribute('class', 'o line');
    s.setAttribute('aria-hidden', 'true');
    s.setAttribute('width', String(r.w + pad * 2));
    s.setAttribute('height', String(r.h + pad * 2));
    s.style.transform = `translate(${px(r.x - pad)},${px(r.y - pad)})`;
    s.style.setProperty('--s', colorCss(o.stroke));
    const p = linePaths(o, get, { x: r.x - pad, y: r.y - pad });
    const body = svg('path', { d: p.body + p.heads, 'stroke-width': o.sw });
    if (o.dash) body.setAttribute('stroke-dasharray', `${o.sw * 3} ${o.sw * 2.5}`);
    s.append(body);
    if (p.dots) s.append(svg('path', { d: p.dots, class: 'dot' }));
    return { el: s, obj: o, deps: [o.a.id ? get(o.a.id) : undefined, o.b.id ? get(o.b.id) : undefined] };
  }
  const el = prev && !(prev.el instanceof SVGSVGElement) && prev.el.dataset.t === o.type ? prev.el : document.createElement('div');
  el.textContent = '';
  el.className = `o ${o.type}`;
  el.dataset.t = o.type;
  el.dataset.id = o.id;
  el.style.transform = `translate(${px(o.x)},${px(o.y)})`;
  const m: Mounted = { el, obj: o };
  if (o.type === 'pen') {
    const pad = o.sw;
    const s = svg('svg', { width: o.w + pad * 2, height: o.h + pad * 2, 'aria-hidden': 'true' });
    s.style.translate = `${-pad}px ${-pad}px`;
    s.append(svg('path', { d: smoothPath(o.pts, o.w / o.pw, o.h / o.ph), 'stroke-width': o.sw, transform: `translate(${pad} ${pad})` }));
    el.style.setProperty('--s', colorCss(o.stroke));
    el.style.width = px(o.w);
    el.style.height = px(o.h);
    el.append(s);
    return m;
  }
  if (o.type === 'image') {
    const img = document.createElement('img');
    img.src = o.src;
    img.alt = '';
    img.decoding = 'async';
    img.draggable = false;
    el.style.width = px(o.w);
    el.style.height = px(o.h);
    el.append(img);
    return m;
  }
  const rt = document.createElement('div');
  rt.className = 'rt';
  frame(m, o, rt);
  m.index = renderRich(rt, o.text);
  m.rt = rt;
  el.append(rt);
  return m;
}

/** Position, size and colors of a text box, sticky note or shape (and a shape's outline), leaving its text alone. */
function frame(m: Mounted, o: Extract<Obj, { text: unknown }>, rt: HTMLElement): void {
  const el = m.el as HTMLElement;
  el.className = `o ${o.type}`;
  el.style.transform = `translate(${px(o.x)},${px(o.y)})`;
  if (o.type === 'text') {
    el.classList.toggle('wrap', o.wrap);
    el.style.width = o.wrap ? px(o.w) : '';
  } else if (o.type === 'sticky') {
    el.style.width = px(o.w);
    el.style.minHeight = px(o.h);
    el.style.setProperty('--f', fillCss(o.fill, 'sticky'));
  } else {
    el.style.width = px(o.w);
    el.style.height = px(o.h);
    el.style.setProperty('--f', fillCss(o.fill, 'shape'));
    el.style.setProperty('--s', o.stroke ? colorCss(o.stroke) : 'transparent');
    const s = shapeSvg(o);
    const old = el.querySelector(':scope > svg.shape');
    if (old) old.replaceWith(s);
    else el.prepend(s);
    // Text inside a diamond or ellipse stays within its inner box.
    const inset = o.type === 'diamond' ? 0.25 : o.type === 'ellipse' ? 0.15 : 0;
    rt.style.inset = `${o.h * inset}px ${o.w * inset}px`;
  }
  m.obj = o;
}
export class Scene {
  readonly mounted = new Map<string, Mounted>();
  private boxCache = new WeakMap<Obj, Rect>();
  /** Called after layout when a text box's rendered size differs from its stored one. */
  onMeasure: (id: string, w: number, h: number) => void = () => {};
  editing: string | null = null;

  constructor(readonly world: HTMLElement) {}

  boundsOf(o: Obj, get: Lookup): Rect {
    if (o.type === 'line') return bounds(o, get);
    let r = this.boxCache.get(o);
    if (!r) this.boxCache.set(o, (r = bounds(o, get)));
    return r;
  }

  /** Mounts, updates and unmounts so the DOM shows |objects| inside |visible| (plus |keep|), in paint order. */
  sync(objects: readonly Obj[], get: Lookup, visible: Rect, keep: ReadonlySet<string>): void {
    const seen = new Set<string>();
    const measure: Mounted[] = [];
    let prevEl: Element | null = null;
    for (const o of objects) {
      if (!keep.has(o.id) && !intersects(this.boundsOf(o, get), visible)) continue;
      seen.add(o.id);
      let m = this.mounted.get(o.id);
      const deps = o.type === 'line' ? [o.a.id ? get(o.a.id) : undefined, o.b.id ? get(o.b.id) : undefined] : undefined;
      const stale = !m || m.obj !== o || (deps && (deps[0] !== m.deps?.[0] || deps[1] !== m.deps?.[1]));
      if (stale) {
        // The text editor owns the edited text: only move and size its frame.
        if (m && o.id === this.editing && m.rt && 'text' in o) frame(m, o, m.rt);
        else m = build(o, get, m);
        this.mounted.set(o.id, m);
        if (o.type === 'text' || o.type === 'sticky') measure.push(m);
      }
      const el = m!.el;
      // Paint order: insert after the previous mounted element when out of place.
      if (prevEl ? el.previousElementSibling !== prevEl : el !== this.world.firstElementChild) {
        if (prevEl) prevEl.after(el);
        else this.world.prepend(el);
      }
      prevEl = el;
    }
    for (const [id, m] of this.mounted) {
      if (!seen.has(id)) {
        m.el.remove();
        this.mounted.delete(id);
      }
    }
    for (const m of measure) this.measure(m);
  }

  /** Reports a text box's or sticky note's laid-out size when it differs from the stored one. */
  measure(m: Mounted): void {
    const o = m.obj;
    if (o.type !== 'text' && o.type !== 'sticky') return;
    const el = m.el as HTMLElement;
    const w = o.type === 'text' && !o.wrap ? el.offsetWidth : o.w;
    const h = el.offsetHeight;
    if (!w || !h) return;
    if (Math.abs(w - o.w) > 0.5 || Math.abs(h - o.h) > 0.5) this.onMeasure(o.id, w, h);
  }

  remeasure(id: string): void {
    const m = this.mounted.get(id);
    if (m) this.measure(m);
  }

  rt(id: string): { rt: HTMLElement; index: RichIndex } | null {
    const m = this.mounted.get(id);
    return m?.rt && m.index ? { rt: m.rt, index: m.index } : null;
  }
  setIndex(id: string, index: RichIndex): void {
    const m = this.mounted.get(id);
    if (m) m.index = index;
  }
  /** Forces a rebuild of |id| on the next sync (after editing ends). */
  invalidate(id: string): void {
    const m = this.mounted.get(id);
    if (m) m.obj = { ...m.obj };
  }
  element(id: string): HTMLElement | SVGSVGElement | undefined {
    return this.mounted.get(id)?.el;
  }
}
