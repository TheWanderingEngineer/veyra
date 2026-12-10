// Arranging the Dashboard grid (WRK-005): moves, resizes and the float-up that keeps it free of holes and overlaps.
// Edit mode only (a lazy chunk loaded when Edit is pressed). A move or resize puts the box where asked and pushes
// the boxes it covers down, then the others float up as far as they can (the box put stays where it was put), so
// the grid never overlaps and nothing jumps when the drag ends.
// Pure (unit tested in tests/dashboard.test.mjs).
import { collides, COLS, MAX_ROWS, type Box, type Limits, type Metrics } from './grid';

const byPosition = (a: Box, b: Box) => a.y - b.y || a.x - b.x;

/** |b| kept inside |cols| columns and |limits| (whole numbers, at least 1x1). */
export function clampBox(b: Box, cols = COLS, limits?: Partial<Limits>): Box {
  const minW = Math.min(cols, Math.max(1, limits?.minW ?? 1));
  const maxW = Math.min(cols, Math.max(minW, limits?.maxW ?? cols));
  const minH = Math.max(1, limits?.minH ?? 1);
  const maxH = Math.max(minH, limits?.maxH ?? 24);
  const int = (v: number, d: number) => (Number.isFinite(v) ? Math.round(v) : d);
  const w = Math.min(maxW, Math.max(minW, int(b.w, minW)));
  const h = Math.min(maxH, Math.max(minH, int(b.h, minH)));
  const x = Math.min(cols - w, Math.max(0, int(b.x, 0)));
  const y = Math.min(MAX_ROWS, Math.max(0, int(b.y, 0)));
  return { id: b.id, x, y, w, h };
}

/** Floats every box up as far as it goes, in reading order; |pinned| (the box being dragged) stays put. */
export function compact(boxes: readonly Box[], pinned?: string): Box[] {
  const placed: Box[] = [];
  const fixed = pinned ? boxes.find((b) => b.id === pinned) : undefined;
  if (fixed) placed.push({ ...fixed });
  for (const b of [...boxes].sort(byPosition)) {
    if (b.id === pinned) continue;
    const c = { ...b };
    while (c.y > 0 && !placed.some((p) => collides({ ...c, y: c.y - 1 }, p))) c.y--;
    // A box that ended up under the pinned one (or another) goes below it.
    while (placed.some((p) => collides(c, p))) c.y++;
    placed.push(c);
  }
  const order = new Map(boxes.map((b, i) => [b.id, i]));
  return placed.sort((a, b) => order.get(a.id)! - order.get(b.id)!);
}

/** Pushes every box that overlaps |moved| (and in turn the ones those overlap) down below it. */
function pushDown(boxes: Box[], moved: Box): void {
  const queue = [moved];
  while (queue.length) {
    const m = queue.shift()!;
    for (const b of boxes) {
      if (b.id === m.id || b.id === moved.id || !collides(b, m)) continue;
      b.y = m.y + m.h;
      queue.push(b);
    }
  }
}

/**
 * The layout with box |id| at (x, y) (clamped), the others out of its way and floated up. A box it lands on takes
 * its old place when it fits there (two widgets swap), or moves above it when it was dragged down; otherwise it is
 * pushed down.
 */
export function moveBox(boxes: readonly Box[], id: string, x: number, y: number, cols = COLS): Box[] {
  const out = boxes.map((b) => ({ ...b }));
  const target = out.find((b) => b.id === id);
  if (!target) return out;
  const from = { ...target };
  Object.assign(target, clampBox({ ...target, x, y }, cols, { minW: target.w, maxW: target.w, minH: target.h, maxH: target.h }));
  if (target.x === from.x && target.y === from.y) return out;
  const free = (c: Box) => c.x >= 0 && c.y >= 0 && c.x + c.w <= cols && !out.some((o) => collides(c, o));
  for (const b of out) {
    if (!collides(b, target)) continue;
    const swap = { ...b, x: from.x, y: from.y };
    const above = { ...b, y: target.y - b.h };
    if (free(swap)) Object.assign(b, swap);
    else if (target.y > from.y && free(above)) Object.assign(b, above);
  }
  pushDown(out, target);
  return compact(out, id);
}

/** The layout with box |id| resized to w x h (within |limits| and the grid), the others out of its way. */
export function resizeBox(boxes: readonly Box[], id: string, w: number, h: number, limits?: Partial<Limits>, cols = COLS): Box[] {
  const out = boxes.map((b) => ({ ...b }));
  const target = out.find((b) => b.id === id);
  if (!target) return out;
  const maxW = Math.min(limits?.maxW ?? cols, cols - target.x);
  Object.assign(target, clampBox({ ...target, w, h }, cols, { ...limits, maxW: Math.max(limits?.minW ?? 1, maxW) }));
  pushDown(out, target);
  return compact(out, id);
}

