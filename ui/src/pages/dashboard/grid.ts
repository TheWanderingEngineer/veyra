// Grid layout of the Dashboard (WRK-005): boxes on a 12-column grid of fixed-height rows, placed in pixels, and the
// narrow-page reflow. Moves and resizes: arrange.ts (edit mode, lazy). Pure functions (no DOM; unit tested in
// tests/dashboard.test.mjs).

export interface Box {
  id: string;
  x: number;
  y: number;
  w: number;
  h: number;
}
export interface Limits {
  minW: number;
  minH: number;
  maxW: number;
  maxH: number;
}

export const COLS = 12;
export const MAX_ROWS = 400;

export const collides = (a: Box, b: Box): boolean =>
  a.id !== b.id && a.x < b.x + b.w && b.x < a.x + a.w && a.y < b.y + b.h && b.y < a.y + a.h;

const byPosition = (a: Box, b: Box) => a.y - b.y || a.x - b.x;

/** The first free place (top to bottom, then start to end) for a w x h box. */
export function findSpot(boxes: readonly Box[], w: number, h: number, cols = COLS): { x: number; y: number } {
  const ww = Math.min(cols, Math.max(1, w));
  for (let y = 0; y <= MAX_ROWS; y++) {
    for (let x = 0; x + ww <= cols; x++) {
      const probe = { id: '\u0000', x, y, w: ww, h };
      if (!boxes.some((b) => collides(probe, b))) return { x, y };
    }
  }
  return { x: 0, y: bottom(boxes) };
}

/** The first row below every box. */
export const bottom = (boxes: readonly Box[]): number => boxes.reduce((m, b) => Math.max(m, b.y + b.h), 0);

/**
 * The layout for a narrow page (fewer columns): the boxes in reading order, each as wide as the page allows (at
 * most |cols|, at least half of it), packed. The stored 12-column layout is not changed.
 */
export function reflow(boxes: readonly Box[], cols: number): Box[] {
  if (cols >= COLS) return boxes.map((b) => ({ ...b }));
  const out: Box[] = [];
  for (const b of [...boxes].sort(byPosition)) {
    const w = Math.min(cols, Math.max(Math.ceil(cols / 2), Math.round((b.w * cols) / COLS)));
    const spot = findSpot(out, w, b.h, cols);
    out.push({ id: b.id, x: spot.x, y: spot.y, w, h: b.h });
  }
  const order = new Map(boxes.map((b, i) => [b.id, i]));
  return out.sort((a, b) => order.get(a.id)! - order.get(b.id)!);
}

/** How many columns a page |width| px wide shows: 12 from 720 px, 6 from 440 px, else 2 (stacked). */
export const columnsFor = (width: number): number => (width >= 720 ? COLS : width >= 440 ? 6 : 2);

export interface Metrics {
  colW: number;
  rowH: number;
  gap: number;
}

/** Pixel geometry of a grid |width| px wide. */
export function metrics(width: number, cols: number, rowH = 72, gap = 14): Metrics {
  return { colW: Math.max(1, (width - gap * (cols - 1)) / cols), rowH, gap };
}

export function toPixels(b: Box, m: Metrics): { left: number; top: number; width: number; height: number } {
  return {
    left: b.x * (m.colW + m.gap),
    top: b.y * (m.rowH + m.gap),
    width: b.w * m.colW + (b.w - 1) * m.gap,
    height: b.h * m.rowH + (b.h - 1) * m.gap,
  };
}

