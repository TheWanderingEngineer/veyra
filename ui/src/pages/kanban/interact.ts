// Board interactions (a lazy chunk, loaded when the page is idle: the page budget): pointer drag and drop of cards
// and columns, and the keyboard (arrows move the focus, Shift+arrows move the card, Enter / F2 / Delete). Not
// Alt+arrows: Alt+Left / Right are the browser's Back / Forward and never reach the page on Windows.
//
// Cards: the pressed card lifts into a ghost that follows the pointer; a slot of its height opens where it would land
// (the column under the pointer, between the midpoints of the other cards there) and the other cards glide aside
// (FLIP, ./fx.ts). On release the ghost springs into the slot, then the real card takes its place. Escape puts it
// back. Columns: the same along the row, from the column's header.
import { tick } from 'svelte';
import * as B from './board';
import * as O from './ops';
import { capture, ease, play, reduced } from './fx';
import { gesture } from './gesture';

export type Drag = { kind: 'card' | 'col'; id: string; col: string; slot: number; h: number; w: number };

export interface Host {
  readonly board: B.Board;
  drag: Drag | null;
  readonly editing: string | null;
  readonly renaming: string | null;
  readonly root: HTMLElement | undefined;
  shownOf(c: B.Column): string[];
  commit(next: B.Board): void;
  glide(change: () => void): Promise<void>;
  focusCard(id: string): void;
  say(text: string): void;
  details(id: string): void;
  edit(id: string): void;
  archive(id: string): void;
  prio(id: string, prio: number): void;
  menu(id: string): void;
  toggle(id: string): void;
  compose(colId: string): void;
}

// ------------------------------------------------------------------ pointer

/** Scrolls `el` when the pointer is near its sides, faster closer to the edge. */
function edgeScroll(el: HTMLElement, x: number, y: number, axis: 'x' | 'y', edge = 56): void {
  const r = el.getBoundingClientRect();
  const [p, lo, hi] = axis === 'x' ? [x, r.left, r.right] : [y, r.top, r.bottom];
  const speed = (d: number) => Math.ceil(((edge - d) / edge) * 18);
  let d = 0;
  if (p < lo + edge && p > lo - 40) d = -speed(Math.max(0, p - lo));
  else if (p > hi - edge && p < hi + 40) d = speed(Math.max(0, hi - p));
  if (d && axis === 'x') el.scrollLeft += d;
  else if (d) el.scrollTop += d;
}

let settling = false;

export function pointerDown(h: Host, e: PointerEvent): void {
  if (e.button !== 0 || settling || h.drag) return;
  const t = e.target as HTMLElement;
  if (t.closest('button, input, textarea, a, .composer, .cl')) return;
  const card = t.closest<HTMLElement>('.kc[data-id]');
  if (card && card.dataset.id !== h.editing) return dragCard(h, e, card);
  const head = t.closest<HTMLElement>('.col-head');
  if (head && !h.renaming) dragColumn(h, e, head.closest<HTMLElement>('.col')!);
}

function makeGhost(h: Host, el: HTMLElement, r: DOMRect, extra = ''): HTMLElement {
  const g = el.cloneNode(true) as HTMLElement;
  g.removeAttribute('data-id');
  g.removeAttribute('data-col');
  g.classList.add('kb-ghost');
  if (extra) g.classList.add(extra);
  g.setAttribute('aria-hidden', 'true');
  Object.assign(g.style, { left: `${r.left}px`, top: `${r.top}px`, width: `${r.width}px`, height: `${r.height}px` });
  document.body.append(g);
  document.documentElement.classList.add('grabbing');
  // Nothing under the pointer reacts while it drags (no hover restyles on the way).
  h.root?.classList.add('dragging');
  requestAnimationFrame(() => g.classList.add('lifted'));
  return g;
}

/** Lands the ghost on the slot, then puts the real thing there. */
async function settle(h: Host, g: HTMLElement, r: DOMRect, land: () => void): Promise<void> {
  settling = true;
  const to = h.root?.querySelector('.ph, .col-ph')?.getBoundingClientRect();
  if (to && !reduced()) {
    g.classList.remove('lifted');
    const a = g.animate([{ translate: g.style.translate || '0 0' }, { translate: `${to.left - r.left}px ${to.top - r.top}px` }], {
      duration: 220,
      easing: ease('spring'),
      fill: 'forwards',
    });
    // Animations wait while the tab is hidden: never longer than the landing itself.
    await Promise.race([a.finished.catch(() => {}), new Promise((r) => setTimeout(r, 260))]);
  }
  land();
  h.drag = null;
  await tick();
  g.remove();
  document.documentElement.classList.remove('grabbing');
  h.root?.classList.remove('dragging');
  settling = false;
}

