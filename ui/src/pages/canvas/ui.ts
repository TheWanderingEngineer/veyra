// The canvas page's controls (WRK-003): the title and menu (top left), the tool bar (bottom), undo and zoom
// (bottom corners), and the context bar that floats above the selection (its contents are ctxbar.ts, in the lazy
// editing chunk). Plain DOM (no framework: the page's JS budget goes to the editor). Every control is a real button
// with a name, the bars are toolbars, and pressing a control never takes the caret out of the text being edited.
import { btn, closePop, h, icon, menu, MOD as M, pop, rovingFocus } from './dom';
import type { Editor, Tool } from './editor';
import { toScreen } from './geom';
import { lazy, loaded } from './load';

const TOOLS: [Tool, string, string][] = [
  ['select', 'Select', 'V'], ['hand', 'Hand', 'H'], ['text', 'Text', 'T'], ['sticky', 'Sticky note', 'N'],
  ['rect', 'Rectangle', 'R'], ['ellipse', 'Ellipse', 'O'], ['diamond', 'Diamond', 'D'], ['arrow', 'Arrow', 'A'], ['line', 'Line', 'L'],
  ['pen', 'Pen', 'P'], ['eraser', 'Eraser', 'E'],
];

export interface PageApi {
  title: string;
  setTitle(t: string): void;
  exportAs(format: 'png' | 'svg', selection: boolean): void;
}

export function mountUi(root: HTMLElement, ed: Editor, api: PageApi): { refresh(): void; setTitle(t: string): void } {
  const title = h('input', { class: 'title', 'aria-label': 'Canvas name', maxlength: 120, spellcheck: 'false' });
  title.value = api.title;
  title.readOnly = ed.readOnly;
  title.addEventListener('input', () => title.value.trim() && api.setTitle(title.value.trim()));
  title.addEventListener('keydown', (e) => {
    if (e.key === 'Enter' || e.key === 'Escape') {
      e.preventDefault();
      title.blur();
      ed.vp.focus();
    }
  });
  title.addEventListener('blur', () => {
    if (!title.value.trim()) title.value = api.title;
  });
  const menuBtn = btn('Menu', 'more', () =>
    pop(menuBtn, (p, close) =>
      menu(p, [
        ['Zoom to fit', () => ed.fit(), 'Shift+1'],
        ['Select all', () => ed.select(ed.objects.map((o) => o.id)), `${M}A`],
        null,
        ['Export as PNG', () => api.exportAs('png', false)],
        ['Export as SVG', () => api.exportAs('svg', false)],
        null,
        ['Keyboard shortcuts', () => ed.onHelp(), '?'],
      ], close), 'Menu'),
    { 'aria-haspopup': 'menu', 'aria-expanded': 'false' });
  const top = h('div', { class: 'ui bar top' }, h('span', { class: 'logo' }, icon('logo')), title, menuBtn);

  const toolBtns = new Map<Tool, HTMLButtonElement>();
  const tools = h('div', { class: 'ui bar tools', role: 'toolbar', 'aria-label': 'Tools' });
  TOOLS.forEach(([t, name, key], i) => {
    const b = btn(`${name} (${key})`, t, () => ed.setTool(t), { 'aria-pressed': 'false' });
    toolBtns.set(t, b);
    if (i === 2 || i === 7 || i === 9) tools.append(h('span', { class: 'sep', 'aria-hidden': 'true' }));
    tools.append(b);
  });
  rovingFocus(tools);

  const undoBtn = btn(`Undo (${M}Z)`, 'undo', () => ed.undo());
  const redoBtn = btn(`Redo (${M}Shift+Z)`, 'redo', () => ed.redo());
  const hist = h('div', { class: 'ui bar hist', role: 'toolbar', 'aria-label': 'History' }, undoBtn, redoBtn);
  const pct = h('button', { class: 'b pct', type: 'button', title: 'Zoom to 100 %', 'aria-label': 'Zoom to 100 %', onclick: () => ed.zoomTo(1) }, '100%');
  const zoom = h('div', { class: 'ui bar zoom', role: 'toolbar', 'aria-label': 'Zoom' },
    btn(`Zoom out (${M}-)`, 'minus', () => ed.zoomBy(1 / 1.25)), pct, btn(`Zoom in (${M}+)`, 'plus', () => ed.zoomBy(1.25)), btn('Zoom to fit (Shift+1)', 'fit', () => ed.fit()));
  rovingFocus(hist);
  rovingFocus(zoom);

  const ctx = h('div', { class: 'ui bar ctx', role: 'toolbar', 'aria-label': 'Selection' });
  ctx.hidden = true;
  let sig = '';
  let updaters: (() => void)[] = [];

  const place = () => {
    if (ctx.hidden) return;
    const first = ed.selected()[0];
    const r = ed.session ? first && ed.scene.boundsOf(first, ed.get) : ed.selectionBounds();
    if (!r) return;
    const a = toScreen(ed.view, r.x, r.y);
    const b = toScreen(ed.view, r.x + r.w, r.y + r.h);
    const w = ctx.offsetWidth;
    const hgt = ctx.offsetHeight;
    const vw = ed.vp.clientWidth;
    const vh = ed.vp.clientHeight;
    let y = a.y - hgt - 16;
    if (y < 64) y = b.y + 16;
    if (y + hgt > vh - 72) y = Math.max(64, Math.min(a.y - hgt - 16, vh - 72 - hgt));
    const x = Math.max(8, Math.min(vw - w - 8, (a.x + b.x) / 2 - w / 2));
    ctx.style.translate = `${Math.round(x)}px ${Math.round(y)}px`;
  };

  function refresh(): void {
    for (const [t, b] of toolBtns) b.setAttribute('aria-pressed', String(ed.tool === t));
    undoBtn.disabled = !ed.history.canUndo || ed.readOnly;
    redoBtn.disabled = !ed.history.canRedo || ed.readOnly;
    pct.textContent = `${Math.round(ed.view.z * 100)}%`;
    const sel = ed.selected();
    const next = ed.readOnly || (!sel.length && !ed.session) ? '' : `${ed.session ? 'E' : ''}|${[...new Set(sel.map((o) => o.type))].sort().join(',')}|${sel.length > 1}|${sel.some((o) => o.g)}`;
    if (next !== sig) {
      const L = loaded();
      if (next && !L) {
        ctx.hidden = true;
        void lazy().then(refresh);
        return;
      }
      sig = next;
      closePop();
      ctx.replaceChildren();
      updaters = next && L ? L.buildCtx(ctx, ed, api, refresh) : [];
      rovingFocus(ctx);
    }
    ctx.hidden = !sig || ed.gesturing || !ctx.childElementCount;
    for (const u of updaters) u();
    place();
  }

  root.append(top, ctx, hist, tools, zoom);
  // Pressing a control keeps the caret (and the selection) in the text being edited.
  document.addEventListener('mousedown', (e) => {
    const t = e.target as Element;
    if (ed.session && t.closest?.('.ui') && !t.closest('input')) e.preventDefault();
  });
  ed.onViewChange = place;
  return {
    refresh,
    setTitle(t: string) {
      api.title = t;
      if (document.activeElement !== title) title.value = t;
    },
  };
}
