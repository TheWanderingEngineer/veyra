// The canvas's editing chunk (lazy.ts: text editor, rich-text operations and sanitizer, format bar). Loaded when
// the page is idle after its first paint, or at once by the first action that needs it.
type Lazy = typeof import('./lazy');
let promise: Promise<Lazy> | null = null;
let mod: Lazy | null = null;

export function lazy(): Promise<Lazy> {
  return (promise ??= import('./lazy').then((m) => (mod = m)));
}
/** The chunk if it is already loaded. */
export const loaded = (): Lazy | null => mod;
