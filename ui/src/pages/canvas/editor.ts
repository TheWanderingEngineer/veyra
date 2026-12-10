// The canvas editor (WRK-003): the document's objects, selection, view, tools, pointer and keyboard input, the
// selection overlay, clipboard and undo. Rendering is scene.ts's (render.ts), text editing textedit.ts's; the page
// shell (ui.ts) draws the toolbars from the state here and calls the commands.
import type { FormatOp } from './format';
import {
  bounds, center, clampZ, containsRect, distSeg, expand, fitView, HANDLES, intersects, lineEnds, linePoints, mapRect, rectFrom,
  resizeRect, simplify, smoothPath, smoothPoints, snapEdges, snapRect, toScreen, toWorld, topHit, union, viewRect, zoomAt,
  type Handle, type Pt, type Rect, type Snap, type View,
} from './geom';
import { History } from './history';
import {
  cloneObjects, hasText, isBox, newId, parseObject, type BoxObj, type End, type LineObj, type Obj, type PenObj, type ShapeKind,
} from './model';
import { Scene } from './render';
import { lazy, loaded } from './load';
import { emptyRich, isEmpty, plainText } from './rich';
import type { TextSession } from './textedit';

export type Tool = 'select' | 'hand' | 'text' | 'sticky' | 'rect' | 'ellipse' | 'diamond' | 'arrow' | 'line' | 'pen' | 'eraser';
export const TOOL_KEYS: Record<string, Tool> = { v: 'select', h: 'hand', t: 'text', n: 'sticky', s: 'sticky', r: 'rect', o: 'ellipse', d: 'diamond', a: 'arrow', l: 'line', p: 'pen', e: 'eraser' };
/** Body text size (px) per object type. */
export const BASE: Record<string, number> = { text: 20, sticky: 17, rect: 16, ellipse: 16, diamond: 16 };
const CLIP_TYPE = 'application/x-veyra-canvas+json';
const NAMES: Record<string, string> = { text: 'Text', sticky: 'Sticky note', rect: 'Rectangle', ellipse: 'Ellipse', diamond: 'Diamond', line: 'Line', pen: 'Drawing', image: 'Image' };
const reduced = () => matchMedia('(prefers-reduced-motion: reduce)').matches;

/** Styles new objects get (the last ones picked). */
export interface Defaults {
  stroke: string;
  fill: string | null;
  sw: number;
  sticky: string;
  pen: string;
  penW: number;
  lineW: number;
  lineColor: string;
}

type Gesture =
  | { k: 'pan'; sx: number; sy: number; v: View }
  | { k: 'move'; start: Pt; sx: number; sy: number; before: Obj[]; orig: Map<string, Obj>; box: Rect; targets: Rect[]; moved: boolean; alt: boolean }
  | { k: 'resize'; h: Handle; start: Pt; before: Obj[]; orig: Map<string, Obj>; box: Rect; targets: Rect[] }
  | { k: 'end'; id: string; which: 'a' | 'b'; before: Obj[] }
  | { k: 'bend'; id: string; before: Obj[] }
  | { k: 'marquee'; start: Pt; base: Set<string> }
  | { k: 'create'; tool: Tool; start: Pt; sx: number; sy: number; before: Obj[]; id: string | null }
  | { k: 'pen'; pts: number[]; el: SVGPathElement }
  | { k: 'erase'; ids: Set<string>; last: Pt };

export class Editor {
  objects: Obj[] = [];
  byId = new Map<string, Obj>();
  sel = new Set<string>();
  view: View = { tx: 0, ty: 0, z: 1 };
  tool: Tool = 'select';
  readOnly = false;
  readonly history = new History<Obj[]>();
  readonly scene: Scene;
  session: TextSession | null = null;
  defaults: Defaults = { stroke: 'accent', fill: 'accent', sw: 2, sticky: 'yellow', pen: 'ink', penW: 3, lineW: 2, lineColor: 'ink' };
  /** Called after a change to save (the objects). */
  onChange: () => void = () => {};
  /** Called when the toolbars should update (selection, tool, view, styles). */
  onUi: () => void = () => {};
  onViewChange: () => void = () => {};

  private g: Gesture | null = null;
  private hover: string | null = null;
  private bindHint: string | null = null;
  private marquee: Rect | null = null;
  private guides: Snap | null = null;
  private space = false;
  private raf = 0;
  private lastPointer: Pt | null = null;
  private clip: { text: string; json: string } | null = null;
  private created: string | null = null;
  private settleTimer: ReturnType<typeof setTimeout> | undefined;
  private viewAnim = 0;

  constructor(
    readonly vp: HTMLElement,
    readonly world: HTMLElement,
    readonly ov: SVGSVGElement,
    readonly live: HTMLElement,
  ) {
    this.scene = new Scene(world);
    this.scene.onMeasure = (id, w, h) => {
      const o = this.byId.get(id);
      if (!o || o.type === 'line') return;
      this.objects = this.objects.map((x) => (x === o ? { ...o, w, h } : x));
      this.index();
      this.request();
      if (!this.readOnly) this.onChange();
    };
    const opts = { passive: false } as AddEventListenerOptions;
    vp.addEventListener('pointerdown', (e) => this.down(e));
    vp.addEventListener('pointermove', (e) => this.move(e));
    vp.addEventListener('pointerup', (e) => this.up(e));
    vp.addEventListener('pointercancel', (e) => this.up(e, true));
    vp.addEventListener('dblclick', (e) => this.dblclick(e));
    vp.addEventListener('wheel', (e) => this.wheel(e), opts);
    vp.addEventListener('pointerleave', () => {
      if (!this.g && this.hover) {
        this.hover = null;
        this.request();
      }
    });
    addEventListener('keydown', (e) => this.keydown(e));
    addEventListener('keyup', (e) => {
      if (e.code === 'Space') {
        this.space = false;
        this.cursor();
      }
    });
    addEventListener('blur', () => (this.space = false));
    document.addEventListener('copy', (e) => this.copy(e, false));
    document.addEventListener('cut', (e) => this.copy(e, true));
    document.addEventListener('paste', (e) => this.paste(e));
    new ResizeObserver(() => this.request()).observe(vp);
  }

  // ------------------------------------------------------------------------------------------- state

  get = (id: string) => this.byId.get(id);
  /** A drag that moves or shapes objects is under way (the context bar hides meanwhile). */
  get gesturing(): boolean {
    const g = this.g;
    return !!g && (g.k === 'resize' || g.k === 'end' || g.k === 'bend' || g.k === 'create' || (g.k === 'move' && g.moved));
  }
  private index(): void {
    this.byId = new Map(this.objects.map((o) => [o.id, o]));
  }
  /** Replaces the document (load, another tab). Keeps the selection of objects that still exist. */
  load(objects: Obj[]): void {
    this.objects = objects;
    this.index();
    for (const id of [...this.sel]) if (!this.byId.has(id)) this.sel.delete(id);
    if (this.session) {
      const o = this.byId.get(this.session.id);
      if (!o) this.endEdit();
    }
    this.request();
    this.onUi();
  }

