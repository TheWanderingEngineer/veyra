// Motion tokens (ANI-002, docs/design/REDESIGN.md) and the tab list transitions. Svelte 5 runs these through the
// Web Animations API (element.animate), so nothing is injected into a <style> element: compatible with style-src
// 'self'. Only transform/opacity are animated (ANI-003). Reduced motion (ANI-004) turns movement into short fades.
import { flip } from 'svelte/animate';
import type { AnimationConfig } from 'svelte/animate';
import type { TransitionConfig } from 'svelte/transition';

/** Keep in sync with --motion-* in styles/tokens.css. */
export const MOTION = { micro: 110, standard: 200, emphasis: 280 } as const;

// The springs of --ease-glide and --ease-spring (tools/design/spring.mjs): the place of a mass released at 0
// towards 1, at rest (within 0.1 %) at t = 1. glide is critically damped, spring overshoots by about 4 %.
export const glide = (t: number): number => 1 - Math.exp(-9.24 * t) * (1 + 9.24 * t);
export const spring = (t: number): number => 1 - Math.exp(-7.27 * t) * (Math.cos(7.01 * t) + 1.037 * Math.sin(7.01 * t));

const reducedQuery = window.matchMedia('(prefers-reduced-motion: reduce)');
let enabled = false;

/** Called after the first snapshot so the initial tab list does not animate in. */
export function enableMotion(): void {
  enabled = true;
}

const reduced = () => reducedQuery.matches;
const fade = (): TransitionConfig => ({ duration: MOTION.micro, css: (t) => `opacity:${t}` });

/** A new row grows in from just above its place while its neighbours glide down (tabFlip). */
export function tabIn(_node: Element): TransitionConfig {
  if (!enabled) return { duration: 0 };
  if (reduced()) return fade();
  return {
    duration: MOTION.emphasis,
    easing: spring,
    css: (t) => `opacity:${Math.min(1, t * 1.6)};transform:translateY(${((t - 1) * 8).toFixed(2)}px) scale(${(0.94 + 0.06 * t).toFixed(4)})`,
  };
}

/** A closed row shrinks and fades in place; the neighbours close the gap at the same time. */
export function tabOut(node: Element): TransitionConfig {
  // A row that is animating out must not be clickable or focusable any more.
  (node as HTMLElement).inert = true;
  if (!enabled) return { duration: 0 };
  if (reduced()) return fade();
  return {
    duration: MOTION.micro,
    css: (t) => `opacity:${t * t};transform:scale(${(0.92 + 0.08 * t).toFixed(4)})`,
  };
}

export function tabFlip(node: Element, fromTo: { from: DOMRect; to: DOMRect }): AnimationConfig {
  // The row being dragged follows the pointer instead (TabList sets its transform).
  const still = !enabled || reduced() || node.classList.contains('dragging');
  return flip(node, fromTo, { duration: still ? 0 : MOTION.standard + 40, easing: glide });
}
