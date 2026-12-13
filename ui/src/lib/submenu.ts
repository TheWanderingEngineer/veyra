// Submenus of Veyra's own menus (UI-052): an item with a "›" (the sidebar's "New" menu: Recent, Recently deleted;
// the tab menu: Add to group, Send to device, Close after) shows its list as a flyout menu next to the menu, the way
// macOS and Windows menus do. One behaviour for every such menu (this file, pure and unit tested in
// ui/tests/submenu.test.mjs) and one look (components/menu/Flyout.svelte):
//  - hover: the flyout opens once the pointer rests on its item for OPEN_DELAY_MS, so passing over the item on the
//    way to another one opens nothing; resting on another item closes it (and opens that one's, if it has one);
//  - the safe triangle: on the way from the item to the flyout the pointer may cross other items. While it stays in
//    the triangle between the point where it left the item and the flyout's near edge, they do not take over; if it
//    rests there for GRACE_MS (it was not heading for the flyout after all), the item under it does;
//  - click and keys: a click, Enter, Space or Right opens it at once (the keys move the focus into it); Left or Esc
//    closes it and the focus goes back to its item; Up / Down in the menu close it;
//  - leaving the menu (to the page, to nothing) keeps an open flyout, as native menus do;
//  - placement (placeFlyout): beside the menu, to the right, its first item level with its own item; to the left where
//    the right has no room. Where neither side has room (the sidebar at its usual width is narrower than two menus) it
//    hangs right under its item, flush with the view's right edge and narrower than the menu, so the item stays
//    readable and the start of every other row (icon, first letters) stays in sight to point at; above the item when
//    there is no room under it. Always inside the view, scrolling when taller than it.
// Menus live in the sidebar's own document (they cannot cover the page: tabs are native windows), so the view here is
// the sidebar's.

export const OPEN_DELAY_MS = 180;
export const GRACE_MS = 320;

export interface Point {
  x: number;
  y: number;
}

export interface Rect {
  left: number;
  top: number;
  right: number;
  bottom: number;
}

const cross = (a: Point, b: Point, p: Point) => (b.x - a.x) * (p.y - a.y) - (b.y - a.y) * (p.x - a.x);

/** True if |p| is inside the triangle |a| |b| |c| (or on its edges). */
export function inTriangle(p: Point, a: Point, b: Point, c: Point): boolean {
  const d1 = cross(a, b, p);
  const d2 = cross(b, c, p);
  const d3 = cross(c, a, p);
  const neg = d1 < 0 || d2 < 0 || d3 < 0;
  const pos = d1 > 0 || d2 > 0 || d3 > 0;
  return !(neg && pos);
}

/**
 * True if the pointer at |p|, having left its item at |from|, is on its way to the flyout |sub|: inside the triangle
 * from |from| (moved back a little, so a pointer still on the start point counts) to the flyout's near edge (a few
 * pixels taller than the flyout). False when |from| is above or below the flyout (an overlapping one: no way to aim).
 */
export function aiming(from: Point, p: Point, sub: Rect, slack = 6): boolean {
  let edge: number;
  if (from.x <= sub.left) edge = sub.left;
  else if (from.x >= sub.right) edge = sub.right;
  else return false;
  const back = edge > from.x ? -2 : 2;
  return inTriangle(p, { x: from.x + back, y: from.y }, { x: edge, y: sub.top - slack }, { x: edge, y: sub.bottom + slack });
}

export interface Placement {
  x: number;
  y: number;
  side: 'right' | 'left' | 'over';
  /** The most the flyout may be tall (it scrolls past that). */
  maxHeight: number;
  /** "over": the most it may be wide (the start of the menu's rows stays in sight). */
  maxWidth?: number;
}

/**
 * Where a flyout of |size| goes for the item |item| of the menu |menu|, inside a view of |view| (all in the same
 * coordinates). |overlap|: how far it tucks over the menu's edge; |inset|: the flyout's padding and border, so its
 * first item lines up with its own item; |keep|: how much of the menu's rows an overlapping flyout leaves in sight;
 * |minWidth|: an overlapping flyout is never made narrower than this.
 */
export function placeFlyout(
  item: Rect,
  menu: Rect,
  size: { width: number; height: number },
  view: { width: number; height: number },
  {
    margin = 4,
    overlap = 3,
    inset = 5,
    keep = 56,
    minWidth = 160,
  }: { margin?: number; overlap?: number; inset?: number; keep?: number; minWidth?: number } = {},
): Placement {
  const maxHeight = Math.max(0, view.height - 2 * margin);
  const h = Math.min(size.height, maxHeight);
  const bottom = view.height - margin;
  if (menu.right - overlap + size.width <= view.width - margin || menu.left + overlap - size.width >= margin) {
    const right = menu.right - overlap + size.width <= view.width - margin;
    const x = right ? menu.right - overlap : menu.left + overlap - size.width;
    let y = item.top - inset;
    if (y + h > bottom) y = bottom - h;
    y = Math.max(margin, y);
    return { x: Math.round(x), y: Math.round(y), side: right ? 'right' : 'left', maxHeight };
  }
  // Over the menu: under its item, flush right, leaving the start of the rows in sight.
  const maxWidth = Math.max(Math.min(minWidth, view.width - 2 * margin), view.width - margin - (menu.left + keep));
  const w = Math.min(size.width, maxWidth);
  const x = Math.max(margin, view.width - margin - w);
  let y = item.bottom - 2;
  if (y + h > bottom) {
    const above = item.top + 2 - h;
    y = above >= margin ? above : bottom - h;
  }
  y = Math.max(margin, y);
  return { x: Math.round(x), y: Math.round(y), side: 'over', maxHeight, maxWidth: Math.round(maxWidth) };
}