  /** One undoable edit: |fn| returns the next objects (or the same array for no change). */
  edit(fn: (objs: Obj[]) => Obj[], key = ''): boolean {
    if (this.readOnly) return false;
    const before = this.objects;
    const next = fn(before);
    if (next === before) return false;
    this.history.push(before, [...this.sel], key);
    this.objects = next;
    this.index();
    this.request();
    this.onChange();
    this.onUi();
    return true;
  }
  /** Replaces objects by id (|map| from id to the new object). */
  static patch(objs: Obj[], map: Map<string, Obj>): Obj[] {
    return map.size ? objs.map((o) => map.get(o.id) ?? o) : objs;
  }
  update(ids: Iterable<string>, fn: (o: Obj) => Obj | null, key = ''): void {
    const map = new Map<string, Obj>();
    for (const id of ids) {
      const o = this.byId.get(id);
      const n = o && fn(o);
      if (n && n !== o) map.set(id, n);
    }
    this.edit((objs) => Editor.patch(objs, map), key);
  }

  undo(): void {
    this.step(true);
  }
  redo(): void {
    this.step(false);
  }
  private step(back: boolean): void {
    if (this.readOnly || this.g) return;
    const s = back ? this.history.undo(this.objects, [...this.sel]) : this.history.redo(this.objects, [...this.sel]);
    if (!s) return;
    this.objects = s.state;
    this.index();
    this.sel = new Set((s.meta as string[] | undefined)?.filter((id) => this.byId.has(id)) ?? []);
    if (this.session) {
      const o = this.byId.get(this.session.id);
      if (o && hasText(o)) this.session.setRich(o.text);
      else this.endEdit(false);
    }
    this.announce(back ? 'Undone' : 'Redone');
    this.request();
    this.onChange();
    this.onUi();
  }

  selected(): Obj[] {
    return this.objects.filter((o) => this.sel.has(o.id));
  }
  /** Every object of the groups of |ids|. */
  withGroups(ids: Iterable<string>): Set<string> {
    const out = new Set(ids);
    const groups = new Set<string>();
    for (const id of out) {
      const g = this.byId.get(id)?.g;
      if (g) groups.add(g);
    }
    if (groups.size) for (const o of this.objects) if (o.g && groups.has(o.g)) out.add(o.id);
    return out;
  }
  select(ids: Iterable<string>, announce = true): void {
    this.sel = this.withGroups(ids);
    this.request();
    this.onUi();
    if (announce) this.announceSel();
  }
  selectionBounds(): Rect | null {
    return union(this.selected().map((o) => this.scene.boundsOf(o, this.get)));
  }

  setTool(t: Tool): void {
    if (this.readOnly && t !== 'select' && t !== 'hand') return;
    this.endEdit();
    this.tool = t;
    if (t !== 'select') this.select([], false);
    this.cursor();
    this.onUi();
    this.announce(`${t[0]!.toUpperCase()}${t.slice(1)} tool`);
  }

  announce(text: string): void {
    this.live.textContent = '';
    requestAnimationFrame(() => (this.live.textContent = text));
  }
  private announceSel(): void {
    const s = this.selected();
    if (!s.length) return;
    if (s.length > 1) return this.announce(`${s.length} objects selected`);
    const o = s[0]!;
    const t = hasText(o) ? plainText(o.text).trim().slice(0, 80) : '';
    this.announce(`${NAMES[o.type] ?? o.type}${t ? `: ${t}` : ''}, selected`);
  }

  // ------------------------------------------------------------------------------------------- view

  get size(): { w: number; h: number } {
    return { w: this.vp.clientWidth, h: this.vp.clientHeight };
  }
  setView(v: View, animate = false): void {
    cancelAnimationFrame(this.viewAnim);
    if (!animate || reduced()) {
      this.view = { tx: v.tx, ty: v.ty, z: clampZ(v.z) };
      this.viewChanged();
      return;
    }
    const from = this.view;
    const t0 = performance.now();
    const tick = (now: number) => {
      const t = Math.min(1, (now - t0) / 240);
      const k = 1 - (1 - t) ** 3;
      // Zoom interpolates in log space so the motion looks even.
      const z = Math.exp(Math.log(from.z) + (Math.log(v.z) - Math.log(from.z)) * k);
      this.view = { z, tx: from.tx + (v.tx - from.tx) * k, ty: from.ty + (v.ty - from.ty) * k };
      this.viewChanged();
      if (t < 1) this.viewAnim = requestAnimationFrame(tick);
    };
    this.viewAnim = requestAnimationFrame(tick);
  }
  private viewChanged(): void {
    // While the view moves, the world layer is a composited texture; when it settles, text renders sharp again.
    this.world.style.willChange = 'transform';
    clearTimeout(this.settleTimer);
    this.settleTimer = setTimeout(() => (this.world.style.willChange = ''), 160);
    this.request();
    this.onViewChange();
    this.onUi();
  }
  zoomBy(f: number, at?: Pt): void {
    const { w, h } = this.size;
    const p = at ?? { x: w / 2, y: h / 2 };
    this.setView(zoomAt(this.view, p.x, p.y, this.view.z * f), !at);
  }
  zoomTo(z: number): void {
    const { w, h } = this.size;
    this.setView(zoomAt(this.view, w / 2, h / 2, z), true);
  }
  /** Shows everything (or the selection), at most 100 %. */
  fit(selection = false, animate = true): void {
    const r = selection ? this.selectionBounds() : union(this.objects.map((o) => this.scene.boundsOf(o, this.get)));
    const { w, h } = this.size;
    if (!r) return this.setView({ tx: w / 2, ty: h / 2, z: 1 }, animate);
    this.setView(fitView(r, w, h, 80, selection ? 2 : 1), animate);
  }
  /** Scrolls |r| into view if it is outside (keyboard selection). */
  private reveal(r: Rect): void {
    const { w, h } = this.size;
    const v = viewRect(this.view, w, h);
    if (containsRect(expand(v, -24 / this.view.z), r)) return;
    const c = center(r);
    this.setView({ z: this.view.z, tx: w / 2 - c.x * this.view.z, ty: h / 2 - c.y * this.view.z }, true);
  }

  // ------------------------------------------------------------------------------------------- render

  request(): void {
    if (!this.raf) this.raf = requestAnimationFrame(() => this.frame());
  }
  /** Renders now (before reading the DOM of an object). */
  flush(): void {
    cancelAnimationFrame(this.raf);
    this.frame();
  }
  private frame(): void {
    this.raf = 0;
    const v = this.view;
    const { w, h } = this.size;
    this.world.style.transform = `translate(${v.tx}px,${v.ty}px) scale(${v.z})`;
    // The dot grid: 24 world units, coarser when zoomed out so dots never crowd.
    let gs = 24 * v.z;
    while (gs < 14) gs *= 4;
    const st = this.vp.style;
    st.setProperty('--gs', `${gs}px`);
    st.setProperty('--gx', `${v.tx % gs}px`);
    st.setProperty('--gy', `${v.ty % gs}px`);
    st.setProperty('--ga', String(Math.min(1, Math.max(0.35, (gs - 10) / 20))));
    const vis = expand(viewRect(v, w, h), Math.max(w, h) / v.z / 2);
    const keep = new Set(this.sel);
    if (this.session) keep.add(this.session.id);
    this.scene.sync(this.objects, this.get, vis, keep);
    this.drawOverlay();
  }

