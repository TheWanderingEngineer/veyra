// The CSS value of a group color (GRP-001) for the lazy group code (the color picker's swatches and live preview).
// Kept out of lib/groupColor.ts so it is not in the sidebar's eager chunk.
//
// A custom color keeps its hue and (capped) chroma, but its lightness is the theme's: dark enough for white text in
// the light theme, light enough for Ink text in the dark theme (like the palette, at least 4.5:1 against --group-on),
// so any color the user picks stays legible and calm in both themes. GroupHead.svelte has the same formula for the
// tab list's rows ([data-gc^='#'] with --gx).
import { isCustomColor } from './groupColor';

export function groupColorCss(c: string): string {
  return isCustomColor(c)
    ? `light-dark(oklch(from ${c} clamp(.4,l,.52) min(c,.19) h),oklch(from ${c} clamp(.8,l,.86) min(c,.13) h))`
    : `var(--group-${c.replace(/\W/g, '')}, var(--group-grey))`;
}
