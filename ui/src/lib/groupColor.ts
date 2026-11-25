// Group colors (GRP-001). A color is a palette id (--group-<id> tokens in styles/tokens.css) or a custom "#rrggbb".
// paintGroupColors gives every [data-gc="<color>"] element under |root| the CSS variable --g (a palette id) or --gx
// (a custom color), set through the CSSOM (allowed by style-src 'self'), so no per-color CSS rules are needed. An
// unknown id falls back to grey. GroupHead.svelte (lazy, loaded with the first group) turns --gx into --g, with the
// same formula as customColorCss() in lib/groupColorCss.ts: hue and (capped) chroma kept, lightness the theme's.
export const isCustomColor = (c: string): boolean => /^#[0-9a-f]{6}$/.test(c);
/** For labels ("blue group", "custom group"). */
export const colorName = (c: string): string => (isCustomColor(c) ? 'custom' : c);

export function paintGroupColors(root: ParentNode | undefined): void {
  for (const el of root?.querySelectorAll<HTMLElement>('[data-gc]') ?? []) {
    const c = el.dataset.gc!;
    if (isCustomColor(c)) {
      el.style.removeProperty('--g');
      el.style.setProperty('--gx', c);
    } else {
      el.style.setProperty('--g', `var(--group-${c.replace(/\W/g, '')}, var(--group-grey))`);
    }
  }
}