  private drawOverlay(): void {
    const v = this.view;
    const S = (x: number, y: number) => toScreen(v, x, y);
    const parts: string[] = [];
    const rect = (r: Rect, cls: string) => {
      const a = S(r.x, r.y);
      parts.push(`<rect class="${cls}" x="${a.x}" y="${a.y}" width="${r.w * v.z}" height="${r.h * v.z}"/>`);
    };
    const outline = (o: Obj, cls: string) => {
      if (o.type === 'line') {
        const e = lineEnds(o, this.get);
        const pts = linePoints(e.a, e.b, e.c).map((p) => S(p.x, p.y));
        parts.push(`<polyline class="${cls}" points="${pts.map((p) => `${p.x},${p.y}`).join(' ')}"/>`);
      } else rect(expand(this.scene.boundsOf(o, this.get), 2 / v.z), cls);
    };
    const hov = this.hover && !this.sel.has(this.hover) ? this.byId.get(this.hover) : undefined;
    if (hov && !this.g) outline(hov, 'hover');
    if (this.bindHint) {
      const b = this.byId.get(this.bindHint);
      if (b) rect(expand(this.scene.boundsOf(b, this.get), 4 / v.z), 'bind');
    }
    /**
     * Resize handles around |r|: a strip along every side (grab the edge anywhere) and the visible handles on top.
     * A text box only has its side bars (its height follows its text), always shown, however small it is drawn.
     */
    const handles = (r: Rect, textOnly: boolean) => {
      const a = S(r.x, r.y);
      const b = S(r.x + r.w, r.y + r.h);
      const strips: [Handle, number, number, number, number][] = [
        ['e', b.x - 5, a.y, 10, b.y - a.y], ['w', a.x - 5, a.y, 10, b.y - a.y],
        ...(textOnly ? [] : ([['n', a.x, a.y - 5, b.x - a.x, 10], ['s', a.x, b.y - 5, b.x - a.x, 10]] as [Handle, number, number, number, number][])),
      ];
      for (const [hd, x, y, w, h] of strips) parts.push(`<rect class="hit h-${hd}" data-h="${hd}" x="${x}" y="${y}" width="${w}" height="${Math.max(0, h)}"/>`);
      for (const hd of HANDLES) {
        if (textOnly && hd !== 'e' && hd !== 'w') continue;
        if (!textOnly && (b.x - a.x < 28 || b.y - a.y < 28) && hd.length === 1) continue;
        const s = S(r.x + (hd.includes('w') ? 0 : hd.includes('e') ? r.w : r.w / 2), r.y + (hd.includes('n') ? 0 : hd.includes('s') ? r.h : r.h / 2));
        if (textOnly) {
          const h = Math.min(22, Math.max(12, (b.y - a.y) * 0.6));
          parts.push(`<rect class="handle bar h-${hd}" data-h="${hd}" x="${s.x - 3}" y="${s.y - h / 2}" width="6" height="${h}" rx="3"/>`);
        } else parts.push(`<rect class="handle h-${hd}" data-h="${hd}" x="${s.x - 4.5}" y="${s.y - 4.5}" width="9" height="9" rx="2.5"/>`);
      }
    };
    const sel = this.selected();
    const editing = this.session ? this.byId.get(this.session.id) : undefined;
    if (editing) {
      const r = this.scene.boundsOf(editing, this.get);
      rect(expand(r, 6 / v.z), 'editing');
      // The box being edited can be resized too (the caret stays in it).
      if (!this.readOnly && isBox(editing)) handles(expand(r, 6 / v.z), editing.type === 'text');
    } else if (sel.length) {
      const moving = this.g?.k === 'move' && this.g.moved;
      if (sel.length > 1) for (const o of sel) outline(o, 'member');
      const single = sel.length === 1 ? sel[0]! : null;
      if (single?.type === 'line') {
        const e = lineEnds(single, this.get);
        outline(single, 'member');
        if (!moving) {
          const mid = linePoints(e.a, e.b, e.c)[e.c ? 8 : 0]!;
          const m = e.c ? mid : { x: (e.a.x + e.b.x) / 2, y: (e.a.y + e.b.y) / 2 };
          for (const [name, p] of [['a', e.a], ['b', e.b], ['bend', m]] as const) {
            const s = S(p.x, p.y);
            parts.push(`<circle class="handle${name === 'bend' ? ' bend' : ''}" data-h="${name}" cx="${s.x}" cy="${s.y}" r="${name === 'bend' ? 4.5 : 6}"/>`);
          }
        }
      } else {
        const r = this.selectionBounds()!;
        // A text box's frame and handles stand off its text a little (the text itself has no padding).
        const pad = single?.type === 'text' ? 5 : 1;
        rect(expand(r, pad / v.z), 'box');
        if (!moving && !this.readOnly) handles(expand(r, (pad - 1) / v.z), single?.type === 'text');
      }
    }
    if (this.marquee) rect(this.marquee, 'marquee');
    if (this.guides) {
      for (const gd of this.guides.vx) {
        const a = S(gd.at, gd.from);
        const b = S(gd.at, gd.to);
        parts.push(`<line class="guide" x1="${a.x}" y1="${a.y}" x2="${b.x}" y2="${b.y}"/>`);
      }
      for (const gd of this.guides.hy) {
        const a = S(gd.from, gd.at);
        const b = S(gd.to, gd.at);
        parts.push(`<line class="guide" x1="${a.x}" y1="${a.y}" x2="${b.x}" y2="${b.y}"/>`);
      }
    }
    this.ov.innerHTML = parts.join('');
  }

  private cursor(): void {
    const c =
      this.g?.k === 'pan' ? 'grabbing'
      : this.space || this.tool === 'hand' ? 'grab'
      : this.tool === 'select' ? (this.hover ? 'move' : 'default')
      : this.tool === 'text' ? 'text'
      : this.tool === 'eraser' ? 'cell'
      : 'crosshair';
    this.vp.dataset.cursor = c;
  }

  // ------------------------------------------------------------------------------------------- pointer

  private local(e: { clientX: number; clientY: number }): Pt {
    const r = this.vp.getBoundingClientRect();
    return { x: e.clientX - r.left, y: e.clientY - r.top };
  }
  private worldAt(e: { clientX: number; clientY: number }): Pt {
    const s = this.local(e);
    return toWorld(this.view, s.x, s.y);
  }
  private tol(): number {
    return 6 / this.view.z;
  }
  private bindTarget(p: Pt, skip?: string): BoxObj | null {
    const o = topHit(this.objects, p, 2 / this.view.z, this.get, (x) => x.type === 'line' || x.type === 'pen' || x.id === skip);
    return o && isBox(o) ? o : null;
  }

