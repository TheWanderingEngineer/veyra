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
  | 'favorite'
  | 'copyLink'
  | 'sendToDevice'
  | 'readingList'
  | 'close'
  | 'closeOthers'
  | 'closeBelow'
  | 'closeDuplicates';

export interface TabMenuEntry {
  action: TabAction;
  label: string;
  disabled?: boolean;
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
}

/** The page's favorites state from bookmarks.lookup; null while unknown. */
export interface FavoriteState {
  bookmarkable: boolean;
  ids: number[];
}

/** A URL without its #fragment (tabs.closeDuplicates compares URLs that way). */
const page = (url: string) => {
  const hash = url.indexOf('#');
  return hash < 0 ? url : url.slice(0, hash);
};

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
    copy: { action: 'copyLink', label: 'Copy link', disabled: !t.url },
    send: { action: 'sendToDevice', label: 'Send to device…', disabled: !/^https?:\/\//i.test(t.url) },
    close: { action: 'close', label: 'Close' },
    readingList: { action: 'readingList', label: 'Add to reading list', disabled: !/^https?:\/\//i.test(t.url) },
  } satisfies Record<string, TabMenuEntry>;
  // TAB-014: after "Rename tab…", only while the tab has a name.
  const named: TabMenuEntry[] = [common.rename, ...(t.renamed ? [{ action: 'resetName', label: 'Reset name' } as const] : [])];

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
    // tabs.sleepOthers skips pinned tabs.
    { action: 'sleepOthers', label: 'Sleep other tabs', disabled: !others.some((x) => !x.sleeping) },
    null,
    fav,
    common.copy,
    ...(canSend ? [common.send] : []),
    ...(canSaveToList ? [common.readingList] : []),
    null,
    common.close,
    // The bulk closes never close pinned tabs (PIN-001).
    { action: 'closeOthers', label: 'Close other tabs', disabled: others.length === 0 },
    { action: 'closeBelow', label: 'Close tabs below', disabled: !tabs.slice(at + 1).some((x) => !x.pinned) },
    { action: 'closeDuplicates', label: 'Close duplicate tabs', disabled: !hasDuplicates(tabs) },
  ];
}
