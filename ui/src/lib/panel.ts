// Window chrome behavior of the sidebar (WIN-002, OSW-001, VT-002), one lazy chunk (sidebar JS budget): App.svelte
// loads it right after the bridge connects and from the handlers below.
//
//  - Title strip colors: the native title strip and caption buttons above the page are painted by the browser
//    process; this reports the sidebar's computed colors so the strip matches the theme, the private tint and the
//    profile tint, and follows every change live. Colors are resolved through a 1x1 canvas, which turns any CSS
//    color syntax (rgb(), color-mix(), color(srgb ...)) into plain RGB.
//  - Tab panel resize: drag the right edge (sent once per frame, stored on release); dragging below 140 px
//    collapses the panel to the icon rail; Left/Right resize from the keyboard.
//  - Peek: a collapsed panel opens over the page while hovered (if enabled) and while the address field has the
//    focus; it closes when the pointer leaves or the focus moves to the page.
import { send, ui } from './store.svelte';

const MIN = 200;
const MAX = 480;
/** Dragged narrower than this: collapse to the rail on release. */
const COLLAPSE_BELOW = 140;
const clamp = (w: number) => Math.min(MAX, Math.max(MIN, Math.round(w)));

/** |css| as #rrggbb; |grain| (0..1) mixes in the mean gray of the finish's grain layer (public/finish.css). */
const hex = (ctx: CanvasRenderingContext2D, css: string, grain = 0): string => {
  ctx.clearRect(0, 0, 1, 1);
  ctx.fillStyle = css;
  ctx.fillRect(0, 0, 1, 1);
  ctx.globalAlpha = Math.min(0.3, Math.max(0, grain));
  ctx.fillStyle = '#808080';
  ctx.fillRect(0, 0, 1, 1);
  ctx.globalAlpha = 1;
  const [r, g, b] = ctx.getImageData(0, 0, 1, 1).data;
  return '#' + [r, g, b].map((n) => (n ?? 0).toString(16).padStart(2, '0')).join('');
};

/** Call once after the bridge is connected. */
export function startFrameColors(): void {
  const ctx = document.createElement('canvas').getContext('2d', { willReadFrequently: true });
  if (!ctx) return;
  let last = '';
  let queued = false;
  const report = () => {
    queued = false;
    const style = getComputedStyle(document.body);
    // The grain covers the sidebar but not the strip: the strip takes the mean color it gives (THM-013).
    const grain = getComputedStyle(document.body, '::after').content === 'none' ? 0 : parseFloat(style.getPropertyValue('--fx-grain')) || 0;
    const colors = { background: hex(ctx, style.backgroundColor, grain), text: hex(ctx, style.color) };
    const key = colors.background + colors.text;
    if (key !== last) {
      last = key;
      void send('frame.colors', colors);
    }
  };
  const schedule = () => {
    if (!queued) {
      queued = true;
      // Not requestAnimationFrame: it pauses while the window is covered or minimized.
      setTimeout(report, 16);
    }
  };
  // Theme (data-theme), private and profile tints are attributes on <html>; "system" follows the OS.
  new MutationObserver(schedule).observe(document.documentElement, { attributes: true });
  matchMedia('(prefers-color-scheme: dark)').addEventListener('change', schedule);
  // A palette change crossfades the background (public/palette.css): the final color once the fade ends.
  document.body.addEventListener('transitionend', schedule);
  schedule();
}

/** pointerdown on the resize handle |el|. */
export function grip(e: PointerEvent, el: HTMLElement): void {
  if (e.button) return;
  el.setPointerCapture(e.pointerId);
  const x0 = e.screenX;
  const w0 = ui.layout.width;
  let w = w0;
  let frame = 0;
  el.onpointermove = (ev) => {
    w = w0 + ev.screenX - x0;
    frame ||= requestAnimationFrame(() => {
      frame = 0;
      if (w >= COLLAPSE_BELOW) void send('sidebar.setWidth', { width: clamp(w) });
    });
  };
  el.onpointerup = el.onpointercancel = () => {
    el.onpointermove = el.onpointerup = el.onpointercancel = null;
    cancelAnimationFrame(frame);
    if (w < COLLAPSE_BELOW) void send('sidebar.setCollapsed', { collapsed: true });
    else void send('sidebar.setWidth', { width: clamp(w), commit: true });
  };
}

export function gripKey(e: KeyboardEvent): void {
  const d = e.key === 'ArrowLeft' ? -16 : e.key === 'ArrowRight' ? 16 : 0;
  if (d) void send('sidebar.setWidth', { width: clamp(ui.layout.width + d), commit: true });
}

let peekTimer: ReturnType<typeof setTimeout> | undefined;

/** The pointer entered (true) or left the sidebar. */
export function hover(inside: boolean): void {
  clearTimeout(peekTimer);
  const { collapsed, peek, expandOnHover, zen } = ui.layout;
  if (!collapsed && !zen) return;
  // WIN-007: focus mode's edge always opens the panel on hover, a little sooner.
  if (inside && (expandOnHover || zen) && !peek) {
    peekTimer = setTimeout(() => void send('sidebar.peek', { open: true }), zen ? 150 : 250);
  } else if (!inside && peek && !(document.activeElement instanceof HTMLInputElement)) {
    peekTimer = setTimeout(() => void send('sidebar.peek', { open: false }), 300);
  }
}

/** focusout on the sidebar |aside|: the focus went to the page (or another window). */
export function focusOut(e: FocusEvent, aside: HTMLElement): void {
  if (ui.layout.peek && !aside.matches(':hover') && !aside.contains(e.relatedTarget as Node | null)) {
    void send('sidebar.peek', { open: false });
  }
}
