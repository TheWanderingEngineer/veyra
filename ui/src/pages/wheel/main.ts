// veyra://wheel/ (UI-060): the Quick Wheel's ring. It only ever runs in its overlay (a transparent off-screen
// browser drawn into a borderless window above the page, app/features/wheel/wheel_overlay.cc), never in a tab, and
// it has no bridge: the browser drives it with veyraWheel.open/select/close/replace (CefFrame::ExecuteJavaScript)
// and reads what it reports on the console ("VEYRA_WHEEL ..." lines). All input is the browser's: the page only
// draws. One page instance serves every opening (pre-warmed), so the look (theme, finish, palette) comes with each
// open.
//
// The look: a glass ring (a translucent surface fill, a top sheen, a hairline rim) with a soft shadow under it, one
// wedge per action with a heavier line icon and an optional label, the Fold mark glowing softly in the centre. The
// hovered wedge gets a glassy accent highlight that glides to it (a short eased rotation: "friction"), and a light links
// it to the hub: a beam that starts thin inside the hub, lights the facing stretch of the hub's rim and flares into the
// wedge, gliding with the highlight (one rotated group each, so the move is a single transform: no layout). Opening
// expands with a slight overshoot (~150 ms), closing fades (~120 ms); reduced motion keeps only short fades.
import '../../styles/tokens.css';
import './wheel.css';
import { FALLBACK_ICON, WHEEL_ICONS } from './icons';
import { itemPosition, linkShape, nearestRotation, sectorPath, wedgeCenter, wedgeSpan } from './geometry';

interface Wedge {
  id: string;
  label: string;
  icon: string;
  /** The action cannot run here: the slot keeps its direction, dimmed and never selected. */
  off?: boolean;
}

interface WheelState {
  wedges: Wedge[];
  outer: number;
  inner: number;
  surface: number;
  labels?: boolean;
  compact?: boolean;
  theme?: string;
  finish?: string;
  fx?: Record<string, number | string>;
  private?: boolean;
  click?: boolean;
  perf?: boolean;
  selected?: number;
}

const SVG = 'http://www.w3.org/2000/svg';
const root = document.documentElement;
const host = document.getElementById('wheel') as HTMLDivElement;
const log = (line: string) => console.log(`VEYRA_WHEEL ${line}`);

let state: WheelState | null = null;
let selected = -1;
let rotation = 0;
let openSeq = 0;
let closing = 0;
let ring: HTMLDivElement | null = null;
let highlight: SVGGElement | null = null;
/** The hub-to-wedge link (beam, lit rim arc), rotated with the highlight. */
let link: SVGGElement | null = null;
let items: SVGGElement[] = [];
let hubLabel: SVGTextElement | null = null;
let fold: SVGGElement | null = null;

// Frame timing (perf runs): rAF intervals while open.
let frames: number[] = [];
let lastFrame = 0;
let measuring = false;

function el<K extends keyof SVGElementTagNameMap>(tag: K, attrs: Record<string, string | number> = {}, parent?: Element) {
  const node = document.createElementNS(SVG, tag);
  for (const [k, v] of Object.entries(attrs)) node.setAttribute(k, String(v));
  parent?.appendChild(node);
  return node;
}

