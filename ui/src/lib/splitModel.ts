// Split view (WS-001), the DOM-free part of the sidebar's pieces (docs/bridge/splitview.md): the pairs of a
// split.state reply or event; the tab menu's entries (TabMenu.svelte, lazy): "Open in split view", "Split with…" (a
// submenu of the window's other tabs), and for a tab of a pair "Swap panes", the orientation and "Separate split
// view" (pinned tabs are never split); the tab list's marks (lib/splitMarks.ts). Tested in tests/splitview.test.mjs.

export type SplitAction = 'open' | 'with' | 'swap' | 'orientation' | 'separate';

export interface SplitMenuEntry {
  action: SplitAction;
  label: string;
  disabled?: boolean;
}

/** A pair of the window, by either tab's id. */
export interface SplitInfo {
  partner: number;
  first: boolean;
  vertical: boolean;
}

interface MenuTab {
  id: number;
  pinned: boolean;
}

const isObj = (v: unknown): v is Record<string, unknown> => typeof v === 'object' && v !== null && !Array.isArray(v);
const isId = (v: unknown): v is number => typeof v === 'number' && Number.isInteger(v) && v > 0;

/** The pairs of a split.state reply / event, by tab id; malformed pairs are left out. */
export function parsePairs(data: unknown): Map<number, SplitInfo> {
  const out = new Map<number, SplitInfo>();
  for (const p of isObj(data) && Array.isArray(data.pairs) ? data.pairs : []) {
    if (!isObj(p) || !isId(p.first) || !isId(p.second) || p.first === p.second) continue;
    const vertical = p.vertical === true;
    out.set(p.first, { partner: p.second, first: true, vertical });
    out.set(p.second, { partner: p.first, first: false, vertical });
  }
  return out;
}

/** The tabs "Split with…" offers for |t|: the window's other unpinned tabs, in list order. */
export function splitCandidates<T extends MenuTab>(t: MenuTab, tabs: readonly T[]): T[] {
  return tabs.filter((x) => x.id !== t.id && !x.pinned);
}

/** The split view entries for tab |t| (none for a pinned tab). */
export function splitMenu(t: MenuTab, tabs: readonly MenuTab[], pairs: ReadonlyMap<number, SplitInfo>): SplitMenuEntry[] {
  if (t.pinned) return [];
  const pair = pairs.get(t.id);
  if (pair) {
    return [
      { action: 'swap', label: 'Swap panes' },
      { action: 'orientation', label: pair.vertical ? 'Show side by side' : 'Show top and bottom' },
      { action: 'separate', label: 'Separate split view' },
    ];
  }
  const others = splitCandidates(t, tabs);
  return [
    { action: 'open', label: 'Open in split view' },
    ...(others.length ? [{ action: 'with', label: 'Split with…' } as const] : []),
  ];
}

/** "#rrggbb" for a computed CSS color ("rgb(75, 63, 209)" / "rgba(...)"), or null. */
export function hexColor(computed: string): string | null {
  const m = /^rgba?\(\s*(\d{1,3})[\s,]+(\d{1,3})[\s,]+(\d{1,3})/.exec(computed.trim());
  if (!m) return null;
  return `#${[m[1], m[2], m[3]].map((v) => Math.min(255, Number(v)).toString(16).padStart(2, '0')).join('')}`;
}

/** What a row of a pair says to assistive technology. */
export function splitLabel(info: Pick<SplitInfo, 'first' | 'vertical'>): string {
  return `Split view, ${info.vertical ? (info.first ? 'top' : 'bottom') : info.first ? 'left' : 'right'} pane`;
}