  private down(e: PointerEvent): void {
    const target = e.target as Element;
    if (this.session && this.session.rt.contains(target)) return;
    if (target.closest('.ui')) return;
    const handle = e.button === 0 && this.tool === 'select' && !this.readOnly && !this.space ? target.closest?.('[data-h]')?.getAttribute('data-h') : null;
    if (handle && this.session && !'ab'.includes(handle) && handle !== 'bend') {
      // A resize handle of the box being edited: resize it and keep the caret in its text.
      e.preventDefault();
      const o = this.byId.get(this.session.id);
      if (!o) return;
      this.capture(e);
      this.g = { k: 'resize', h: handle as Handle, start: this.worldAt(e), before: this.objects, orig: new Map([[o.id, o]]), box: this.scene.boundsOf(o, this.get), targets: this.snapTargets(new Set([o.id])) };
      return;
    }
    this.vp.focus({ preventScroll: true });
    const s = this.local(e);
    const p = toWorld(this.view, s.x, s.y);
    this.lastPointer = p;
    if (e.button === 1 || (e.button === 0 && (this.space || this.tool === 'hand'))) {
      e.preventDefault();
      this.g = { k: 'pan', sx: e.clientX, sy: e.clientY, v: this.view };
      this.capture(e);
      return this.cursor();
    }
    if (e.button !== 0) return;
    if (this.session) this.endEdit();
    if (this.readOnly && this.tool !== 'select') return;
    if (handle) {
      this.capture(e);
      const sel = this.selected();
      if (handle === 'a' || handle === 'b') this.g = { k: 'end', id: sel[0]!.id, which: handle, before: this.objects };
      else if (handle === 'bend') this.g = { k: 'bend', id: sel[0]!.id, before: this.objects };
      else this.g = { k: 'resize', h: handle as Handle, start: p, before: this.objects, orig: new Map(sel.map((o) => [o.id, o])), box: this.selectionBounds()!, targets: this.snapTargets(this.sel) };
      return;
    }
    switch (this.tool) {
      case 'select': {
        const o = topHit(this.objects, p, this.tol(), this.get);
        if (o) {
          if (e.shiftKey || e.ctrlKey || e.metaKey) {
            const grp = this.withGroups([o.id]);
            const next = new Set(this.sel);
            const on = !this.sel.has(o.id);
            for (const id of grp) on ? next.add(id) : next.delete(id);
            this.select(next);
            if (!on) return;
          } else if (!this.sel.has(o.id)) this.select([o.id]);
          if (this.readOnly) return;
          this.capture(e);
          this.startMove(p, e, e.altKey);
        } else {
          this.capture(e);
          this.g = { k: 'marquee', start: p, base: e.shiftKey ? new Set(this.sel) : new Set() };
          if (!e.shiftKey && this.sel.size) this.select([], false);
        }
        return;
      }
      case 'pen': {
        this.capture(e);
        const el = document.createElementNS('http://www.w3.org/2000/svg', 'path');
        const svg = document.createElementNS('http://www.w3.org/2000/svg', 'svg');
        svg.setAttribute('class', 'o pen preview');
        svg.style.setProperty('--s', `var(--cv-${this.defaults.pen})`);
        el.setAttribute('stroke-width', String(this.defaults.penW));
        svg.append(el);
        this.world.append(svg);
        this.g = { k: 'pen', pts: [p.x, p.y], el };
        return this.penPreview();
      }
      case 'eraser':
        this.capture(e);
        this.g = { k: 'erase', ids: new Set(), last: p };
        return this.eraseAt(p, p);
      default:
        this.capture(e);
        this.g = { k: 'create', tool: this.tool, start: p, sx: s.x, sy: s.y, before: this.objects, id: null };
    }
  }

  private capture(e: PointerEvent): void {
    try {
      this.vp.setPointerCapture(e.pointerId);
    } catch {
      /* the pointer is gone */
    }
  }

  /** What a moved or resized box snaps to: the shown boxes other than |skip| (at most 400). */
  private snapTargets(skip: ReadonlySet<string>): Rect[] {
    const targets: Rect[] = [];
    for (const [id] of this.scene.mounted) {
      if (skip.has(id)) continue;
      const o = this.byId.get(id);
      if (o && o.type !== 'line' && targets.length < 400) targets.push(this.scene.boundsOf(o, this.get));
    }
    return targets;
  }

  private startMove(p: Pt, e: PointerEvent, alt: boolean): void {
    const sel = this.selected();
    this.g = { k: 'move', start: p, sx: e.clientX, sy: e.clientY, before: this.objects, orig: new Map(sel.map((o) => [o.id, o])), box: this.selectionBounds()!, targets: this.snapTargets(this.sel), moved: false, alt };
  }

  private move(e: PointerEvent): void {
    const p = this.worldAt(e);
    this.lastPointer = p;
    const g = this.g;
    if (!g) {
      if (this.tool !== 'select' || e.buttons) return;
      const h = topHit(this.objects, p, this.tol(), this.get);
      const id = h?.id ?? null;
      if (id !== this.hover) {
        this.hover = id;
        this.cursor();
        this.request();
      }
      return;
    }
    switch (g.k) {
      case 'pan':
        return this.setView({ z: g.v.z, tx: g.v.tx + e.clientX - g.sx, ty: g.v.ty + e.clientY - g.sy });
      case 'move': {
        if (!g.moved) {
          if (Math.hypot(e.clientX - g.sx, e.clientY - g.sy) < 3) return;
          g.moved = true;
          if (g.alt) {
            // Alt-drag: move copies, leave the originals.
            const copies = cloneObjects([...g.orig.values()], 0, 0);
            this.objects = [...this.objects, ...copies];
            this.index();
            g.orig = new Map(copies.map((o) => [o.id, o]));
            this.sel = new Set(copies.map((o) => o.id));
          }
        }
        let dx = p.x - g.start.x;
        let dy = p.y - g.start.y;
        this.guides = null;
        if (!e.altKey || g.alt) {
          const sn = snapRect({ ...g.box, x: g.box.x + dx, y: g.box.y + dy }, g.targets, 6 / this.view.z);
          dx += sn.dx;
          dy += sn.dy;
          if (sn.vx.length || sn.hy.length) this.guides = sn;
        }
        const ids = new Set(g.orig.keys());
        const map = new Map<string, Obj>();
        for (const [id, o] of g.orig) map.set(id, moveObj(o, dx, dy, ids, this.get));
        this.objects = Editor.patch(this.objects, map);
        this.index();
        return this.request();
      }
      case 'resize': {
        const aspect = e.shiftKey || (g.orig.size === 1 && [...g.orig.values()][0]!.type === 'image');
        let nb = resizeRect(g.box, g.h, p.x - g.start.x, p.y - g.start.y, aspect, 4);
        // The moving sides snap to the other boxes' edges and centers (Alt: no snapping).
        this.guides = null;
        if (!e.altKey && !aspect) {
          const sn = snapEdges(nb, g.h, g.targets, 6 / this.view.z);
          nb = sn.r;
          if (sn.vx.length || sn.hy.length) this.guides = sn;
        }
        const map = new Map<string, Obj>();
        for (const [id, o] of g.orig) map.set(id, resizeObj(o, g.box, nb, g.h, this.get));
        this.objects = Editor.patch(this.objects, map);
        this.index();
        return this.request();
      }
      case 'end': {
        const l = this.byId.get(g.id) as LineObj;
        const t = this.bindTarget(p, g.id);
        this.bindHint = t && !e.altKey ? t.id : null;
        const end: End = this.bindHint ? { x: p.x, y: p.y, id: this.bindHint } : { x: p.x, y: p.y };
        this.objects = Editor.patch(this.objects, new Map([[l.id, { ...l, [g.which]: end }]]));
        this.index();
        return this.request();
      }
      case 'bend': {
        const l = this.byId.get(g.id) as LineObj;
        const e2 = lineEnds({ ...l, bend: 0 }, this.get);
        const len = Math.hypot(e2.b.x - e2.a.x, e2.b.y - e2.a.y) || 1;
        // Signed distance from the straight line, along its normal (-dy, dx).
        const bend = ((p.x - (e2.a.x + e2.b.x) / 2) * -(e2.b.y - e2.a.y) + (p.y - (e2.a.y + e2.b.y) / 2) * (e2.b.x - e2.a.x)) / len;
        const n: LineObj = { ...l, bend: Math.abs(bend) < 4 / this.view.z ? 0 : bend };
        if (!n.bend) delete n.bend;
        this.objects = Editor.patch(this.objects, new Map([[l.id, n]]));
        this.index();
        return this.request();
      }
      case 'marquee': {
        const r = rectFrom(g.start, p);
        this.marquee = r;
        const ids = new Set(g.base);
        for (const o of this.objects) if (intersects(r, this.scene.boundsOf(o, this.get)) && marqueeHits(o, r, this.get)) ids.add(o.id);
        this.sel = this.withGroups(ids);
        this.onUi();
        return this.request();
      }
      case 'pen': {
        const last = { x: g.pts[g.pts.length - 2]!, y: g.pts[g.pts.length - 1]! };
        if (Math.hypot(p.x - last.x, p.y - last.y) * this.view.z < 1.5) return;
        for (const ce of e.getCoalescedEvents?.() ?? [e]) {
          const q = this.worldAt(ce);
          g.pts.push(q.x, q.y);
        }
        return this.penPreview();
      }
      case 'erase':
        this.eraseAt(g.last, p);
        g.last = p;
        return;
      case 'create':
        return this.createMove(g, p, e);
    }
  }