export interface Timers {
  set: (fn: () => void, ms: number) => unknown;
  clear: (id: unknown) => void;
}
const realTimers: Timers = {
  set: (fn, ms) => setTimeout(fn, ms),
  clear: (id) => clearTimeout(id as ReturnType<typeof setTimeout>),
};

export type OpenedBy = 'hover' | 'click' | 'key';

export interface IntentOptions {
  /** A flyout opened (|i|: its item's index). Also called for a click or key on the item whose flyout is open. */
  onOpen: (i: number, by: OpenedBy) => void;
  /** The open flyout closed. */
  onClose: () => void;
  /** Where the open flyout is (null while it is not laid out). */
  subRect: () => Rect | null;
  timers?: Timers;
  openDelay?: number;
  grace?: number;
}

/**
 * The hover intent of one menu: which item's flyout is open. Items are numbered by the menu (any stable index); the
 * menu reports where the pointer is (pointer, leave, enterSub) and what the user pressed (openNow, close).
 */
export class SubmenuIntent {
  /** The item whose flyout is open, or -1. */
  open = -1;
  private hovered = -1;
  private hoveredHasSub = false;
  private timer: unknown = null;
  private deferred = false;
  /** The pointer's last position over an item, and its last one on the open item (where the safe triangle starts). */
  private last: Point | null = null;
  private from: Point | null = null;
  private readonly o: Required<IntentOptions>;

  constructor(options: IntentOptions) {
    this.o = { timers: realTimers, openDelay: OPEN_DELAY_MS, grace: GRACE_MS, ...options };
  }

  /** The pointer is over item |i| at |p| (|sub|: the item has a flyout). On every pointer move over items. */
  pointer(i: number, sub: boolean, p: Point): void {
    this.last = p;
    if (i === this.open) {
      this.cancel();
      this.hovered = i;
      this.hoveredHasSub = sub;
      this.from = p;
      return;
    }
    const same = i === this.hovered;
    this.hovered = i;
    this.hoveredHasSub = sub;
    if (this.open >= 0 && this.from) {
      const r = this.o.subRect();
      if (r && aiming(this.from, p, r)) {
        // On the way to the flyout: wait; if the pointer rests here, this item takes over.
        this.cancel();
        this.deferred = true;
        this.timer = this.o.timers.set(() => this.settle(), this.o.grace);
        return;
      }
    }
    // Already waiting to open this item's flyout: keep the timer (the pointer only moved on the item).
    if (same && this.timer !== null && !this.deferred) return;
    this.settle();
  }

  /** The pointer is over the menu but on no item (a heading, a separator, the padding) or left the menu. */
  leave(): void {
    if (!this.deferred) this.cancel();
    this.hovered = -1;
    this.hoveredHasSub = false;
  }

  /** The pointer is in the flyout. */
  enterSub(): void {
    this.cancel();
    this.hovered = this.open;
  }

  /** A click or a key on item |i| (one with a flyout): open it now. */
  openNow(i: number, by: OpenedBy): void {
    this.cancel();
    this.hovered = i;
    this.hoveredHasSub = true;
    this.open = i;
    this.from = this.last;
    this.o.onOpen(i, by);
  }

  /** Closes the open flyout (keys, a click elsewhere in the menu, the menu closing). */
  close(): void {
    this.cancel();
    if (this.open < 0) return;
    this.open = -1;
    this.from = null;
    this.o.onClose();
  }

  /** Stops the timers (the menu goes away). */
  dispose(): void {
    this.cancel();
  }

  /** True while a flyout waits for its delay or a switch waits for its grace time (tests). */
  get pending(): boolean {
    return this.timer !== null;
  }

  private settle(): void {
    this.cancel();
    const i = this.hovered;
    if (i < 0 || i === this.open) return;
    this.close();
    if (!this.hoveredHasSub) return;
    this.timer = this.o.timers.set(() => {
      this.timer = null;
      if (this.hovered === i) this.openNow(i, 'hover');
    }, this.o.openDelay);
  }

  private cancel(): void {
    if (this.timer !== null) this.o.timers.clear(this.timer);
    this.timer = null;
    this.deferred = false;
  }
}
