// What the tab context menu (TAB-006) offers for one tab: the entries, their order, separators and which are
// disabled. Pure data, so it is unit tested (ui/tests/tabmenu.test.mjs); TabMenu.svelte maps each action to its
// bridge command (ui/BRIDGE.md 3.1, docs/bridge/bookmarks.md).
//
// A pinned tab (PIN-001) gets its own, shorter menu: it lives in the tile grid, outside the list order and the
// groups, and the bulk "close" commands never close pinned tabs. So no "New tab below", no group entries and no
// "Close other tabs / tabs below / duplicate tabs" there. Entries that would do nothing are disabled, not hidden,
// so the menu keeps its shape. "Reset name" (TAB-014) is there only for a renamed tab, like "Remove from group".
// "Send to device…" (SYNC-012) is there only while the sync account has another device (|canSend|), after "Copy
// link"; disabled for pages that are not http(s). "Add to reading list" (RL-001) follows it outside private windows.
// Ghost tabs (TAB-017): "Make ghost tab" (disabled in a mirrored group, which refuses ghosts) or, on a ghost tab,
// "Keep this tab" and "Close after…" (its own duration); "Send to device…" is disabled for a ghost tab.

/** The group menu's "Delete group" (GRP-005) asks first when it would close more than this many tabs. */
export const DELETE_ASK_ABOVE = 3;

/** True when "Delete group" should ask first: many tabs, or every tab of the window (the window closes). */
export function deleteGroupAsks(groupId: number, tabs: readonly { group: number | null }[]): boolean {
  return tabs.filter((t) => t.group === groupId).length > DELETE_ASK_ABOVE || tabs.every((t) => t.group === groupId);
}

export type TabAction =
  | 'newBelow'
  | 'reload'
  | 'duplicate'
  | 'rename'
  | 'resetName'
  | 'pin'
  | 'mute'
  | 'newGroup'
  | 'addToGroup'
  | 'removeFromGroup'
  | 'moveToNewWindow'
  | 'sleep'
  | 'sleepOthers'
  | 'keepAwake'
  | 'favorite'
  | 'copyLink'
  | 'sendToDevice'
  | 'readingList'
  | 'ghost'
  | 'ghostTime'
  | 'close'
  | 'closeOthers'
  | 'closeAbove'
  | 'closeBelow'
  | 'closeDuplicates';

export interface TabMenuEntry {
  action: TabAction;
  label: string;
  disabled?: boolean;
  /** A toggle (menuitemcheckbox): on when true, off when false; absent for plain entries. */
  checked?: boolean;
}

/** What the menu needs of a tab. */
export interface MenuTab {
  id: number;
  url: string;
  pinned: boolean;
  muted: boolean;
  sleeping: boolean;
  group: number | null;
  /** TAB-014: has a custom name. */
  renamed?: boolean;
  /** TAB-017: a ghost tab (when it closes; 0 / absent: not one). */
  ghost?: number;
  /** MEM-009: "Never sleep this tab" is on. */
  keepAwake?: boolean;
}

/** The page's favorites state from bookmarks.lookup; null while unknown. */
export interface FavoriteState {
  bookmarkable: boolean;
  ids: number[];
}

/**
 * The page a URL shows, as tabs.closeDuplicates and the duplicate notice compare them (TAB-012; the C++ twin is
 * tabs::DuplicateKey in app/core/tabs/tab_strip_model.h): no #fragment, scheme and host in lower case, no default
 * port, one trailing "/" of the path dropped; the query counts.
 */
export function page(url: string): string {
  const hash = url.indexOf('#');
  const s = hash < 0 ? url : url.slice(0, hash);
  const m = /^([a-z][a-z0-9+.-]*):\/\/([^/?]*)([^?]*)(.*)$/i.exec(s);
  if (!m) return s;
  const scheme = m[1]!.toLowerCase();
  let host = m[2]!;
  const at = host.lastIndexOf('@');
  host = host.slice(0, at + 1) + host.slice(at + 1).toLowerCase();
  if ((scheme === 'http' && host.endsWith(':80')) || (scheme === 'https' && host.endsWith(':443'))) {
    host = host.slice(0, host.lastIndexOf(':'));
  }
  let path = m[3]!;
  if (path.endsWith('/')) path = path.slice(0, -1);
  return `${scheme}://${host}${path}${m[4]}`;
}