  private penPreview(): void {
    const g = this.g;
    if (g?.k !== 'pen') return;
    g.el.setAttribute('d', smoothPath(smoothPoints(g.pts)));
  }

  private eraseAt(a: Pt, b: Pt): void {
    const g = this.g;
    if (g?.k !== 'erase') return;
    const tol = 4 / this.view.z;
    const steps = Math.max(1, Math.ceil((Math.hypot(b.x - a.x, b.y - a.y) * this.view.z) / 4));
    for (let i = 0; i <= steps; i++) {
      const p = { x: a.x + ((b.x - a.x) * i) / steps, y: a.y + ((b.y - a.y) * i) / steps };
      const o = topHit(this.objects, p, tol, this.get, (x) => g.ids.has(x.id));
      if (o)
        for (const id of this.withGroups([o.id])) {
          g.ids.add(id);
          this.scene.element(id)?.classList.add('erasing');
        }
    }
  }

  private createMove(g: Extract<Gesture, { k: 'create' }>, p: Pt, e: PointerEvent): void {
    const far = Math.hypot(e.clientX - this.vp.getBoundingClientRect().left - g.sx, e.clientY - this.vp.getBoundingClientRect().top - g.sy) >= 4;
    if (!g.id && !far) return;
    const d = this.defaults;
    let o: Obj;
    const id = g.id ?? newId();
    if (g.tool === 'arrow' || g.tool === 'line') {
      const sa = this.bindTarget(g.start);
      const tb = this.bindTarget(p, sa?.id);
      this.bindHint = tb && !e.altKey ? tb.id : null;
      o = {
        id, type: 'line',
        a: sa ? { x: g.start.x, y: g.start.y, id: sa.id } : { x: g.start.x, y: g.start.y },
        b: this.bindHint ? { x: p.x, y: p.y, id: this.bindHint } : { x: p.x, y: p.y },
        ha: 'none', hb: g.tool === 'arrow' ? 'arrow' : 'none', stroke: d.lineColor, sw: d.lineW,
      };
    } else {
      let r = rectFrom(g.start, p);
      if (e.shiftKey) {
        const m = Math.max(r.w, r.h);
        r = { x: p.x < g.start.x ? g.start.x - m : g.start.x, y: p.y < g.start.y ? g.start.y - m : g.start.y, w: m, h: m };
      }
      o = this.newBox(g.tool, id, r);
    }
    this.objects = g.id ? Editor.patch(this.objects, new Map([[id, o]])) : [...this.objects, o];
    g.id = id;
    this.index();
    this.sel = new Set([id]);
    this.request();
  }

  /** A new text box, sticky note or shape at |r| (the current styles). */
  private newBox(tool: Tool, id: string, r: Rect): Obj {
    const d = this.defaults;
    const box = { id, x: r.x, y: r.y, w: Math.max(8, r.w), h: Math.max(8, r.h) };
    if (tool === 'text') return { ...box, type: 'text', wrap: true, text: emptyRich() };
    if (tool === 'sticky') return { ...box, type: 'sticky', fill: d.sticky, text: emptyRich() };
    return { ...box, type: tool as ShapeKind, fill: d.fill, stroke: d.stroke, sw: d.sw, text: emptyRich() };
  }

  private up(e: PointerEvent, cancel = false): void {
    const g = this.g;
    if (!g) return;
    this.g = null;
    this.guides = null;
    this.marquee = null;
    this.bindHint = null;
    try {
      this.vp.releasePointerCapture(e.pointerId);
    } catch {
      /* not captured */
    }
    const commit = (before: Obj[], key = '') => {
      if (this.objects === before) return;
      const now = this.objects;
      this.objects = before;
      this.edit(() => now, key);
    };
    switch (g.k) {
      case 'pan':
        break;
      case 'move':
      case 'resize':
      case 'bend':
      case 'end':
        if (cancel) this.load(g.before);
        else commit(g.before);
        break;
      case 'marquee':
        this.announceSel();
        break;
      case 'pen': {
        (g.el.parentNode as Element | null)?.remove();
        if (cancel) break;
        const pts = simplify(smoothPoints(g.pts), 0.5 / this.view.z);
        const xs = pts.filter((_, i) => i % 2 === 0);
        const ys = pts.filter((_, i) => i % 2 === 1);
        const x = Math.min(...xs);
        const y = Math.min(...ys);
        const w = Math.max(1, Math.max(...xs) - x);
        const h = Math.max(1, Math.max(...ys) - y);
        const rel = pts.map((n, i) => Math.round((n - (i % 2 ? y : x)) * 100) / 100);
        const pen: PenObj = { id: newId(), type: 'pen', x, y, w, h, pw: w, ph: h, pts: rel, stroke: this.defaults.pen, sw: this.defaults.penW };
        this.edit((objs) => [...objs, pen]);
        break;
      }
      case 'erase':
        for (const id of g.ids) this.scene.element(id)?.classList.remove('erasing');
        if (!cancel && g.ids.size) this.remove(g.ids);
        break;
      case 'create': {
        if (cancel) {
          this.load(g.before);
          break;
        }
        const p = this.worldAt(e);
        if (!g.id) {
          // A click: a default size, centered on the click (text: a box that grows as you type).
          if (g.tool === 'arrow' || g.tool === 'line') break;
          const size = g.tool === 'sticky' ? [200, 200] : g.tool === 'text' ? [0, 0] : g.tool === 'ellipse' ? [140, 140] : [180, 110];
          const id = newId();
          const o =
            g.tool === 'text'
              ? ({ id, type: 'text', x: p.x, y: p.y - 14, w: 8, h: 28, wrap: false, text: emptyRich() } as Obj)
              : this.newBox(g.tool, id, { x: p.x - size[0]! / 2, y: p.y - size[1]! / 2, w: size[0]!, h: size[1]! });
          this.objects = [...this.objects, o];
          this.index();
          g.id = id;
        }
        const o = this.byId.get(g.id)!;
        if (o.type === 'line' && Math.hypot(o.b.x - o.a.x, o.b.y - o.a.y) * this.view.z < 6 && !o.b.id) {
          this.load(g.before);
          break;
        }
        commit(g.before);
        this.tool = 'select';
        this.select([g.id]);
        this.cursor();
        if (o.type === 'text' || o.type === 'sticky') {
          this.created = o.id;
          this.editText(o.id, 'end');
        }
        break;
      }
    }
    this.cursor();
    this.request();
    this.onUi();
  }

