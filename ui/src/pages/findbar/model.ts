// veyra://findbar/ (PG-002): the DOM-free part of the find bar of Alloy-style tabs (macOS). The browser owns the
// find state of every tab (app/core/find_in_page.h) and sends the active tab's in "findbar.state" events; the page
// sends typing and steps back (docs/bridge/findbar.md). Tested in tests/findbar.test.mjs.

/** One "findbar.state" event. */
export interface FindState {
  seq: number;
  /** The tab the bar shows; echoed in every command so a late one for another tab is ignored. */
  tab: number;
  text: string;
  /** "3/12", "0/0" or "" (no text, or no result yet). */
  counter: string;
  /** Nothing matches: the counter's warning tint. */
  warn: boolean;
  /** Put the keys in the field with its text selected (Cmd+F). */
  focus: boolean;
  theme: string;
  finish: string;
  params: Record<string, number>;
  private: boolean;
  mac: boolean;
}

const isObj = (v: unknown): v is Record<string, unknown> => typeof v === 'object' && v !== null && !Array.isArray(v);
const COUNTER = /^(\d{1,7})\/(\d{1,7})$/;

/** A "findbar.state" event's data, or null if malformed. */
export function parseState(data: unknown): FindState | null {
  if (!isObj(data)) return null;
  const { seq, tab, text, counter, warn, focus, theme, finish, params } = data;
  if (typeof seq !== 'number' || typeof tab !== 'number' || typeof text !== 'string') return null;
  if (typeof counter !== 'string' || (counter !== '' && !COUNTER.test(counter))) return null;
  const numbers: Record<string, number> = {};
  if (isObj(params)) {
    for (const [k, v] of Object.entries(params)) if (typeof v === 'number') numbers[k] = v;
  }
  return {
    seq,
    tab,
    text,
    counter,
    warn: warn === true,
    focus: focus === true,
    theme: typeof theme === 'string' ? theme : 'system',
    finish: typeof finish === 'string' ? finish : 'matte',
    params: numbers,
    private: data.private === true,
    mac: data.mac === true,
  };
}

/** What a key in the field does: step to the next / previous match (Enter / Shift+Enter), or nothing. */
export function keyAction(e: {
  key: string;
  shiftKey: boolean;
  altKey: boolean;
  ctrlKey: boolean;
  metaKey: boolean;
  isComposing?: boolean;
}): { forward: boolean } | null {
  if (e.isComposing || e.key !== 'Enter' || e.altKey || e.ctrlKey || e.metaKey) return null;
  return { forward: !e.shiftKey };
}

/** The counter for screen readers: "Match 3 of 12", "No matches", or "". */
export function counterLabel(counter: string): string {
  const m = COUNTER.exec(counter);
  if (!m) return '';
  return m[2] === '0' ? 'No matches' : `Match ${m[1]} of ${m[2]}`;
}

/**
 * Whether a state's text replaces what the field shows: always for another tab or when the browser asks for the
 * focus (Cmd+F with a selection); never while the user is typing in the field (a reply to an earlier keystroke
 * would undo the later ones).
 */
export function takesText(state: FindState, shownTab: number | null, fieldFocused: boolean): boolean {
  return state.tab !== shownTab || state.focus || !fieldFocused;
}

/** Tooltips of the buttons (the shortcuts work in the field and, Cmd+G, from the page). */
export function buttonTitles(mac: boolean): { previous: string; next: string; close: string } {
  return mac
    ? { previous: 'Previous match (⇧↩, ⇧⌘G)', next: 'Next match (↩, ⌘G)', close: 'Close (Esc)' }
    : { previous: 'Previous match (Shift+Enter)', next: 'Next match (Enter)', close: 'Close (Esc)' };
}