/** Grid cells for a pixel offset (a drag): the nearest whole cell. */
export const snapX = (px: number, m: Metrics): number => Math.round(px / (m.colW + m.gap));
export const snapY = (px: number, m: Metrics): number => Math.round(px / (m.rowH + m.gap));
/** Grid size for a pixel size (a resize): the nearest whole number of cells. */
export const spanW = (px: number, m: Metrics): number => Math.max(1, Math.round((px + m.gap) / (m.colW + m.gap)));
export const spanH = (px: number, m: Metrics): number => Math.max(1, Math.round((px + m.gap) / (m.rowH + m.gap)));

/** Whether two layouts put every box in the same place. */
export function sameLayout(a: readonly Box[], b: readonly Box[]): boolean {
  if (a.length !== b.length) return false;
  const m = new Map(b.map((x) => [x.id, x]));
  return a.every((x) => {
    const y = m.get(x.id);
    return !!y && y.x === x.x && y.y === x.y && y.w === x.w && y.h === x.h;
  });
}

/** True if no two boxes overlap and every box is inside the grid. */
export function isValid(boxes: readonly Box[], cols = COLS): boolean {
  return boxes.every((b, i) => b.x >= 0 && b.y >= 0 && b.w >= 1 && b.h >= 1 && b.x + b.w <= cols && !boxes.slice(i + 1).some((o) => collides(b, o)));
}

// ---------------------------------------------------------------- drags and keys (Grid.svelte)

export interface Dragged {
  id: string;
  mode: 'move' | 'resize';
  /** The layout when the drag started. */
  origin: Box[];
  /** The dragged box when the drag started. */
  box: Box;
}

/** The layout while |d| is dragged by (dx, dy) px (dx along the reading direction). */
export function dragLayout(d: Dragged, dx: number, dy: number, m: Metrics, cols: number, limits: Partial<Limits>): Box[] {
  if (d.mode === 'move') return moveBox(d.origin, d.id, d.box.x + snapX(dx, m), d.box.y + snapY(dy, m), cols);
  const w = d.box.w * m.colW + (d.box.w - 1) * m.gap;
  const h = d.box.h * m.rowH + (d.box.h - 1) * m.gap;
  return resizeBox(d.origin, d.id, spanW(w + dx, m), spanH(h + dy, m), limits, cols);
}

const STEPS: Record<string, [number, number]> = { ArrowLeft: [-1, 0], ArrowRight: [1, 0], ArrowUp: [0, -1], ArrowDown: [0, 1] };

/**
 * The layout after an arrow key on box |id|: moves one cell, or with Shift grows / shrinks one cell (right-to-left
 * pages: the left arrow goes toward the end). null for other keys.
 */
export function keyLayout(boxes: readonly Box[], id: string, key: string, shift: boolean, rtl: boolean, limits: Partial<Limits>, cols: number): Box[] | null {
  const step = STEPS[key];
  const b = boxes.find((x) => x.id === id);
  if (!step || !b) return null;
  const x = rtl ? -step[0] : step[0];
  return shift ? resizeBox(boxes, id, b.w + x, b.h + step[1], limits, cols) : moveBox(boxes, id, b.x + x, b.y + step[1], cols);
}

/**
 * |next| with the others floated up, and what to announce; null when it is the layout |before|. The box moved stays
 * where it was put (where the drag's outline showed it), so it can also go down into free space.
 */
export function settle(next: readonly Box[], before: readonly Box[], id: string, mode: 'move' | 'resize'): { layout: Box[]; text: string } | null {
  const layout = compact(next, id);
  if (sameLayout(layout, before)) return null;
  const b = layout.find((x) => x.id === id)!;
  return { layout, text: mode === 'move' ? `Column ${b.x + 1}, row ${b.y + 1}` : `${b.w} by ${b.h}` };
}

/**
 * A key on a focused card in edit mode (Grid.svelte): arrows move it (Shift: resize; not on a narrow window),
 * Delete or Backspace remove it, Enter opens its settings (|known| kinds). Prevents the key's default when it acts.
 */
export function cardKey(
  e: KeyboardEvent,
  boxes: readonly Box[],
  id: string,
  narrow: boolean,
  rtl: boolean,
  limits: Partial<Limits>,
  cols: number,
  known: boolean,
): { layout: Box[]; text: string } | 'remove' | 'settings' | null {
  const next = narrow ? null : keyLayout(boxes, id, e.key, e.shiftKey, rtl, limits, cols);
  const k = e.key;
  const act = next ? settle(next, boxes, id, e.shiftKey ? 'resize' : 'move') : k === 'Delete' || k === 'Backspace' ? 'remove' : k === 'Enter' && known ? 'settings' : null;
  if (next || act) e.preventDefault();
  return act;
}