  private dblclick(e: MouseEvent): void {
    if (this.readOnly || this.tool !== 'select' || (this.session && this.session.rt.contains(e.target as Node))) return;
    if ((e.target as Element).closest('.ui')) return;
    const hd = (e.target as Element).closest?.('[data-h]')?.getAttribute('data-h');
    if (hd === 'e' || hd === 'w') {
      // Double-click a text box's side: back to its natural width (it grows with its longest line).
      const t = this.session ? this.byId.get(this.session.id) : this.selected()[0];
      if (t?.type === 'text' && t.wrap) this.update([t.id], (x) => (x.type === 'text' ? { ...x, wrap: false } : x));
      return;
    }
    const p = this.worldAt(e);
    const o = topHit(this.objects, p, this.tol(), this.get);
    if (o && hasText(o)) {
      this.select([o.id], false);
      return this.editText(o.id, { x: e.clientX, y: e.clientY });
    }
    if (o?.type === 'line') {
      const l = o;
      this.update([l.id], () => ({ ...l, bend: l.bend ? 0 : 40 }));
      return;
    }
    if (o) return;
    // Double-click on empty canvas: a text box there.
    const id = newId();
    this.edit((objs) => [...objs, { id, type: 'text', x: p.x, y: p.y - 14, w: 8, h: 28, wrap: false, text: emptyRich() }]);
    this.created = id;
    this.select([id], false);
    this.editText(id, 'end');
  }

  private wheel(e: WheelEvent): void {
    if (this.session && this.session.rt.contains(e.target as Node) && !(e.ctrlKey || e.metaKey) && this.session.rt.scrollHeight > this.session.rt.clientHeight) return;
    e.preventDefault();
    const s = this.local(e);
    const scale = e.deltaMode === 1 ? 16 : e.deltaMode === 2 ? this.size.h : 1;
    if (e.ctrlKey || e.metaKey) {
      // Pinch arrives as ctrl+wheel with small deltas; a mouse wheel notch is about 100.
      const d = Math.max(-25, Math.min(25, e.deltaY * scale));
      this.setView(zoomAt(this.view, s.x, s.y, this.view.z * Math.exp(-d / 100)));
    } else {
      const dx = e.shiftKey && !e.deltaX ? e.deltaY : e.deltaX;
      const dy = e.shiftKey && !e.deltaX ? 0 : e.deltaY;
      this.setView({ z: this.view.z, tx: this.view.tx - dx * scale, ty: this.view.ty - dy * scale });
    }
  }

  // ------------------------------------------------------------------------------------------- text editing

  editText(id: string, at: { x: number; y: number } | 'end' | 'all'): void {
    const o = this.byId.get(id);
    if (!o || !hasText(o) || this.readOnly) return;
    if (this.session?.id === id) return;
    const L = loaded();
    if (!L) {
      void lazy().then(() => this.editText(id, at));
      return;
    }
    this.endEdit();
    this.sel = new Set([id]);
    this.scene.editing = id;
    this.flush();
    const r = this.scene.rt(id);
    if (!r) return;
    this.session = new L.TextSession(id, r.rt, o.text, r.index, {
      change: (rich, key) => {
        this.scene.setIndex(id, this.session!.index);
        this.update([id], (x) => (hasText(x) ? { ...x, text: rich } : x), key);
        requestAnimationFrame(() => this.scene.remeasure(id));
      },
      undo: () => this.undo(),
      redo: () => this.redo(),
      exit: () => {
        this.endEdit();
        this.select([id]);
      },
      selectionChanged: () => this.onUi(),
      key: (e) => this.editingKey(e),
    }, BASE[o.type] ?? 16);
    this.session.focus(at);
    this.request();
    this.onUi();
  }

  endEdit(restoreFocus = true): void {
    const s = this.session;
    if (!s) return;
    this.session = null;
    this.scene.editing = null;
    s.stop();
    this.scene.invalidate(s.id);
    const o = this.byId.get(s.id);
    // A new text box left empty goes away again (and so does its undo step).
    if (o && o.type === 'text' && isEmpty(o.text)) {
      this.objects = this.objects.filter((x) => x.id !== s.id);
      this.index();
      this.sel.delete(s.id);
      if (this.created === s.id) this.history.dropIf((st) => !st.some((x) => x.id === s.id));
      this.onChange();
    } else if (o && this.created === s.id) {
      // A new object and the text typed into it right away undo as one step.
      this.history.squashWhile((st) => st.some((x) => x.id === s.id));
    }
    this.created = null;
    this.history.seal();
    if (restoreFocus) this.vp.focus({ preventScroll: true });
    this.request();
    this.onUi();
  }

  /** Formats the text being edited, or all text of the selected objects. */
  format(op: FormatOp): void {
    if (this.session) return this.session.format(op);
    const L = loaded();
    if (!L) return void lazy().then(() => this.format(op));
    this.update(this.sel, (o) => {
      if (!hasText(o)) return o;
      const [s, e] = L.allRange(o.text);
      return { ...o, text: L.applyFormat(o.text, s, e, op, BASE[o.type]) };
    });
  }

  /** Canvas keys that still work while editing text: zoom. */
  private editingKey(e: KeyboardEvent): boolean {
    const mod = e.ctrlKey || e.metaKey;
    if (mod && (e.key === '=' || e.key === '+' || e.key === '-' || e.key === '0')) {
      this.zoomKey(e.key);
      return true;
    }
    return false;
  }
  private zoomKey(k: string): void {
    if (k === '0') this.zoomTo(1);
    else this.zoomBy(k === '-' ? 1 / 1.25 : 1.25);
  }

  // ------------------------------------------------------------------------------------------- commands

  remove(ids: Iterable<string>): void {
    const gone = new Set(ids);
    if (!gone.size) return;
    if (this.session && gone.has(this.session.id)) this.endEdit();
    this.edit((objs) =>
      objs
        .filter((o) => !gone.has(o.id))
        .map((o) => {
          if (o.type !== 'line' || !((o.a.id && gone.has(o.a.id)) || (o.b.id && gone.has(o.b.id)))) return o;
          const e = lineEnds(o, this.get);
          return { ...o, a: o.a.id && gone.has(o.a.id) ? { x: e.a.x, y: e.a.y } : o.a, b: o.b.id && gone.has(o.b.id) ? { x: e.b.x, y: e.b.y } : o.b };
        }),
    );
    for (const id of gone) this.sel.delete(id);
    this.announce(`Deleted ${gone.size === 1 ? 'one object' : `${gone.size} objects`}`);
    this.onUi();
  }