/** True when tabs.closeDuplicates would close something: a URL open twice or more, one copy not pinned. */
export function hasDuplicates(tabs: readonly MenuTab[]): boolean {
  const seen = new Map<string, { count: number; unpinned: boolean }>();
  for (const t of tabs) {
    if (!t.url) continue;
    const key = page(t.url);
    const s = seen.get(key) ?? { count: 0, unpinned: false };
    s.count++;
    s.unpinned ||= !t.pinned;
    if (s.count > 1 && s.unpinned) return true;
    seen.set(key, s);
  }
  return false;
}

export function tabMenu(
  t: MenuTab,
  tabs: readonly MenuTab[],
  otherGroups: number,
  favorite: FavoriteState | null,
  canSend = false,
  /** RL-001: "Add to reading list" after "Copy link" (not in private windows). */
  canSaveToList = false,
  /** TAB-017: the tab may become a ghost (not in a mirrored group). */
  canGhost = true,
): (TabMenuEntry | null)[] {
  const single = tabs.length < 2;
  const isFavorite = !!favorite?.ids.length;
  const fav: TabMenuEntry = {
    action: 'favorite',
    label: isFavorite ? 'Remove from favorites' : 'Add to favorites',
    disabled: favorite ? !favorite.bookmarkable : !/^https?:/i.test(t.url),
  };
  const common = {
    reload: { action: 'reload', label: 'Reload' },
    duplicate: { action: 'duplicate', label: 'Duplicate' },
    rename: { action: 'rename', label: 'Rename tab…' },
    pin: { action: 'pin', label: t.pinned ? 'Unpin' : 'Pin' },
    mute: { action: 'mute', label: t.muted ? 'Unmute tab' : 'Mute tab' },
    move: { action: 'moveToNewWindow', label: 'Move to new window', disabled: single },
    // MEM-004: frees the tab's memory; it reloads when selected again.
    sleep: { action: 'sleep', label: 'Sleep tab', disabled: t.sleeping || single },
    // MEM-009: a toggle; automatic sleeping and "Sleep other tabs" leave the tab awake ("Sleep tab" still works).
    keepAwake: { action: 'keepAwake', label: 'Never sleep this tab', checked: !!t.keepAwake },
    copy: { action: 'copyLink', label: 'Copy link', disabled: !t.url },
    send: { action: 'sendToDevice', label: 'Send to device…', disabled: !!t.ghost || !/^https?:\/\//i.test(t.url) },
    close: { action: 'close', label: 'Close' },
    readingList: { action: 'readingList', label: 'Add to reading list', disabled: !/^https?:\/\//i.test(t.url) },
  } satisfies Record<string, TabMenuEntry>;
  // TAB-014: after "Rename tab…", only while the tab has a name.
  const named: TabMenuEntry[] = [common.rename, ...(t.renamed ? [{ action: 'resetName', label: 'Reset name' } as const] : [])];
  // TAB-017: after the sleep entries.
  const ghost: TabMenuEntry[] = t.ghost
    ? [
        { action: 'ghost', label: 'Keep this tab' },
        { action: 'ghostTime', label: 'Close after…' },
      ]
    : [{ action: 'ghost', label: 'Make ghost tab', disabled: !canGhost }];

  if (t.pinned) {
    return [
      common.reload,
      common.duplicate,
      ...named,
      common.pin,
      common.mute,
      null,
      common.move,
      common.sleep,
      common.keepAwake,
      ...ghost,
      null,
      fav,
      common.copy,
      ...(canSend ? [common.send] : []),
      ...(canSaveToList ? [common.readingList] : []),
      null,
      common.close,
    ];
  }

  const at = tabs.findIndex((x) => x.id === t.id);
  const others = tabs.filter((x) => x.id !== t.id && !x.pinned);
  return [
    { action: 'newBelow', label: 'New tab below' },
    common.reload,
    common.duplicate,
    ...named,
    common.pin,
    common.mute,
    null,
    { action: 'newGroup', label: 'Add to new group' },
    ...(otherGroups ? [{ action: 'addToGroup', label: 'Add to group…' } as const] : []),
    ...(t.group !== null ? [{ action: 'removeFromGroup', label: 'Remove from group' } as const] : []),
    common.move,
    null,
    common.sleep,
    // tabs.sleepOthers skips pinned tabs and tabs that never sleep (MEM-009).
    { action: 'sleepOthers', label: 'Sleep other tabs', disabled: !others.some((x) => !x.sleeping && !x.keepAwake) },
    common.keepAwake,
    ...ghost,
    null,
    fav,
    common.copy,
    ...(canSend ? [common.send] : []),
    ...(canSaveToList ? [common.readingList] : []),
    null,
    common.close,
    // The bulk closes never close pinned tabs (PIN-001).
    { action: 'closeOthers', label: 'Close other tabs', disabled: others.length === 0 },
    { action: 'closeAbove', label: 'Close tabs above', disabled: !tabs.slice(0, Math.max(0, at)).some((x) => !x.pinned) },
    { action: 'closeBelow', label: 'Close tabs below', disabled: !tabs.slice(at + 1).some((x) => !x.pinned) },
    { action: 'closeDuplicates', label: 'Close duplicate tabs', disabled: !hasDuplicates(tabs) },
  ];
}

// TAB-011: the menu of several selected tabs (Ctrl/Cmd-click, Shift-click; lib/tabSelection.ts). It acts on all of
// them; its labels say how many ("Close 5 tabs"). Pin / mute go one way for all: "Pin" while any is not pinned.
// Group entries need an unpinned tab (pinned tabs never join groups); "Bookmark" takes the http(s) pages; "Move to
// new window" is disabled when every tab of the window is selected (nothing would stay).
export type SelectionAction =
  | 'reloadMany'
  | 'pinMany'
  | 'muteMany'
  | 'newGroupMany'
  | 'addToGroupMany'
  | 'removeFromGroupMany'
  | 'moveManyToNewWindow'
  | 'sleepMany'
  | 'bookmarkMany'
  | 'clearSelection'
  | 'closeMany';

export interface SelectionMenuEntry {
  action: SelectionAction;
  label: string;
  disabled?: boolean;
}

const tabsWord = (n: number) => `${n} ${n === 1 ? 'tab' : 'tabs'}`;

export function selectionMenu(
  selected: readonly MenuTab[],
  tabs: readonly MenuTab[],
  groups: number,
  activeId: number | null = null,
): (SelectionMenuEntry | null)[] {
  const n = selected.length;
  const what = tabsWord(n);
  const unpinned = selected.filter((t) => !t.pinned).length;
  const web = selected.filter((t) => /^https?:\/\//i.test(t.url)).length;
  // The active tab hands over to another one first; with every tab selected it stays awake.
  const sleepy = selected.filter((t) => !t.sleeping && (t.id !== activeId || n < tabs.length)).length;
  return [
    { action: 'reloadMany', label: `Reload ${what}` },
    { action: 'pinMany', label: `${selected.some((t) => !t.pinned) ? 'Pin' : 'Unpin'} ${what}` },
    { action: 'muteMany', label: `${selected.some((t) => !t.muted) ? 'Mute' : 'Unmute'} ${what}` },
    null,
    { action: 'newGroupMany', label: `Add ${what} to new group`, disabled: !unpinned },
    ...(groups ? [{ action: 'addToGroupMany', label: 'Add to group…', disabled: !unpinned } as const] : []),
    ...(selected.some((t) => t.group !== null) ? [{ action: 'removeFromGroupMany', label: 'Remove from group' } as const] : []),
    { action: 'moveManyToNewWindow', label: `Move ${what} to new window`, disabled: n >= tabs.length },
    null,
    { action: 'sleepMany', label: `Sleep ${what}`, disabled: !sleepy },
    { action: 'bookmarkMany', label: `Bookmark ${tabsWord(web)}`, disabled: !web },
    null,
    { action: 'clearSelection', label: 'Clear selection' },
    { action: 'closeMany', label: `Close ${what}` },
  ];
}
