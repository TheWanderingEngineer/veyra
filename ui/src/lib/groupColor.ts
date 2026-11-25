// Group colors (GRP-001). A color is a palette id (--group-<id> tokens in styles/tokens.css) or a custom "#rrggbb".
// paintGroupColors gives every [data-gc="<color>"] element under |root| the CSS variable --g, set through the CSSOM
// (allowed by style-src 'self'), so no per-color CSS rules are needed. An unknown id falls back to grey.
//
// A custom color keeps its hue and (capped) chroma, but its lightness is the theme's: dark enough for white text in
// the light theme, light enough for Ink text in the dark theme (like the palette, at least 4.5:1 against --group-on),
// so any color the user picks stays legible and calm in both themes.
export const isCustomColor = (c: string): boolean => /^#[0-9a-f]{6}$/.test(c);
/** For labels ("blue group", "custom group"). */
export const colorName = (c: string): string => (isCustomColor(c) ? 'custom' : c);

export function groupColorCss(c: string): string {
  return isCustomColor(c)
    ? `light-dark(oklch(from ${c} clamp(.4,l,.52) min(c,.19) h),oklch(from ${c} clamp(.8,l,.86) min(c,.13) h))`
    : `var(--group-${c.replace(/\W/g, '')}, var(--group-grey))`;
}

export function paintGroupColors(root: ParentNode | undefined): void {
  for (const el of root?.querySelectorAll<HTMLElement>('[data-gc]') ?? []) el.style.setProperty('--g', groupColorCss(el.dataset.gc!));
}