  duplicate(): void {
    const sel = this.selected();
    if (!sel.length) return;
    const copies = cloneObjects(sel, 24, 24);
    this.edit((objs) => [...objs, ...copies]);
    this.select(copies.map((o) => o.id));
  }

  /** Paint order: 'front' | 'back' | 'up' | 'down'. */
  order(where: 'front' | 'back' | 'up' | 'down'): void {
    if (!this.sel.size) return;
    this.edit((objs) => {
      const inSel = (o: Obj) => this.sel.has(o.id);
      if (where === 'front') return [...objs.filter((o) => !inSel(o)), ...objs.filter(inSel)];
      if (where === 'back') return [...objs.filter(inSel), ...objs.filter((o) => !inSel(o))];
      const out = objs.slice();
      const idx = out.map((o, i) => (inSel(o) ? i : -1)).filter((i) => i >= 0);
      if (where === 'up') {
        for (let k = idx.length - 1; k >= 0; k--) {
          const i = idx[k]!;
          if (i + 1 < out.length && !inSel(out[i + 1]!)) [out[i], out[i + 1]] = [out[i + 1]!, out[i]!];
        }
      } else {
        for (const i of idx) if (i > 0 && !inSel(out[i - 1]!)) [out[i], out[i - 1]] = [out[i - 1]!, out[i]!];
      }
      return out.every((o, i) => o === objs[i]) ? objs : out;
    });
  }

  group(on: boolean): void {
    const sel = this.selected();
    if (on && sel.length < 2) return;
    const g = newId();
    this.update(this.sel, (o) => {
      const n = { ...o } as Obj;
      if (on) n.g = g;
      else delete n.g;
      return n;
    });
    this.announce(on ? 'Grouped' : 'Ungrouped');
  }

  /** Lines up the selection: left / hcenter / right / top / vcenter / bottom, or spreads it evenly (hdist / vdist). */
  align(how: 'left' | 'hcenter' | 'right' | 'top' | 'vcenter' | 'bottom' | 'hdist' | 'vdist'): void {
    const sel = this.selected().filter(isBox);
    const r = union(sel.map((o) => bounds(o, this.get)));
    if (!r || sel.length < 2) return;
    const map = new Map<string, Obj>();
    if (how === 'hdist' || how === 'vdist') {
      const h = how === 'hdist';
      const sorted = [...sel].sort((a, b) => (h ? a.x - b.x : a.y - b.y));
      const total = sorted.reduce((n, o) => n + (h ? o.w : o.h), 0);
      const gap = ((h ? r.w : r.h) - total) / (sorted.length - 1);
      let at = h ? r.x : r.y;
      for (const o of sorted) {
        map.set(o.id, h ? { ...o, x: at } : { ...o, y: at });
        at += (h ? o.w : o.h) + gap;
      }
    } else
      for (const o of sel) {
        const x = how === 'left' ? r.x : how === 'right' ? r.x + r.w - o.w : how === 'hcenter' ? r.x + (r.w - o.w) / 2 : o.x;
        const y = how === 'top' ? r.y : how === 'bottom' ? r.y + r.h - o.h : how === 'vcenter' ? r.y + (r.h - o.h) / 2 : o.y;
        map.set(o.id, { ...o, x, y });
      }
    this.edit((objs) => Editor.patch(objs, map));
  }

  /** Sets a style on the selection (and as the default for new objects of that kind). */
  style(key: 'stroke' | 'fill' | 'sw' | 'dash' | 'ha' | 'hb' | 'shape', value: unknown): void {
    const d = this.defaults;
    this.update(this.sel, (o) => {
      if (key === 'shape' && ['rect', 'ellipse', 'diamond'].includes(o.type)) return { ...o, type: value as ShapeKind } as Obj;
      if (key === 'fill' && o.type === 'sticky') return (d.sticky = value as string), { ...o, fill: value as string };
      if (key === 'fill' && 'fill' in o) return (d.fill = value as string | null), { ...o, fill: value as string | null } as Obj;
      if (key === 'stroke' && 'stroke' in o) {
        if (o.type === 'line') d.lineColor = value as string;
        else if (o.type === 'pen') d.pen = value as string;
        else d.stroke = value as string;
        return { ...o, stroke: value } as Obj;
      }
      if (key === 'sw' && 'sw' in o) {
        if (o.type === 'line') d.lineW = value as number;
        else if (o.type === 'pen') d.penW = value as number;
        else d.sw = value as number;
        return { ...o, sw: value as number } as Obj;
      }
      if (key === 'dash' && (o.type === 'line' || 'stroke' in o) && o.type !== 'pen') {
        const n = { ...o } as Obj & { dash?: true };
        if (value) n.dash = true;
        else delete n.dash;
        return n;
      }
      if ((key === 'ha' || key === 'hb') && o.type === 'line') return { ...o, [key]: value } as Obj;
      return o;
    });
  }

  /** Adds objects (paste, image) centered at |at| (default: the pointer if over the canvas, else the view center). */
  insert(objs: Obj[], at?: Pt): void {
    if (!objs.length || this.readOnly) return;
    const r = union(objs.map((o) => bounds(o, (id) => objs.find((x) => x.id === id))))!;
    const { w, h } = this.size;
    const c = at ?? this.lastPointer ?? toWorld(this.view, w / 2, h / 2);
    const copies = cloneObjects(objs, Math.round(c.x - (r.x + r.w / 2)), Math.round(c.y - (r.y + r.h / 2)));
    this.edit((all) => [...all, ...copies]);
    this.select(copies.map((o) => o.id));
  }

  private copy(e: ClipboardEvent, cut: boolean): void {
    if (this.session || isField(document.activeElement) || !this.sel.size) return;
    const sel = this.selected();
    const text = sel.filter(hasText).map((o) => plainText(o.text)).join('\n\n');
    const json = JSON.stringify({ veyraCanvas: 1, objects: sel });
    this.clip = { text, json };
    e.preventDefault();
    e.clipboardData?.setData('text/plain', text || ' ');
    e.clipboardData?.setData(CLIP_TYPE, json);
    if (cut) this.remove(this.sel);
  }

  private paste(e: ClipboardEvent): void {
    if (this.session || isField(document.activeElement) || this.readOnly) return;
    const cd = e.clipboardData;
    if (!cd) return;
    e.preventDefault();
    const text = cd.getData('text/plain');
    const json = cd.getData(CLIP_TYPE) || (this.clip && (this.clip.text || ' ') === text ? this.clip.json : '');
    if (json) {
      try {
        const v = JSON.parse(json) as { objects?: unknown[] };
        const objs = (v.objects ?? []).map(parseObject).filter((o): o is Obj => o !== null);
        return this.insert(objs);
      } catch {
        /* not ours after all */
      }
    }
    const file = [...cd.files].find((f) => /^image\/(png|jpeg|webp|gif)$/.test(f.type));
    if (file) {
      void import('./image').then((m) => m.imageObject(file)).then(
        (o) => this.insert([o]),
        (err: Error) => this.onError(err.message),
      );
      return;
    }
    const html = cd.getData('text/html');
    if (!html && !text) return;
    void lazy().then((L) => {
      const rich = html ? L.fromDom(new DOMParser().parseFromString(html, 'text/html').body, { external: true }).rich : L.fromPlain(text);
      if (isEmpty(rich)) return;
      const long = plainText(rich).length > 40;
      this.insert([{ id: newId(), type: 'text', x: 0, y: 0, w: long ? 420 : 8, h: 28, wrap: long, text: rich }]);
    });
  }
  onError: (message: string) => void = () => {};

