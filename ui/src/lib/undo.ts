// Snapshot undo/redo for the workspace pages (Kanban, Mind map; docs/bridge/workspace.md "Page rules"). The pages keep
// their document as an immutable value (every edit makes a new one that shares the untouched parts), so a step is just
// the previous value: cheap to keep even for big boards. Edits with the same `key` within `mergeMs` (typing into one
// field, nudging one card) merge into one step.

export interface UndoStack<T> {
  /** Call before replacing `current` with an edited value. */
  record(current: T, key?: string): void;
  /** The value to show after undoing (pass the one shown now), or null when there is nothing to undo. */
  undo(current: T): T | null;
  redo(current: T): T | null;
  clear(): void;
  readonly canUndo: boolean;
  readonly canRedo: boolean;
}

export function undoStack<T>(limit = 200, mergeMs = 1200, now: () => number = Date.now): UndoStack<T> {
  let past: T[] = [];
  let future: T[] = [];
  let lastKey = '';
  let lastAt = 0;
  return {
    record(current, key = '') {
      const t = now();
      future = [];
      if (key && key === lastKey && t - lastAt < mergeMs && past.length) {
        lastAt = t;
        return;
      }
      lastKey = key;
      lastAt = t;
      past.push(current);
      if (past.length > limit) past = past.slice(past.length - limit);
    },
    undo(current) {
      const prev = past.pop();
      if (prev === undefined) return null;
      future.push(current);
      lastKey = '';
      return prev;
    },
    redo(current) {
      const next = future.pop();
      if (next === undefined) return null;
      past.push(current);
      lastKey = '';
      return next;
    },
    clear() {
      past = [];
      future = [];
      lastKey = '';
    },
    get canUndo() {
      return past.length > 0;
    },
    get canRedo() {
      return future.length > 0;
    },
  };
}

/** Ctrl/Cmd+Z, Ctrl/Cmd+Shift+Z and Ctrl+Y: 'undo' | 'redo' | ''. Text fields keep their own undo. */
export function undoKey(e: KeyboardEvent, mac = /Mac/.test(navigator.platform)): 'undo' | 'redo' | '' {
  const mod = mac ? e.metaKey && !e.ctrlKey : e.ctrlKey && !e.metaKey;
  if (!mod || e.altKey) return '';
  const k = e.key.toLowerCase();
  if (k === 'z') return e.shiftKey ? 'redo' : 'undo';
  if (k === 'y' && !mac && !e.shiftKey) return 'redo';
  return '';
}

/** True when keystrokes belong to a text field (its own editing and undo). */
export const inTextField = (t: EventTarget | null) =>
  t instanceof HTMLElement && (t.isContentEditable || t instanceof HTMLTextAreaElement || (t instanceof HTMLInputElement && !['checkbox', 'radio', 'range', 'color', 'button'].includes(t.type)));
