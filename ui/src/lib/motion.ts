// Motion tokens (ANI-002) and the tab list transitions. Svelte 5 runs these through the Web Animations
// API (element.animate), so nothing is injected into a <style> element: compatible with style-src 'self'.
// Only transform/opacity are animated (ANI-003). Reduced motion (ANI-004) turns movement into short fades.
import { flip } from 'svelte/animate';
import { cubicOut } from 'svelte/easing';
import type { AnimationConfig } from 'svelte/animate';
import type { TransitionConfig } from 'svelte/transition';

/** Keep in sync with --motion-* in app.css. */
export const MOTION = { micro: 100, standard: 180, emphasis: 250 } as const;

const reducedQuery = window.matchMedia('(prefers-reduced-motion: reduce)');
let enabled = false;

/** Called after the first snapshot so the initial tab list does not animate in. */
export function enableMotion(): void {
  enabled = true;
}

const reduced = () => reducedQuery.matches;

export function tabIn(_node: Element): TransitionConfig {
  if (!enabled) return { duration: 0 };
  if (reduced()) return { duration: MOTION.micro, css: (t) => `opacity:${t}` };
  return {
    duration: MOTION.standard,
    easing: cubicOut,
    css: (t) => `opacity:${t};transform:translateY(${((t - 1) * 6).toFixed(2)}px)`,
  };
}

export function tabOut(node: Element): TransitionConfig {
  // A row that is animating out must not be clickable or focusable any more.
  (node as HTMLElement).inert = true;
  if (!enabled) return { duration: 0 };
  if (reduced()) return { duration: MOTION.micro, css: (t) => `opacity:${t}` };
  return {
    duration: MOTION.micro,
    css: (t) => `opacity:${t};transform:translateX(${((t - 1) * 12).toFixed(2)}px)`,
  };
}

export function tabFlip(node: Element, fromTo: { from: DOMRect; to: DOMRect }): AnimationConfig {
  // The row being dragged follows the pointer instead (TabList sets its transform).
  const still = !enabled || reduced() || node.classList.contains('dragging');
  return flip(node, fromTo, { duration: still ? 0 : MOTION.standard, easing: cubicOut });
}

/** FLIP for elements outside the keyed list (the "New tab" row): slide up from `dy` px below. */
export function slideUpFrom(el: HTMLElement, dy: number): void {
  if (!enabled || reduced() || dy <= 0) return;
  el.animate([{ transform: `translateY(${dy}px)` }, { transform: 'none' }], {
    duration: MOTION.standard,
    easing: 'cubic-bezier(0.215, 0.61, 0.355, 1)', // cubicOut, same as tabFlip
  });
}