  // ------------------------------------------------------------------------------------------- keyboard

  private keydown(e: KeyboardEvent): void {
    if (e.defaultPrevented || isField(e.target as Element) || this.session) return;
    if ((e.target as Element).closest?.('.ui') && (e.key === 'Enter' || e.key === ' ')) return;
    const mod = e.ctrlKey || e.metaKey;
    const k = e.key.toLowerCase();
    const run = (f: () => void) => {
      e.preventDefault();
      f();
    };
    if (e.code === 'Space' && !mod) {
      if (!this.space) {
        this.space = true;
        this.cursor();
      }
      return e.preventDefault();
    }
    if (mod) {
      if (k === 'z') return run(() => (e.shiftKey ? this.redo() : this.undo()));
      if (k === 'y') return run(() => this.redo());
      if (k === 'a') return run(() => this.select(this.objects.map((o) => o.id)));
      if (k === 'd') return run(() => this.duplicate());
      if (k === 'g') return run(() => this.group(!e.shiftKey));
      if (e.key === '=' || e.key === '+' || e.key === '-' || e.key === '0') return run(() => this.zoomKey(e.key));
      if (e.code === 'BracketRight' || e.code === 'BracketLeft') return run(() => this.order(e.code === 'BracketRight' ? (e.shiftKey ? 'front' : 'up') : e.shiftKey ? 'back' : 'down'));
      if (!e.shiftKey && (k === 'b' || k === 'i' || k === 'u') && this.sel.size) return run(() => this.format({ mark: k }));
      return;
    }
    if (e.altKey) return;
    if (e.shiftKey && (e.code === 'Digit1' || e.code === 'Digit2')) return run(() => this.fit(e.code === 'Digit2'));
    switch (e.key) {
      case 'Delete':
      case 'Backspace':
        return run(() => this.remove(this.sel));
      case 'Escape':
        return run(() => (this.tool !== 'select' ? this.setTool('select') : this.select([], false)));
      case 'Enter':
      case 'F2': {
        const o = this.selected()[0];
        if (o && this.sel.size === 1 && hasText(o)) run(() => this.editText(o.id, 'end'));
        return;
      }
      case 'Tab': {
        if (!this.objects.length) return;
        return run(() => {
          const cur = this.objects.findIndex((o) => this.sel.has(o.id));
          const n = this.objects.length;
          const next = this.objects[cur < 0 ? (e.shiftKey ? n - 1 : 0) : (cur + (e.shiftKey ? -1 : 1) + n) % n]!;
          this.select([next.id]);
          this.reveal(this.scene.boundsOf(next, this.get));
        });
      }
      case 'ArrowLeft':
      case 'ArrowRight':
      case 'ArrowUp':
      case 'ArrowDown': {
        if (!this.sel.size) {
          const step = e.shiftKey ? 200 : 60;
          const dx = e.key === 'ArrowLeft' ? step : e.key === 'ArrowRight' ? -step : 0;
          const dy = e.key === 'ArrowUp' ? step : e.key === 'ArrowDown' ? -step : 0;
          return run(() => this.setView({ ...this.view, tx: this.view.tx + dx, ty: this.view.ty + dy }, true));
        }
        const step = e.shiftKey ? 10 : 1;
        const dx = e.key === 'ArrowLeft' ? -step : e.key === 'ArrowRight' ? step : 0;
        const dy = e.key === 'ArrowUp' ? -step : e.key === 'ArrowDown' ? step : 0;
        return run(() => this.update(this.sel, (o) => moveObj(o, dx, dy, this.sel, this.get), 'nudge'));
      }
      case '?':
        return run(() => this.onHelp());
    }
    const tool = TOOL_KEYS[k];
    if (tool && !e.shiftKey && e.key.length === 1) return run(() => this.setTool(tool));
    // Typing on a selected empty sticky note or shape starts its text.
    const o = this.sel.size === 1 ? this.selected()[0] : undefined;
    if (o && hasText(o) && isEmpty(o.text) && e.key.length === 1 && !this.readOnly) {
      e.preventDefault();
      const key = e.key;
      void lazy().then(() => {
        this.editText(o.id, 'end');
        document.execCommand('insertText', false, key);
      });
    }
  }
  onHelp: () => void = () => {};
}

/** |o| moved by (dx, dy); a moved line lets go of objects that do not move with it. */
export function moveObj(o: Obj, dx: number, dy: number, moving: ReadonlySet<string>, get: (id: string) => Obj | undefined): Obj {
  if (o.type !== 'line') return { ...o, x: o.x + dx, y: o.y + dy };
  const e = lineEnds(o, get);
  const end = (en: End, p: Pt): End => (en.id && moving.has(en.id) ? en : { x: (en.id ? p.x : en.x) + dx, y: (en.id ? p.y : en.y) + dy });
  return { ...o, a: end(o.a, e.a), b: end(o.b, e.b) };
}

/** |o| fitted from selection bounds |from| into |to|. Text boxes change width only. */
export function resizeObj(o: Obj, from: Rect, to: Rect, h: Handle, get: (id: string) => Obj | undefined): Obj {
  if (o.type === 'line') {
    const m = (en: End): End => {
      if (en.id && get(en.id)) return en;
      const r = mapRect({ x: en.x, y: en.y, w: 0, h: 0 }, from, to);
      return { x: r.x, y: r.y };
    };
    return { ...o, a: m(o.a), b: m(o.b) };
  }
  const r = mapRect(o, from, to);
  if (o.type === 'text') return h === 'n' || h === 's' ? o : { ...o, x: r.x, y: r.y, w: Math.max(24, r.w), wrap: true };
  return { ...o, x: r.x, y: r.y, w: Math.max(4, r.w), h: Math.max(4, r.h) };
}

/** Does marquee |r| catch |o|? Boxes: overlapping; lines and drawings: one of their points inside. */
function marqueeHits(o: Obj, r: Rect, get: (id: string) => Obj | undefined): boolean {
  if (o.type === 'line') {
    const e = lineEnds(o, get);
    const pts = linePoints(e.a, e.b, e.c);
    return pts.some((p) => p.x >= r.x && p.x <= r.x + r.w && p.y >= r.y && p.y <= r.y + r.h) || pts.some((p, i) => i > 0 && distSeg(center(r), pts[i - 1]!, p) < Math.min(r.w, r.h) / 2);
  }
  if (o.type === 'pen') {
    for (let i = 0; i < o.pts.length; i += 2) {
      const x = o.x + (o.pts[i]! * o.w) / o.pw;
      const y = o.y + (o.pts[i + 1]! * o.h) / o.ph;
      if (x >= r.x && x <= r.x + r.w && y >= r.y && y <= r.y + r.h) return true;
    }
    return false;
  }
  return true;
}

const isField = (el: Element | null) => !!el && (el.tagName === 'INPUT' || el.tagName === 'TEXTAREA' || (el as HTMLElement).isContentEditable);
