// Motion helpers of the workspace pages (Kanban, Mind map): FLIP glides with the Web Animations API (no injected
// styles: CSP style-src 'self') and the spring easings of styles/tokens.css. Reduced motion (ANI-004) turns them off.

const reducedQuery = matchMedia('(prefers-reduced-motion: reduce)');
export const reduced = () => reducedQuery.matches;

const curves: Record<string, string> = {};
/** The --ease-spring / --ease-glide curve of tokens.css, for element.animate(). */
export const ease = (name: 'spring' | 'glide' = 'glide'): string =>
  (curves[name] ||= getComputedStyle(document.documentElement).getPropertyValue(`--ease-${name}`).trim() || 'cubic-bezier(0.2, 0, 0, 1)');

/** Where every element matching `selector` under `root` is now, by its data-<key>. */
export function capture(root: ParentNode, selector: string, key: string): Map<string, DOMRect> {
  const out = new Map<string, DOMRect>();
  for (const el of root.querySelectorAll<HTMLElement>(selector)) {
    const k = el.dataset[key];
    if (k) out.set(k, el.getBoundingClientRect());
  }
  return out;
}

/** After the DOM changed: glide every element that moved from where it was seen (`before`) to its new place. */
export function play(root: ParentNode, selector: string, key: string, before: Map<string, DOMRect>, ms = 240): void {
  if (reduced()) return;
  const easing = ease('glide');
  const els = [...root.querySelectorAll<HTMLElement>(selector)].filter((el) => before.has(el.dataset[key] ?? ''));
  // Reads first, then writes: one layout for all of them (a read after each animate() costs a layout each: with a few
  // hundred cards that was most of a slow frame). A glide still running stops; the new one starts where the element
  // was seen (`before` includes the running transform).
  for (const el of els) for (const a of el.getAnimations()) if (a.id === 'flip') a.cancel();
  const vh = innerHeight;
  const vw = innerWidth;
  const moves: [HTMLElement, number, number][] = [];
  for (const el of els) {
    const was = before.get(el.dataset[key]!)!;
    const now = el.getBoundingClientRect();
    const dx = was.left - now.left;
    const dy = was.top - now.top;
    if (Math.abs(dx) < 0.5 && Math.abs(dy) < 0.5) continue;
    // Off screen before and after: nothing to see.
    const off = (r: DOMRect) => r.bottom < 0 || r.top > vh || r.right < 0 || r.left > vw;
    if (off(was) && off(now)) continue;
    moves.push([el, dx, dy]);
  }
  for (const [el, dx, dy] of moves) el.animate([{ transform: `translate(${dx}px,${dy}px)` }, { transform: 'none' }], { duration: ms, easing, id: 'flip' });
}

/** Svelte action: focus (and select) the element once it is in the page. */
export function autofocus(el: HTMLInputElement | HTMLTextAreaElement): void {
  queueMicrotask(() => {
    el.focus();
    el.select();
  });
}

/** Svelte action: grow a textarea with its text. */
export function autosize(el: HTMLTextAreaElement): { destroy(): void } {
  const fit = () => {
    el.style.height = 'auto';
    el.style.height = `${el.scrollHeight}px`;
  };
  queueMicrotask(fit);
  el.addEventListener('input', fit);
  return { destroy: () => el.removeEventListener('input', fit) };
}
