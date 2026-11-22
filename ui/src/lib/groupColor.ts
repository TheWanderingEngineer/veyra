// Group colors (GRP-001): gives every [data-gc="<color>"] element under |root| the CSS variable
// --g = var(--group-<color>) (palette tokens in styles/tokens.css). Set through the CSSOM (allowed by
// style-src 'self'), so no per-color CSS rules are needed. An unknown id falls back to grey.
export function paintGroupColors(root: ParentNode | undefined): void {
  for (const el of root?.querySelectorAll<HTMLElement>('[data-gc]') ?? []) {
    el.style.setProperty('--g', `var(--group-${el.dataset.gc!.replace(/\W/g, '')}, var(--group-grey))`);
  }
}
