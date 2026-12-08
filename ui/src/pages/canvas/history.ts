// Undo / redo for the canvas (WRK-003): a stack of whole-document snapshots. Objects are immutable, so a snapshot is
// an array of references (8 bytes per object), and 200 steps of a 1,000-object canvas cost about 1.6 MB. Edits with
// the same `key` within `window` ms (typing in one text box, nudging with the arrow keys) become one step.

export interface Step<S> {
  state: S;
  /** What to restore besides the objects (selection, caret); opaque here. */
  meta?: unknown;
}

export class History<S> {
  private past: Step<S>[] = [];
  private future: Step<S>[] = [];
  private lastKey = '';
  private lastAt = 0;
  constructor(
    private readonly limit = 200,
    private readonly window = 1200,
  ) {}

  /** Records |before| (the state before an edit). Same |key| within the window: merged into the previous step. */
  push(before: S, meta?: unknown, key = '', now = Date.now()): void {
    const merge = key !== '' && key === this.lastKey && now - this.lastAt < this.window && this.past.length > 0;
    this.lastKey = key;
    this.lastAt = now;
    this.future = [];
    if (merge) return;
    this.past.push({ state: before, meta });
    if (this.past.length > this.limit) this.past.shift();
  }
  /** Ends key merging (the next edit is a new step even with the same key). */
  seal(): void {
    this.lastKey = '';
  }
  undo(current: S, meta?: unknown): Step<S> | null {
    const s = this.past.pop();
    if (!s) return null;
    this.future.push({ state: current, meta });
    this.lastKey = '';
    return s;
  }
  redo(current: S, meta?: unknown): Step<S> | null {
    const s = this.future.pop();
    if (!s) return null;
    this.past.push({ state: current, meta });
    this.lastKey = '';
    return s;
  }
  /** Drops the newest step if |pred| holds for it (an edit that turned out to change nothing). */
  dropIf(pred: (state: S) => boolean): void {
    const s = this.past[this.past.length - 1];
    if (s && pred(s.state)) this.past.pop();
    this.lastKey = '';
  }
  /** Folds the newest steps into the one before them while |pred| holds (a new object and its first text: one step). */
  squashWhile(pred: (state: S) => boolean): void {
    while (this.past.length > 1 && pred(this.past[this.past.length - 1]!.state)) this.past.pop();
    this.lastKey = '';
  }
  get canUndo(): boolean {
    return this.past.length > 0;
  }
  get canRedo(): boolean {
    return this.future.length > 0;
  }
  clear(): void {
    this.past = [];
    this.future = [];
    this.lastKey = '';
  }
}
