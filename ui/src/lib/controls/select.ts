// Logic of the shared Select (Select.svelte): moving through the options, type-ahead and where the list opens.
// Pure functions, tested by tests/controls.test.mjs.

export interface Option<V = string | number> {
  value: V;
  label: string;
  disabled?: boolean;
  /** Indent level (folder trees). */
  depth?: number;
  /** A heading shown above the first option of each run of the same group (like <optgroup>). */
  group?: string;
}

/** The next enabled option from |from| in |dir| (1 down, -1 up), or |from| when there is none. */
export function step(opts: readonly Option<unknown>[], from: number, dir: number): number {
  for (let i = from + dir; i >= 0 && i < opts.length; i += dir) if (!opts[i]!.disabled) return i;
  return from;
}

/** The first (or, with |last|, the last) enabled option, -1 when there is none. */
export function edge(opts: readonly Option<unknown>[], last = false): number {
  const i = last ? step(opts, opts.length, -1) : step(opts, -1, 1);
  return i === opts.length ? -1 : i;
}

/**
 * Type-ahead: the enabled option whose label starts with |query| (case-insensitive), searched from |from| on and
 * wrapping. One letter typed again ("ccc") cycles through the options starting with it.
 */
export function find(opts: readonly Option<unknown>[], from: number, query: string): number {
  const q = query.toLowerCase();
  const same = q.length > 1 && [...q].every((c) => c === q[0]);
  const key = same ? q[0]! : q;
  const n = opts.length;
  // A new search starts at the current option (it may already match); a repeated letter moves past it.
  const start = same || q.length === 1 ? from + 1 : from;
  for (let k = 0; k < n; k++) {
    const i = (((start + k) % n) + n) % n;
    const o = opts[i]!;
    if (!o.disabled && o.label.trim().toLowerCase().startsWith(key)) return i;
  }
  return -1;
}

export interface Placement {
  top: number;
  left: number;
  /** Minimum width (the list may be wider than its button, up to the viewport). */
  width: number;
  maxHeight: number;
  /** Opens above the button. */
  up: boolean;
}

/**
 * Where the list of a button at |a| (viewport coordinates) opens: below, or above when it does not fit below and
 * there is more room above; always inside the viewport (|vw| x |vh|) with |margin| to its edges, scrolling when
 * it is taller than the room. |w| x |h| is the list's natural size.
 */
export function place(
  a: { top: number; bottom: number; left: number; width: number },
  w: number,
  h: number,
  vw: number,
  vh: number,
  gap = 4,
  margin = 6,
): Placement {
  const width = Math.min(Math.max(a.width, w), vw - 2 * margin);
  const left = Math.max(margin, Math.min(a.left, vw - margin - width));
  const below = vh - a.bottom - gap - margin;
  const above = a.top - gap - margin;
  const up = h > below && above > below;
  const maxHeight = Math.max(0, up ? above : below);
  const top = up ? a.top - gap - Math.min(h, maxHeight) : a.bottom + gap;
  return { top, left, width, maxHeight, up };
}