function dragCard(h: Host, e: PointerEvent, el: HTMLElement): void {
  const id = el.dataset.id!;
  const r = el.getBoundingClientRect();
  const ox = e.clientX - r.left;
  const oy = e.clientY - r.top;
  let g: HTMLElement | null = null;
  let home: { col: string; slot: number } | null = null;
  let busy = false;
  gesture(e, {
    start() {
      const at = B.locate(h.board, id);
      if (!at) return;
      const col = h.board.columns[at.col]!;
      home = { col: col.id, slot: h.shownOf(col).indexOf(id) };
      g = makeGhost(h, el, r);
      h.drag = { kind: 'card', id, col: col.id, slot: home.slot, h: r.height, w: r.width };
      h.say('Picked up. Drop it in its new place, or press Escape.');
    },
    move(x, y) {
      const root = h.root;
      if (!g || !h.drag || !root) return;
      g.style.translate = `${x - ox - r.left}px ${y - oy - r.top}px`;
      edgeScroll(root, x, y, 'x');
      const t = busy ? null : cardTarget(root, x, y);
      if (t && (t.col !== h.drag.col || t.slot !== h.drag.slot)) {
        busy = true;
        // Only the cards of the columns it leaves and enters move: measure those, not the whole board.
        const sel = [...new Set([h.drag.col, t.col])].map((c) => `.col[data-col="${c}"] .kc`).join(',');
        const before = capture(root, sel, 'id');
        h.drag = { ...h.drag, ...t };
        void tick().then(() => {
          play(root, sel, 'id', before, 200);
          busy = false;
        });
      }
    },
    end(cancelled) {
      if (!g || !h.drag || !home) return;
      if (cancelled) h.drag = { ...h.drag, ...home };
      const d = h.drag;
      void tick()
        .then(() =>
          settle(h, g!, r, () => {
            const col = h.board.columns.find((c) => c.id === d.col);
            if (!col) return;
            h.commit(O.moveCard(h.board, id, col.id, O.fullIndex(col.cards, h.shownOf(col), d.slot, id)));
            h.say(cancelled ? 'Move cancelled' : `Moved to ${col.title || 'column'}`);
          }),
        )
        .then(() => h.focusCard(id));
    },
  });
}

/** The column under the pointer and the slot among its other cards (layout positions: glides are ignored). */
function cardTarget(root: HTMLElement, x: number, y: number): { col: string; slot: number } | null {
  const cols = [...root.querySelectorAll<HTMLElement>('.col[data-col]:not(.collapsed)')];
  const i = O.columnAt(
    cols.map((c) => {
      const b = c.getBoundingClientRect();
      return [b.left, b.right] as const;
    }),
    x,
  );
  if (i < 0) return null;
  const list = cols[i]!.querySelector<HTMLElement>('.cards');
  if (!list) return null;
  edgeScroll(list, x, y, 'y', 40);
  const top = list.getBoundingClientRect().top - list.scrollTop;
  const mids = [...list.querySelectorAll<HTMLElement>(':scope > .kc')].map((c) => top + c.offsetTop + c.offsetHeight / 2);
  return { col: cols[i]!.dataset.col!, slot: O.dropIndex(mids, y) };
}

