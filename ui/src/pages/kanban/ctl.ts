// What the board hands its lazy parts (checklist, card sheet): one object filled in by Kanban.svelte. Not a Svelte
// context and no transition / animate directives in these parts: those pull runtime code into the chunk every page
// shares (the other pages' budgets); the glides are the Web Animations API (./fx.ts).
import type { Board } from './board';

export interface Ctl {
  /** An edit: one undo step (`key` merges quick edits of one thing). */
  edit(fn: (b: Board) => Board, key?: string): void;
  /** A view change (an expanded checklist): saved, not an undo step. */
  view(fn: (b: Board) => Board): void;
  focusCard(id: string): void;
  say(text: string): void;
  /** The card whose checklist should focus its add field when it opens (the card menu's "Add checklist item"). */
  wantsAdd: string | null;
}

const nop = () => {};
export const kb: Ctl = { edit: nop, view: nop, focusCard: nop, say: nop, wantsAdd: null };

/** Collapses an open checklist (height to 0) before it leaves the page; resolves at once with reduced motion. */
export function shrink(el: Element | null | undefined, reduced: boolean): Promise<void> {
  if (!(el instanceof HTMLElement) || reduced) return Promise.resolve();
  const h = el.offsetHeight;
  const gap = parseFloat(getComputedStyle(el.parentElement!).rowGap) || 0;
  const a = el.animate(
    [
      { height: `${h}px`, marginTop: '0px', opacity: 1 },
      { height: '0px', marginTop: `${-gap}px`, opacity: 0 },
    ],
    { duration: Math.min(260, 160 + h * 0.2), easing: 'cubic-bezier(0.4, 0, 0.2, 1)', fill: 'forwards' },
  );
  el.style.overflow = 'clip';
  // Animations wait while the tab is hidden: never longer than the animation itself.
  return Promise.race([a.finished.then(nop, nop), new Promise<void>((r) => setTimeout(r, 300))]);
}