/** Theme, finish and palette of the profile that opened the wheel (validated like lib/theme.ts does). */
function applyLook(s: WheelState): void {
  root.dataset.theme = s.theme === 'light' || s.theme === 'dark' ? s.theme : 'system';
  root.dataset.finish = /^[a-z]{1,16}$/.test(s.finish ?? '') ? s.finish! : 'matte';
  for (const attr of [...root.attributes]) if (attr.name.startsWith('data-fx-')) root.removeAttribute(attr.name);
  for (const [name, value] of Object.entries(s.fx ?? {})) {
    if (!/^[a-z]{1,16}$/.test(name)) continue;
    if (typeof value === 'number' && Number.isFinite(value)) root.setAttribute(`data-fx-${name}`, String(Math.round(value)));
    else if (typeof value === 'string' && /^#?[0-9a-z]{1,24}$/.test(value)) root.setAttribute(`data-fx-${name}`, value);
  }
  root.toggleAttribute('data-private', !!s.private);
  root.toggleAttribute('data-compact', !!s.compact);
  root.toggleAttribute('data-labels', s.labels !== false);
}

function iconPaths(name: string): readonly string[] {
  return WHEEL_ICONS[name] ?? FALLBACK_ICON;
}

function build(s: WheelState): HTMLDivElement {
  const size = s.surface;
  const count = s.wedges.length;
  const r1 = s.outer;
  const r0 = s.inner + 4;
  const div = document.createElement('div');
  div.className = 'ring';
  div.style.width = div.style.height = `${size}px`;
  const svg = el('svg', { width: size, height: size, viewBox: `${-size / 2} ${-size / 2} ${size} ${size}` }, div);
  const defs = el('defs', {}, svg);
  // Glass: a sheen from the top, the rim brighter above than below.
  const sheen = el('linearGradient', { id: 'sheen', x1: 0, y1: 0, x2: 0, y2: 1 }, defs);
  el('stop', { offset: '0', class: 'sheen-top' }, sheen);
  el('stop', { offset: '0.55', class: 'sheen-mid' }, sheen);
  el('stop', { offset: '1', class: 'sheen-end' }, sheen);
  const rim = el('linearGradient', { id: 'rim', x1: 0, y1: 0, x2: 0, y2: 1 }, defs);
  el('stop', { offset: '0', class: 'rim-top' }, rim);
  el('stop', { offset: '1', class: 'rim-end' }, rim);
  const hl = el('linearGradient', { id: 'hl', x1: 0, y1: 0, x2: 0, y2: 1 }, defs);
  el('stop', { offset: '0', class: 'hl-top' }, hl);
  el('stop', { offset: '1', class: 'hl-end' }, hl);
  const shadow = el('radialGradient', { id: 'shadow' }, defs);
  el('stop', { offset: '0.62', class: 'shadow-in' }, shadow);
  el('stop', { offset: '1', class: 'shadow-out' }, shadow);
  const glow = el('radialGradient', { id: 'glow' }, defs);
  el('stop', { offset: '0', class: 'glow-in' }, glow);
  el('stop', { offset: '1', class: 'glow-out' }, glow);
  // The link's light: none at the beam's tip inside the hub, brightening through the rim to the wedge's fill. With the
  // labels off the hub shows the label: the beam starts further out, clear of the text.
  const [, half] = wedgeSpan(0, count, 3, (r0 + r1) / 2);
  const shape = linkShape(s.inner, r0 + 3, half, 7, s.labels === false ? 0.66 : 0.38);
  const reach = shape.end;
  const beam = el('radialGradient', { id: 'link', cx: 0, cy: 0, r: reach, gradientUnits: 'userSpaceOnUse' }, defs);
  el('stop', { offset: (shape.apex / reach).toFixed(3), class: 'link-0' }, beam);
  el('stop', { offset: ((s.inner * 0.8) / reach).toFixed(3), class: 'link-1' }, beam);
  el('stop', { offset: (s.inner / reach).toFixed(3), class: 'link-2' }, beam);
  el('stop', { offset: '1', class: 'link-3' }, beam);

  // The shadow under the ring (a soft gradient, cheaper than a filter at 60 fps), a little lower than the ring.
  el('ellipse', { class: 'shadow', cx: 0, cy: 10, rx: r1 + 30, ry: r1 + 26, fill: 'url(#shadow)' }, svg);
  // The glass body and its sheen.
  el('circle', { class: 'body', r: r1 }, svg);
  el('circle', { class: 'sheen', r: r1, fill: 'url(#sheen)' }, svg);
  // Wedge plates (quiet) and the hairline gaps between them.
  const plates = el('g', { class: 'plates' }, svg);
  for (let i = 0; i < count; i++) {
    const [a0, a1] = wedgeSpan(i, count, 3, (r0 + r1) / 2);
    el('path', { class: s.wedges[i]!.off ? 'plate off' : 'plate', d: sectorPath(r0 + 3, r1 - 4, a0, a1, 7) }, plates);
  }
  // The highlight: one wedge shape, rotated to the selected wedge.
  highlight = el('g', { class: 'hl' }, svg);
  const [h0, h1] = wedgeSpan(0, count, 3, (r0 + r1) / 2);
  el('path', { class: 'hl-glow', d: sectorPath(r0 - 1, r1 + 3, h0 - 1.5, h1 + 1.5, 10) }, highlight);
  el('path', { class: 'hl-fill', d: sectorPath(r0 + 3, r1 - 4, h0, h1, 7), fill: 'url(#hl)' }, highlight);
  el('path', { class: 'hl-gloss', d: sectorPath(r1 - 16, r1 - 5, h0 + 1, h1 - 1, 5) }, highlight);
  // Rims: outer and inner hairlines.
  el('circle', { class: 'rim', r: r1 - 0.5, stroke: 'url(#rim)' }, svg);
  // Items.
  items = [];
  const withLabel = s.labels !== false;
  const iconSize = s.compact ? 19 : 22;
  for (let i = 0; i < count; i++) {
    const w = s.wedges[i]!;
    const pos = itemPosition(i, count, r0, r1, withLabel);
    const g = el('g', { class: w.off ? 'item off' : 'item', 'data-id': w.id }, svg);
    const ig = el('g', { class: 'icon', transform: `translate(${pos.icon.x - iconSize / 2} ${pos.icon.y - iconSize / 2}) scale(${iconSize / 24})` }, g);
    for (const d of iconPaths(w.icon)) el('path', { d }, ig);
    if (withLabel) {
      const t = el('text', { class: 'label', x: pos.label.x.toFixed(1), y: pos.label.y.toFixed(1) }, g);
      t.textContent = w.label;
    }
    items.push(g);
  }
  // The hub: a raised glass disc, a glow and the Fold mark (branding/icon-fold-flat.svg geometry).
  const hub = el('g', { class: 'hub' }, svg);
  el('circle', { class: 'hub-glow', r: s.inner + 18, fill: 'url(#glow)' }, hub);
  el('circle', { class: 'hub-body', r: s.inner }, hub);
  el('circle', { class: 'hub-sheen', r: s.inner, fill: 'url(#sheen)' }, hub);
  // Over the hub's glass, under its rim and the mark: the beam, the rim arc's glow, the arc.
  link = el('g', { class: 'link' }, hub);
  el('path', { class: 'link-beam', d: shape.beam, fill: 'url(#link)' }, link);
  el('path', { class: 'link-glow', d: shape.arc }, link);
  el('path', { class: 'link-arc', d: shape.arc }, link);
  el('circle', { class: 'hub-rim', r: s.inner - 0.5, stroke: 'url(#rim)' }, hub);
  const mark = s.compact ? 26 : 30;
  fold = el('g', { class: 'fold', transform: `translate(${-mark / 2} ${-mark / 2}) scale(${mark / 502.33}) translate(-260.84 -272.84)` }, hub);
  el('path', { class: 'fold-back', d: 'M604 340L728 340L584.84 682.1L522.84 533.94Z' }, fold);
  el('path', { class: 'fold-front', d: 'M296 340L420 340L574 708L450 708Z' }, fold);
  hubLabel = el('text', { class: 'hub-label', x: 0, y: 4 }, hub);
  return div;
}

/** Labels too wide for their wedge get a smaller font (never touching the wedge's sides). */
function fitLabels(s: WheelState): void {
  const count = s.wedges.length;
  const mid = (s.inner + s.outer) / 2;
  const room = Math.min(2 * Math.PI * mid / Math.max(count, 2) - 14, (s.outer - s.inner) * 1.1);
  for (const g of items) {
    const t = g.querySelector('text');
    if (!t) continue;
    const w = t.getComputedTextLength();
    if (w > room) t.style.fontSize = `${Math.max(8.5, (parseFloat(getComputedStyle(t).fontSize) * room) / w).toFixed(2)}px`;
  }
}

function setSelected(i: number, instant = false): void {
  if (!state || !highlight) return;
  const count = state.wedges.length;
  const next = i >= 0 && i < count && !state.wedges[i]!.off ? i : -1;
  if (next === selected && !instant) return;
  if (next >= 0) {
    const target = wedgeCenter(next, count);
    // From nothing: appear in place (no spin from the last wedge).
    const jump = selected < 0 || instant;
    rotation = jump ? target : nearestRotation(rotation, target);
    for (const g of [highlight, link]) {
      if (!g) continue;
      g.classList.toggle('jump', jump);
      g.style.transform = `rotate(${rotation}deg)`;
    }
    if (jump) void highlight.getBoundingClientRect();
    highlight.classList.remove('jump');
    link?.classList.remove('jump');
  }
  highlight.classList.toggle('on', next >= 0);
  link?.classList.toggle('on', next >= 0);
  // Tests and tools: which wedge is lit (the DOM is the page's only state).
  host.dataset.selected = String(next);
  items.forEach((g, k) => g.classList.toggle('on', k === next));
  selected = next;
  if (hubLabel) {
    const showLabel = state.labels === false && next >= 0;
    hubLabel.textContent = showLabel ? state.wedges[next]!.label : '';
    hubLabel.classList.toggle('on', showLabel);
    fold?.classList.toggle('dim', showLabel);
  }
}

function measure(t: number): void {
  if (!measuring) return;
  if (lastFrame) frames.push(t - lastFrame);
  lastFrame = t;
  requestAnimationFrame(measure);
}

function open(s: WheelState): void {
  if (!s || !Array.isArray(s.wedges) || s.wedges.length < 1) return;
  const seq = ++openSeq;
  closing = 0;
  state = s;
  selected = -1;
  applyLook(s);
  root.toggleAttribute('data-click', !!s.click);
  ring = build(s);
  host.replaceChildren(ring);
  if (s.labels !== false) fitLabels(s);
  setSelected(typeof s.selected === 'number' ? s.selected : -1, true);
  void ring.getBoundingClientRect();
  ring.classList.add('open');
  const started = performance.now();
  requestAnimationFrame(() => {
    if (seq === openSeq) log(`shown ${Math.round(performance.now() - started)}`);
  });
  frames = [];
  lastFrame = 0;
  measuring = !!s.perf;
  if (measuring) requestAnimationFrame(measure);
}

function replace(s: WheelState): void {
  // A second ring in place of the first (e.g. the devices of "Send"): the same entrance, a little smaller.
  open(s);
  ring?.classList.add('swap');
}

function report(): void {
  if (!measuring) return;
  measuring = false;
  if (!frames.length) return;
  const sorted = [...frames].sort((a, b) => a - b);
  const avg = frames.reduce((a, b) => a + b, 0) / frames.length;
  const p95 = sorted[Math.min(sorted.length - 1, Math.floor(sorted.length * 0.95))]!;
  const dropped = frames.filter((d) => d > 25).length;
  log(`frames n=${frames.length} avg=${avg.toFixed(1)} p95=${p95.toFixed(1)} max=${sorted[sorted.length - 1]!.toFixed(1)} over25=${dropped}`);
}

function close(chosen = -1): void {
  if (!ring || closing) return;
  const seq = openSeq;
  const r = ring;
  closing = seq;
  report();
  if (chosen >= 0 && chosen < items.length) {
    setSelected(chosen);
    items[chosen]!.classList.add('chosen');
    highlight?.classList.add('chosen');
    link?.classList.add('chosen');
  }
  // A short beat on the chosen wedge, then the fade.
  const reduced = matchMedia('(prefers-reduced-motion: reduce)').matches;
  const delay = chosen >= 0 && !reduced ? 70 : 0;
  setTimeout(() => {
    if (seq !== openSeq) return;
    r.classList.add('closing');
    let done = false;
    const finish = () => {
      if (done || seq !== openSeq) return;
      done = true;
      host.replaceChildren();
      ring = null;
      state = null;
      delete host.dataset.selected;
      log('closed');
    };
    r.addEventListener('animationend', finish, { once: true });
    setTimeout(finish, 260);
  }, delay);
}

declare global {
  interface Window {
    veyraWheel: {
      open: (s: WheelState) => void;
      select: (i: number) => void;
      close: (chosen?: number) => void;
      replace: (s: WheelState) => void;
    };
  }
}

window.veyraWheel = { open, select: (i) => setSelected(i), close, replace };
// Fonts first: the first opening must not lay its labels out in a fallback font.
void document.fonts.ready.then(() => log('ready'));

// `npm run dev`: veyra://wheel/ is drawn by the browser; this shows a sample ring (src/pages/wheel/demo.ts).
if (import.meta.env.DEV && location.search.includes('demo')) void import('./demo').then((m) => m.runDemo(open as never, setSelected));