function dragColumn(h: Host, e: PointerEvent, el: HTMLElement): void {
  const id = el.dataset.col!;
  const r = el.getBoundingClientRect();
  const ox = e.clientX - r.left;
  let g: HTMLElement | null = null;
  let home = 0;
  gesture(e, {
    start() {
      home = h.board.columns.findIndex((c) => c.id === id);
      g = makeGhost(h, el, r, 'col-ghost');
      h.drag = { kind: 'col', id, col: '', slot: home, h: r.height, w: r.width };
    },
    move(x, y) {
      const root = h.root;
      if (!g || !h.drag || !root) return;
      g.style.translate = `${x - ox - r.left}px 0`;
      edgeScroll(root, x, y, 'x');
      const left = root.getBoundingClientRect().left - root.scrollLeft;
      const mids = [...root.querySelectorAll<HTMLElement>('.col[data-col]')].map((c) => left + c.offsetLeft + c.offsetWidth / 2);
      const slot = O.dropIndex(mids, x);
      if (slot !== h.drag.slot) {
        const before = capture(root, '.col', 'col');
        h.drag = { ...h.drag, slot };
        void tick().then(() => play(root, '.col', 'col', before, 220));
      }
    },
    end(cancelled) {
      if (!g || !h.drag) return;
      if (cancelled) h.drag = { ...h.drag, slot: home };
      const slot = h.drag.slot;
      void tick().then(() => settle(h, g!, r, () => h.commit(O.moveColumn(h.board, id, slot))));
    },
  });
}

/** Runs a change and glides every card and column that moved because of it. */
export async function glide(root: HTMLElement, change: () => void): Promise<void> {
  const cards = capture(root, '.kc', 'id');
  const cols = capture(root, '.col', 'col');
  change();
  await tick();
  play(root, '.kc', 'id', cards);
  play(root, '.col', 'col', cols);
}

// ------------------------------------------------------------------ keyboard

const ARROWS: Record<string, [number, number]> = { ArrowUp: [0, -1], ArrowDown: [0, 1], ArrowLeft: [-1, 0], ArrowRight: [1, 0] };

/** Keys on a focused card. Returns true when handled. */
export function cardKey(h: Host, e: KeyboardEvent, id: string): boolean {
  const a = ARROWS[e.key];
  if (a) {
    if (e.shiftKey || e.altKey) void moveBy(h, id, a[0], a[1]);
    else focusNear(h, id, a[0], a[1]);
  } else if (e.ctrlKey || e.metaKey || e.altKey) return false;
  else if (e.key === 'Enter' || e.key === ' ') h.details(id);
  else if (e.key === 'F2') h.edit(id);
  else if (e.key === 'Delete' || e.key === 'Backspace') h.archive(id);
  else if (/^[0-4]$/.test(e.key)) h.prio(id, Number(e.key));
  else if (e.key === 'm' || e.key === 'M' || e.key === 'ContextMenu' || (e.key === 'F10' && e.shiftKey)) h.menu(id);
  else if (e.key === 'c' || e.key === 'C') h.toggle(id);
  else if (e.key === 'n' || e.key === 'N') {
    const col = h.board.columns.find((c) => c.cards.includes(id));
    if (col) h.compose(col.id);
  } else return false;
  return true;
}

/** The next card up / down, or the nearest one in the next open column left / right. */
function focusNear(h: Host, id: string, dx: number, dy: number) {
  const cols = h.board.columns.filter((c) => !c.collapsed);
  const ci = cols.findIndex((c) => c.cards.includes(id));
  if (ci < 0) return;
  const i = h.shownOf(cols[ci]!).indexOf(id);
  let target: string | undefined;
  if (dy) target = h.shownOf(cols[ci]!)[i + dy];
  else
    for (let c = ci + dx; c >= 0 && c < cols.length && !target; c += dx) {
      const other = h.shownOf(cols[c]!);
      target = other[Math.min(i, other.length - 1)];
    }
  if (target) h.focusCard(target);
}

/** Shift+arrows (or Alt+Up / Down): one place up / down, or to the next open column at the same height. */
async function moveBy(h: Host, id: string, dx: number, dy: number) {
  const cols = h.board.columns.filter((c) => !c.collapsed);
  const ci = cols.findIndex((c) => c.cards.includes(id));
  if (ci < 0) return;
  const col = cols[ci]!;
  const shown = h.shownOf(col);
  const i = shown.indexOf(id);
  let dest = col;
  let slot = i + dy;
  if (dx) {
    if (!cols[ci + dx]) return;
    dest = cols[ci + dx]!;
    slot = Math.min(i, h.shownOf(dest).length);
  } else if (slot < 0 || slot >= shown.length) return;
  const to = O.fullIndex(dest.cards, h.shownOf(dest), slot, id);
  await h.glide(() => h.commit(O.moveCard(h.board, id, dest.id, to)));
  h.focusCard(id);
  const now = h.board.columns.find((c) => c.id === dest.id)!;
  h.say(`${now.title || 'Column'}, position ${slot + 1} of ${h.shownOf(now).length}`);
}
