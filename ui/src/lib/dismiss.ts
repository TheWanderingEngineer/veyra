// One dismissal mechanism for every sidebar menu, popover and dropdown (UI-050 and the rest). Each registers its
// close function while it is open (`dismissible`, usually from onMount). Presses inside the sidebar are each
// component's own business (they know their buttons); this covers what the sidebar's document never sees:
//  - the browser process is told whether anything is open (`sidebar.popup`); while something is, a press in the
//    page, on the title strip, the window frame, the bookmarks bar or in another window, the window losing
//    activation or being moved or resized, and Esc in the page send one `sidebar.dismiss` event (ui/BRIDGE.md),
//    which closes everything registered here. The press itself still reaches the page.
//  - Esc anywhere in the sidebar that no menu handled closes the most recent one.
import { onFeatureEvent, send } from './store.svelte';

const open: Array<() => void> = [];
let reported = false;
let queued = false;
// What happened since the last report, for observeMenus (a menu replacing another counts as opening).
let opened = false;
let closed = false;
let observer: ((opened: boolean) => void) | null = null;

/** Tells |fn| once per task that a menu opened (true) or closed (false). One observer (UI sounds, lib/sounds.ts). */
export function observeMenus(fn: (opened: boolean) => void): void {
  observer = fn;
}

function report(): void {
  if (queued) return;
  queued = true;
  // After the current task: a menu that replaces another (close + open) reports once.
  queueMicrotask(() => {
    queued = false;
    if (opened || closed) observer?.(opened);
    opened = closed = false;
    if (reported !== open.length > 0) void send('sidebar.popup', { open: (reported = open.length > 0) });
  });
}

/** Closes every registered menu or popover. */
export function dismissAll(): void {
  if (open.length) closed = true;
  for (const close of open.splice(0).reverse()) close();
  report();
}

onFeatureEvent('sidebar.dismiss', () => {
  reported = false; // The browser process stopped listening when it sent this.
  dismissAll();
});

document.addEventListener('keydown', (e) => {
  if (e.key === 'Escape' && !e.defaultPrevented && open.length) {
    e.preventDefault();
    closed = true;
    open.pop()!();
    report();
  }
});

/** Registers |close| while a menu or popover is open; returns the unregister function (call it on close). */
export function dismissible(close: () => void): () => void {
  open.push(close);
  opened = true;
  report();
  return () => {
    const i = open.indexOf(close);
    if (i >= 0) {
      open.splice(i, 1);
      closed = true;
    }
    report();
  };
}
