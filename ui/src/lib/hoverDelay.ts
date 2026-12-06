// When the tab hover card (TAB-008) shows and hides: a short rest on a tab first, then it follows the pointer from tab
// to tab at once (like Chrome's). Pure timing with an injected clock, unit tested in ui/tests/tabsplus.test.mjs;
// lib/tabsPlus.svelte.ts feeds it the pointer and focus.
//
//  - The first card waits SHOW_DELAY on the same tab (a pointer just passing by shows nothing).
//  - While a card is shown, or WARM_MS after it hid, the next tab's card follows after SWITCH_DELAY.
//  - Leaving a tab hides the card after HIDE_DELAY, unless another tab is entered first (the gap between rows).
//  - A press (click, drag, menu) hides it at once and the next card waits the full delay again.

export const SHOW_DELAY = 450;
export const SWITCH_DELAY = 40;
export const HIDE_DELAY = 120;
export const WARM_MS = 700;

export interface Clock {
  set(fn: () => void, ms: number): unknown;
  clear(handle: unknown): void;
  now(): number;
}

const realClock: Clock = {
  set: (fn, ms) => setTimeout(fn, ms),
  clear: (handle) => clearTimeout(handle as ReturnType<typeof setTimeout>),
  now: () => performance.now(),
};

export function createHoverIntent(onShow: (id: number) => void, onHide: () => void, clock: Clock = realClock) {
  let shown: number | null = null;
  let showTimer: unknown;
  let hideTimer: unknown;
  let hiddenAt = -Infinity;

  const cancel = () => {
    if (showTimer !== undefined) clock.clear(showTimer);
    if (hideTimer !== undefined) clock.clear(hideTimer);
    showTimer = hideTimer = undefined;
  };

  const hide = (cool: boolean) => {
    cancel();
    if (shown === null) return;
    shown = null;
    hiddenAt = cool ? -Infinity : clock.now();
    onHide();
  };

  return {
    /** The pointer (or the keyboard focus) is on tab |id|. */
    enter(id: number): void {
      if (hideTimer !== undefined) {
        clock.clear(hideTimer);
        hideTimer = undefined;
      }
      if (shown === id) return;
      if (showTimer !== undefined) clock.clear(showTimer);
      const warm = shown !== null || clock.now() - hiddenAt < WARM_MS;
      showTimer = clock.set(() => {
        showTimer = undefined;
        shown = id;
        onShow(id);
      }, warm ? SWITCH_DELAY : SHOW_DELAY);
    },
    /** Off every tab. */
    leave(): void {
      if (showTimer !== undefined) {
        clock.clear(showTimer);
        showTimer = undefined;
      }
      if (shown === null || hideTimer !== undefined) return;
      hideTimer = clock.set(() => hide(false), HIDE_DELAY);
    },
    /** A press, Esc, scrolling: gone now, and the next card waits the full delay. */
    dismiss(): void {
      hide(true);
    },
    get shown(): number | null {
      return shown;
    },
  };
}

export type HoverIntent = ReturnType<typeof createHoverIntent>;
