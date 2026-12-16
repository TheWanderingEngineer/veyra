<script lang="ts">
  // Tab context menu (TAB-006) and group menu with its name/color editor (GRP-001, GRP-005), loaded on first use
  // (lazy chunk). The entries come from tabMenuModel.ts (a pinned tab has its own, shorter menu). WAI-ARIA menu
  // pattern like the main menu: Up/Down/Home/End move, Enter/Space activate, Esc closes, Tab or a click elsewhere
  // closes. "Add to group", "Send to device" and "Close after" are submenus (UI-052): their list opens as a flyout on
  // hover (lib/submenu.ts, menu/Flyout.svelte), on a click, or with Right / Enter / Space (Left / Esc close it). Every action is a core bridge command (ui/BRIDGE.md 3.1); the
  // favorites entry uses bookmarks.lookup/.add/.remove/.restore (docs/bridge/bookmarks.md). "Copy link" and the
  // favorites entry confirm with a toast (UI-031; favorites with Undo). "Delete group" (groups.close) asks first in
  // the menu itself when it would close many tabs or the window (tabMenuModel.ts deleteGroupAsks).
  import { onMount, tick } from 'svelte';
  import { dismissible } from '../lib/dismiss';
  import { call, send, ui } from '../lib/store.svelte';
  import { colorName, paintGroupColors } from '../lib/groupColor';
  import { toast as notify } from '../lib/toast';
  import { hostOf } from '../lib/url';
  import type { Tab, TabGroup } from '../lib/types';
  import GroupColorPicker from './GroupColorPicker.svelte';
  import TabRename from './TabRename.svelte';
  import { parseLookup } from './bookmarks/lookup';
  import { field } from './bookmarks/model';
  import { deleteGroupAsks, selectionMenu, tabMenu, type FavoriteState, type SelectionAction, type TabAction } from './tabMenuModel';
  import { parseTargets, type SendTarget } from './synctabs/model';
  import { mirrorGroup, mirrorStatus, stopMirroring } from './sharedgroups/mirror.svelte';
  import { canMirror } from './sharedgroups/model';
  import { GHOST_DURATIONS } from './ghostModel';
  import { SubmenuIntent, type OpenedBy } from '../lib/submenu';
  import Flyout from './menu/Flyout.svelte';
  import { moveToSpace, newSpace, otherSpaces, spaces } from './spaces/state.svelte';
  import { parsePairs, splitCandidates, splitMenu, type SplitAction, type SplitInfo } from '../lib/splitModel';

  let {
    kind,
    id,
    x,
    y,
    editName = false,
    onRename,
    onClose,
    ids,
    onClearSelection,
  }: {
    kind: 'tab' | 'group';
    id: number;
    x: number;
    y: number;
    /** TAB-014: open on the name field (F2 on a pinned tile). */
    editName?: boolean;
    /** "Rename tab…" on a row: TabList edits the name in the row itself. */
    onRename?: (id: number) => void;
    onClose: (returnFocus: boolean) => void;
    /** TAB-011: the selected tabs (|id| among them): the menu acts on all of them (tabMenuModel selectionMenu). */
    ids?: number[];
    onClearSelection?: () => void;
  } = $props();

  interface Entry {
    label: string;
    run: () => unknown;
    disabled?: boolean;
    /** Keeps the menu open (it changes to another view). */
    keep?: boolean;
    /** Drawn in the danger color (deletes something). */
    danger?: boolean;
    /** A submenu: its list, shown as a flyout (the item shows a chevron). */
    sub?: () => (Entry | null)[];
    /** A toggle: shows a check while on (menuitemcheckbox). */
    checked?: boolean;
  }

  let menu: HTMLDivElement | undefined = $state();
  /** "group": the group menu of |groupId|; "confirm": its "Delete group?";
   *  "rename": a pinned tile's name field (TAB-014; a row edits its name in place). */
  let view = $state<'tab' | 'group' | 'confirm' | 'rename' | 'stopask'>('tab');
  let groupId = $state(0);
  // The first view; again when TabList points an open menu at another tab or group.
  $effect.pre(() => {
    view = kind === 'tab' && editName ? 'rename' : kind;
    groupId = kind === 'group' ? id : 0;
  });
  let nameInput: HTMLInputElement | undefined = $state();
  let focusName = false;

  const tab = $derived(kind === 'tab' ? ui.tabs.find((t) => t.id === id) : undefined);
  // TAB-011: several selected tabs (still open), else null; the group entries take the unpinned ones.
  const many = $derived(kind === 'tab' && ids && ids.length > 1 ? ui.tabs.filter((t) => ids.includes(t.id)) : null);
  const groupIds = $derived(many ? many.filter((t) => !t.pinned).map((t) => t.id) : [id]);
  const group = $derived(ui.groups.find((g) => g.id === groupId));
  const label = (t: Tab) => t.title.trim() || hostOf(t.url) || t.url;
  const groupName = (g: TabGroup) => g.title || `Unnamed ${colorName(g.color)} group`;

  /** "Add to new group" sent, the new group's id not known yet. */
  let pendingGroup = $state(false);

  // The tab or group went away (closed in another way): nothing to act on.
  $effect(() => {
    const ofGroup = view === 'group' || view === 'confirm' || view === 'stopask';
    if ((ofGroup ? !group : !tab) && !(view === 'group' && pendingGroup)) onClose(false);
  });

  async function addToNewGroup(mirrored = false) {
    pendingGroup = true;
    view = 'group';
    try {
      const reply = (await call('groups.create', { ids: groupIds })) as { id?: unknown };
      if (typeof reply?.id !== 'number') throw new Error('bad reply');
      groupId = reply.id;
      focusName = true;
      if (mirrored) void mirror(reply.id);
    } catch (err) {
      console.warn('[veyra]', err);
      onClose(false);
    } finally {
      pendingGroup = false;
    }
  }

  async function copyLink(url: string) {
    try {
      await navigator.clipboard.writeText(url);
    } catch {
      // Fallback for a sidebar without clipboard permission: a temporary text field and the copy command.
      const field = document.createElement('textarea');
      field.value = url;
      document.body.append(field);
      field.select();
      document.execCommand('copy');
      field.remove();
    }
    notify('Link copied');
  }

  // The page's favorites state (BMK-001), so the menu offers "Add to" or "Remove from favorites".
  let favorite: FavoriteState | null = $state.raw(null);
  const tabUrl = $derived(tab?.url ?? '');
  $effect(() => {
    const url = tabUrl;
    favorite = null;
    if (!url) return;
    call('bookmarks.lookup', { url }).then(
      (reply) => {
        if (url !== tabUrl) return;
        const r = parseLookup(reply);
        favorite = { bookmarkable: r.bookmarkable, ids: r.items.map((n) => n.id) };
      },
      () => {},
    );
  });

  // SYNC-012: the sync account's other devices, for "Send to device…" (null: unknown or none; never in private
  // windows, docs/bridge/synctabs.md).
  let targets = $state.raw<SendTarget[] | null>(null);
  $effect(() => {
    if (ui.private || kind !== 'tab') return;
    call('synctabs.devices').then(
      (reply) => {
        const r = parseTargets(reply);
        targets = r.signedIn && r.devices.length ? r.devices : null;
      },
      () => (targets = null),
    );
  });

  async function sendTo(t: Tab, d: SendTarget) {
    try {
      await call('synctabs.send', { deviceId: d.id, tabId: t.id });
      notify(`Sent to ${d.name}`);
    } catch (e) {
      failed('send the tab', e);
    }
  }

  // RL-001: the browser saves the page with its offline copy (docs/bridge/readinglist.md).
  async function saveToList(t: Tab) {
    try {
      const r = (await call('readinglist.add', { tabId: t.id })) as { created?: unknown };
      notify(r?.created === false ? 'Already in your reading list' : 'Added to reading list');
    } catch (e) {
      failed('add the page to the reading list', e);
    }
  }

  const failed = (what: string, e: unknown) =>
    notify(`Could not ${what} (${e instanceof Error ? e.message : String(e)})`, { kind: 'error' });

  async function toggleFavorite(t: Tab) {
    const ids = favorite?.ids ?? [];
    if (ids.length) {
      try {
        // Every bookmark of the URL goes to Recently deleted; Undo restores them.
        const removed = field((await call('bookmarks.remove', { ids })) as unknown, 'removed');
        const undo = () => call('bookmarks.restore', { ids: removed }).catch(() => {});
        notify('Removed from favorites', { action: Array.isArray(removed) && removed.length ? { label: 'Undo', run: undo } : undefined });
      } catch (e) {
        failed('remove the favorite', e);
      }
      return;
    }
    try {
      // The page's own title, not a name the user gave the tab (TAB-014).
      const bid = ((await call('bookmarks.add', { url: t.url, title: t.pageTitle?.trim() || label(t) })) as { id?: unknown })?.id;
      const undo = () => call('bookmarks.remove', { ids: [bid] }).catch(() => {});
      notify('Added to favorites', { action: typeof bid === 'number' ? { label: 'Undo', run: undo } : undefined });
    } catch (e) {
      failed('add the page to favorites', e);
    }
  }

  // WS-002: "Move to space ▸" (the other spaces, then a new one); spaces/host.ts fills |spaces| (never in private
  // windows). Only with two spaces or more: until the user adds one, the menu stays as it was.
  function spaceEntry(target: { ids?: number[]; group?: number }): Entry[] {
    if (ui.private || spaces.spaces.length < 2) return [];
    return [
      {
        label: 'Move to space',
        run: () => {},
        sub: () => [
          ...otherSpaces().map((s) => ({ label: s.icon ? `${s.icon}  ${s.name}` : s.name, run: () => moveToSpace(s.id, target) })),
          ...(otherSpaces().length ? [null] : []),
          {
            label: 'New space',
            run: () => newSpace({ ids: target.group ? ui.tabs.filter((x) => x.group === target.group).map((x) => x.id) : target.ids }),
          },
        ],
      },
    ];
  }

  function tabEntries(t: Tab): (Entry | null)[] {
    const run: Record<TabAction, () => unknown> = {
      newBelow: () => send('tabs.newBelow', { id }),
      reload: () => send('tabs.reload', { id }),
      duplicate: () => send('tabs.duplicate', { id }),
      rename: () => (t.pinned || !onRename ? (view = 'rename') : onRename(id)),
      resetName: () => send('tabs.rename', { id, name: '' }),
      pin: () => send('tabs.pin', { id, pinned: !t.pinned }),
      mute: () => send('tabs.mute', { id, muted: !t.muted }),
      newGroup: () => addToNewGroup(),
      addToGroup: () => {},
      removeFromGroup: () => send('groups.removeTabs', { ids: [id] }),
      moveToNewWindow: () => send('tabs.moveToNewWindow', { ids: [id] }),
      sleep: () => send('tabs.sleep', { id }),
      sleepOthers: () => send('tabs.sleepOthers', { id }),
      keepAwake: () => send('tabs.keepAwake', { id, on: !t.keepAwake }),
      favorite: () => toggleFavorite(t),
      copyLink: () => copyLink(t.url),
      sendToDevice: () => {},
      readingList: () => saveToList(t),
      ghost: () => send('tabs.setGhost', { id, ghost: !t.ghost }),
      ghostTime: () => {},
      close: () => send('tabs.close', { id }),
      closeOthers: () => send('tabs.closeOthers', { id }),
      closeAbove: () => send('tabs.closeAbove', { id }),
      closeBelow: () => send('tabs.closeBelow', { id }),
      closeDuplicates: () => send('tabs.closeDuplicates', { id }),
    };
    const subs: Partial<Record<TabAction, () => (Entry | null)[]>> = {
      addToGroup: () => groupList(t),
      sendToDevice: () => deviceList(t),
      ghostTime: ghostTimes,
    };
    const others = ui.groups.filter((g) => g.id !== t.group).length;
    const mirrored = !!ui.groups.find((g) => g.id === t.group)?.mirrored;
    return tabMenu(t, ui.tabs, others, favorite, !!targets, !ui.private, !mirrored).flatMap((e) =>
      e
        ? [
            {
              ...e,
              run: run[e.action],
              keep: e.action === 'newGroup' || (e.action === 'rename' && (t.pinned || !onRename)),
              sub: subs[e.action],
            },
            // Mirrored tab groups (docs/bridge/sharedgroups.md): right after "Add to new group", while they sync.
            ...(e.action === 'newGroup' && mirrorOffer
              ? [{ label: 'Add to new mirrored group', run: () => addToNewGroup(true), keep: true }]
              : []),
            ...(e.action === 'moveToNewWindow' ? spaceEntry({ ids: [id] }) : []),
            // WS-001 split view: after "Move to new window".
            ...(e.action === 'moveToNewWindow' ? splitEntries(t) : []),
          ]
        : [null],
    );
  }

  // WS-001 split view (lib/splitModel.ts, docs/bridge/splitview.md): the pairs come from split.state.
  let pairs = $state.raw<Map<number, SplitInfo>>(new Map());
  onMount(() => {
    call('split.state').then((r) => (pairs = parsePairs(r)), () => {});
  });
  function splitEntries(t: Tab): Entry[] {
    const pair = pairs.get(t.id);
    const run: Record<SplitAction, () => unknown> = {
      open: () => send('split.open', { id }),
      with: () => {},
      swap: () => send('split.swap', { id }),
      orientation: () => send('split.orientation', { id, vertical: !pair?.vertical }),
      separate: () => send('split.separate', { id }),
    };
    const others = () => splitCandidates(t, ui.tabs).map((x) => ({ label: label(x), run: () => send('split.open', { id, with: x.id }) }));
    return splitMenu(t, ui.tabs, pairs).map((e) => ({ label: e.label, run: run[e.action], sub: e.action === 'with' ? others : undefined }));
  }

  // Mirrored tab groups: offered in normal windows while they sync and there is room for one more.
  const mirror0 = $derived(ui.private ? null : mirrorStatus());
  const mirrorOffer = $derived(!!mirror0 && mirror0.syncing && canMirror(mirror0));
  async function mirror(gid: number) {
    const problem = await mirrorGroup(gid);
    if (problem) notify(problem, { kind: 'error' });
  }

  // TAB-011: every bookmark goes in one go; Undo removes them all.
  async function bookmarkAll(list: Tab[]) {
    const added: number[] = [];
    for (const t of list.filter((x) => /^https?:\/\//i.test(x.url))) {
      try {
        const bid = ((await call('bookmarks.add', { url: t.url, title: t.pageTitle?.trim() || label(t) })) as { id?: unknown })?.id;
        if (typeof bid === 'number') added.push(bid);
      } catch (e) {
        failed('add a bookmark', e);
        break;
      }
    }
    if (!added.length) return;
    const undo = () => call('bookmarks.remove', { ids: added }).catch(() => {});
    notify(`Bookmarked ${added.length} ${added.length === 1 ? 'page' : 'pages'}`, { action: { label: 'Undo', run: undo } });
  }

  function selectionEntries(list: Tab[]): (Entry | null)[] {
    const all = list.map((t) => t.id);
    const run: Record<SelectionAction, () => unknown> = {
      reloadMany: () => all.forEach((x) => send('tabs.reload', { id: x })),
      pinMany: () => send('tabs.pinMany', { ids: all, pinned: list.some((t) => !t.pinned) }),
      muteMany: () => send('tabs.muteMany', { ids: all, muted: list.some((t) => !t.muted) }),
      newGroupMany: () => addToNewGroup(),
      addToGroupMany: () => {},
      removeFromGroupMany: () => send('groups.removeTabs', { ids: list.filter((t) => t.group !== null).map((t) => t.id) }),
      moveManyToNewWindow: () => send('tabs.moveToNewWindow', { ids: all }),
      sleepMany: () => send('tabs.sleepMany', { ids: all }),
      bookmarkMany: () => bookmarkAll(list),
      clearSelection: () => onClearSelection?.(),
      closeMany: () => send('tabs.closeMany', { ids: all }),
    };
    return selectionMenu(list, ui.tabs, ui.groups.length, ui.activeId).flatMap((e) =>
      e
        ? [
            {
              ...e,
              run: run[e.action],
              keep: e.action === 'newGroupMany',
              sub: e.action === 'addToGroupMany' ? () => groupList(list[0]!) : undefined,
            },
            ...(e.action === 'moveManyToNewWindow' ? spaceEntry({ ids: all }) : []),
          ]
        : [null],
    );
  }

  const groupSize = (g: TabGroup) => ui.tabs.filter((t) => t.group === g.id).length;
  const holdsAll = (g: TabGroup) => ui.tabs.every((t) => t.group === g.id);

  function groupEntries(g: TabGroup): (Entry | null)[] {
    const all = holdsAll(g);
    const remove = () => send('groups.close', { id: g.id });
    // A mirrored group: ungrouping stops mirroring first (kept on the other devices), and deleting closes it on
    // every device, so it always asks.
    const ungroup = () => {
      if (g.mirrored) stopMirroring(g.id, false);
      send('groups.ungroup', { id: g.id });
    };
    return [
      { label: 'New tab in group', run: () => send('groups.newTab', { id: g.id }) },
      { label: g.collapsed ? 'Expand group' : 'Collapse group', run: () => send('groups.update', { id: g.id, collapsed: !g.collapsed }) },
      { label: 'Ungroup', run: ungroup },
      { label: 'Move group to new window', run: () => send('groups.moveToNewWindow', { id: g.id }), disabled: all },
      ...spaceEntry({ group: g.id }),
      ...(g.mirrored
        ? [{ label: 'Stop mirroring…', run: () => (view = 'stopask'), keep: true }]
        : mirrorOffer
          ? [{ label: 'Mirror on all devices', run: () => mirror(g.id) }]
          : []),
      null,
      // Groups are kept (saved with the session), so this is "Delete": the group and its tabs go (groups.close).
      g.mirrored || deleteGroupAsks(g.id, ui.tabs)
        ? { label: 'Delete group', run: () => (view = 'confirm'), keep: true, danger: true }
        : { label: 'Delete group', run: remove, danger: true },
    ];
  }

  /** The question before a "Delete group" that closes many tabs or the window; the focus starts on "Cancel". */
  function confirmEntries(g: TabGroup): (Entry | null)[] {
    const n = groupSize(g);
    return [
      {
        label: `Delete and close ${n} ${n === 1 ? 'tab' : 'tabs'}${g.mirrored ? ' everywhere' : ''}`,
        run: () => send('groups.close', { id: g.id }),
        danger: true,
      },
      { label: 'Cancel', run: () => (view = 'group'), keep: true },
    ];
  }

  /** "Stop mirroring…": the group stays here as a normal group; on the other devices it is kept or closed. */
  function stopEntries(g: TabGroup): (Entry | null)[] {
    return [
      { label: 'Keep it on other devices', run: () => stopMirroring(g.id, false) },
      { label: 'Close it on other devices', run: () => stopMirroring(g.id, true), danger: true },
      { label: 'Cancel', run: () => (view = 'group'), keep: true },
    ];
  }

  /** "Add to group": the groups (all of them for a selection, else the others). */
  const groupList = (t: Tab): (Entry | null)[] =>
    ui.groups
      .filter((g) => many || g.id !== t.group)
      .map((g) => ({ label: groupName(g), run: () => send('groups.addTabs', { id: g.id, ids: groupIds }) }));

  /** "Send to device": the sync account's other devices. */
  const deviceList = (t: Tab): (Entry | null)[] => (targets ?? []).map((d) => ({ label: d.name, run: () => sendTo(t, d) }));

  // TAB-016: "Undo <last tab change>" first in the tab, selection and group menus while there is one.
  let undoLabel = $state('');
  onMount(() => {
    call('tabs.undoState').then(
      (r) => {
        const s = r as { canUndo?: unknown; label?: unknown };
        undoLabel = s?.canUndo === true && typeof s.label === 'string' ? s.label.slice(0, 80) : '';
      },
      () => {},
    );
  });
  const undoFirst = (list: (Entry | null)[]): (Entry | null)[] =>
    undoLabel ? [{ label: undoLabel, run: () => send('tabs.undo', {}) }, null, ...list] : list;

  /** TAB-017 "Close after…": the ghost tab's own duration, or the one from Settings. */
  const ghostTimes = (): (Entry | null)[] => [
    { label: 'As set in Settings', run: () => send('tabs.setGhost', { id, ghost: true, minutes: 0 }) },
    null,
    ...GHOST_DURATIONS.map((d) => ({ label: d.label, run: () => send('tabs.setGhost', { id, ghost: true, minutes: d.minutes }) })),
  ];

  const entries: (Entry | null)[] = $derived(
    view === 'tab' && tab
      ? undoFirst(many ? selectionEntries(many) : tabEntries(tab))
      : view === 'group' && group
          ? undoFirst(groupEntries(group))
          : view === 'confirm' && group
            ? confirmEntries(group)
            : view === 'stopask' && group
              ? stopEntries(group)
              : [], // "rename": the field only.
  );

  $effect(() => {
    void group;
    paintGroupColors(menu);
  });

  const items = () => [...(menu?.querySelectorAll<HTMLElement>('[role^="menuitem"]:not([aria-disabled="true"])') ?? [])];
  /** Where a view's focus starts: its first item ("Cancel", the last one, when asking before a delete). */
  const first = () => (view === 'confirm' || view === 'stopask' ? items().at(-1) : items()[0]);

  // VT-002: opened from the icon rail, the panel opens over the page while the menu is open (the browser process,
  // on sidebar.popup) and the tab list lays out again at full width: the menu moves next to its row there.
  const fromRail = ui.rail;

  /** Places the menu at the pointer (opened from the rail: next to its row), inside the sidebar. */
  function place() {
    const el = menu;
    if (!el) return;
    let left = x;
    let top = y;
    const row = fromRail && !ui.rail ? document.querySelector<HTMLElement>(`.scroller [data-key="${kind[0]}${id}"]`) : null;
    if (row) {
      row.scrollIntoView({ block: 'nearest' });
      const r = row.getBoundingClientRect();
      left = r.left + 24;
      top = r.bottom;
    }
    const w = el.offsetWidth;
    const h = el.offsetHeight;
    const up = top + h > innerHeight - 4;
    const at = Math.max(4, Math.min(left, innerWidth - w - 4));
    el.style.left = `${at}px`;
    el.style.top = `${up ? Math.max(4, top - h) : top}px`;
    // It grows from the pointer (app.css arrival): its top corner, or the bottom one when it opens upwards.
    el.style.transformOrigin = `${Math.min(w, Math.max(0, left - at))}px ${up ? '100%' : '0'}`;
    el.style.setProperty('--pop-from', up ? '4px' : '-4px');
  }

  // On every view and target: placed, the first item (or the name field) focused.
  $effect(() => {
    void view;
    void group?.id;
    void x;
    void y;
    void ui.rail;
    const el = menu;
    if (!el) return;
    void tick().then(() => {
      place();
      if (focusName && nameInput) {
        focusName = false;
        nameInput.focus();
      } else if (!el.contains(document.activeElement)) {
        first()?.focus();
      }
    });
  });

  function choose(entry: Entry) {
    if (entry.disabled) return;
    void entry.run();
    if (!entry.keep) onClose(false);
    else void tick().then(() => first()?.focus());
  }

  // ---- Submenus (UI-052). The hover intent numbers every row of the menu (rows(), disabled ones too); a row with a
  // submenu carries data-entry, its index in |entries|.
  const rows = () => [...(menu?.querySelectorAll<HTMLElement>('[role^="menuitem"]') ?? [])];
  let subIdx = $state(-1);
  let subAnchor = $state<HTMLElement | null>(null);
  let subFocus = $state(false);
  let flyout: HTMLDivElement | undefined = $state();
  const intent = new SubmenuIntent({
    onOpen: (i, by) => openSub(rows()[i], by),
    onClose: () => {
      subIdx = -1;
      subAnchor = null;
    },
    subRect: () => flyout?.getBoundingClientRect() ?? null,
  });
  $effect(() => () => intent.dispose());
  const subEntry = $derived(subIdx >= 0 ? entries[subIdx] : null);
  const subList = $derived(subEntry?.sub ? subEntry.sub() : null);
  // The menu changed under an open submenu (another view, the tab went away, its item left the list): closed.
  $effect(() => {
    if (subIdx >= 0 && (!subEntry?.sub || subEntry.disabled || !subAnchor?.isConnected)) intent.close();
  });
  $effect(() => {
    void view;
    intent.close();
  });

  function openSub(row: HTMLElement | undefined, by: OpenedBy) {
    const at = Number(row?.dataset.entry ?? -1);
    if (!row || !entries[at]?.sub || entries[at]?.disabled) return intent.close();
    subFocus = by === 'key';
    if (subIdx === at) {
      if (by === 'key') flyout?.querySelector<HTMLElement>('[role^="menuitem"]:not([aria-disabled="true"])')?.focus();
      return;
    }
    subIdx = at;
    subAnchor = row;
  }

  /** The pointer over the menu: which row (and whether it has a submenu), for the hover intent. */
  function onMenuPointer(e: PointerEvent) {
    const row = (e.target as Element | null)?.closest<HTMLElement>('[role^="menuitem"]');
    const i = row && menu?.contains(row) ? rows().indexOf(row) : -1;
    if (i < 0) return intent.leave();
    const entry = entries[Number(row!.dataset.entry ?? -1)];
    intent.pointer(i, !!entry?.sub && !entry.disabled, { x: e.clientX, y: e.clientY });
  }

  /** A click (or Enter / Space) on a row with a submenu: opened at once; the keys move the focus into it. */
  function clickSub(e: MouseEvent, entry: Entry) {
    if (entry.disabled) return;
    intent.openNow(rows().indexOf(e.currentTarget as HTMLElement), e.detail === 0 ? 'key' : 'click');
  }

  function onKeydown(e: KeyboardEvent) {
    const inField = e.target instanceof HTMLInputElement;
    const all = items();
    const i = all.indexOf(document.activeElement as HTMLElement);
    let next = -1;
    switch (e.key) {
      case 'ArrowDown':
        intent.close();
        next = (i + 1) % all.length;
        break;
      case 'ArrowUp':
        intent.close();
        next = (i - 1 + all.length) % all.length;
        break;
      case 'Home':
        if (inField) return;
        intent.close();
        next = 0;
        break;
      case 'End':
        if (inField) return;
        intent.close();
        next = all.length - 1;
        break;
      case 'ArrowRight': {
        if (inField || i < 0) return;
        const entry = entries[Number(all[i]!.dataset.entry ?? -1)];
        if (!entry?.sub) return;
        e.preventDefault();
        intent.openNow(rows().indexOf(all[i]!), 'key');
        return;
      }
      case 'Escape':
        e.preventDefault();
        if (subIdx >= 0) {
          intent.close();
          return;
        }
        if (view === 'confirm' || view === 'stopask') {
          view = 'group';
          return;
        }
        onClose(true);
        return;
      case 'Tab': {
        // The group editor's fields (name, color radio group, custom color) are tab stops, then the entries.
        const stops = [...(menu?.querySelectorAll<HTMLElement>('.editor input, .editor [tabindex="0"]') ?? [])];
        const at = stops.indexOf(e.target as HTMLElement);
        const to =
          at >= 0 ? (e.shiftKey ? stops[at - 1] : (stops[at + 1] ?? all[0])) : e.shiftKey && i >= 0 ? stops.at(-1) : undefined;
        if (!to) return onClose(false);
        e.preventDefault();
        to.focus();
        return;
      }
      default:
        return;
    }
    e.preventDefault();
    all[next]?.focus();
  }

  function onPointerDown(e: PointerEvent) {
    if (!menu?.contains(e.target as Node) && !flyout?.contains(e.target as Node)) onClose(false);
  }
  // Presses in the page, on the frame, in other windows (lib/dismiss.ts).
  onMount(() => dismissible(() => onClose(false)));

  function rename(g: TabGroup, value: string) {
    if (value !== g.title) send('groups.update', { id: g.id, title: value });
  }
</script>

<!-- The view widens once the panel opened over the page (VT-002): placed again. -->
<svelte:window onpointerdown={onPointerDown} onblur={() => onClose(false)} onresize={place} />

<!-- svelte-ignore a11y_no_noninteractive_element_interactions -->
<div
  bind:this={menu}
  class="menu"
  role="menu"
  tabindex="-1"
  aria-label={view === 'rename' && tab
    ? `Rename tab ${label(tab)}`
    : view === 'confirm'
    ? `Delete group ${group ? groupName(group) : ''}?`
    : view === 'stopask'
    ? `Stop mirroring ${group ? groupName(group) : ''}?`
    : view === 'group'
      ? `Group ${group ? groupName(group) : ''}`
      : many
        ? `${many.length} selected tabs`
      : tab
        ? `Tab ${label(tab)}`
        : 'Tab'}
  aria-describedby={view === 'confirm' || view === 'stopask' ? 'tab-menu-ask' : undefined}
  onkeydown={onKeydown}
  onpointermove={onMenuPointer}
  onpointerover={onMenuPointer}
  onpointerleave={() => intent.leave()}
>
  {#if view === 'rename' && tab}
    <div class="editor">
      <TabRename {tab} wide onDone={(key) => onClose(key)} />
    </div>
  {:else if view === 'confirm' && group}
    {@const n = groupSize(group)}
    <p class="ask" id="tab-menu-ask">
      Delete “{groupName(group)}” and close its {n} {n === 1 ? 'tab' : 'tabs'}{group.mirrored ? ' on all your devices' : ''}?{holdsAll(group)
        ? ' This closes the window.'
        : ''}
    </p>
  {:else if view === 'stopask' && group}
    <p class="ask" id="tab-menu-ask">
      Stop mirroring “{groupName(group)}”? It stays here as a normal group. What about your other devices?
    </p>
  {:else if view === 'group' && group}
    <div class="editor">
      <input
        bind:this={nameInput}
        type="text"
        maxlength="64"
        placeholder="Name this group"
        aria-label="Group name"
        value={group.title}
        onchange={(e) => rename(group, e.currentTarget.value)}
        onkeydown={(e) => {
          if (e.key === 'Enter') {
            rename(group, e.currentTarget.value);
            onClose(true);
          }
        }}
      />
      <GroupColorPicker {group} />
    </div>
    <hr />
  {:else if view === 'group'}
    <p class="wait">Creating group…</p>
  {/if}
  {#each entries as entry, i (entry ? entry.label : `sep${i}`)}
    {#if entry}
      {@render row(entry, i, false)}
    {:else}
      <hr />
    {/if}
  {/each}
</div>

{#snippet row(entry: Entry, i: number, inFlyout: boolean)}
  {@const sub = !inFlyout && !!entry.sub}
  <button
    type="button"
    role={entry.checked === undefined ? 'menuitem' : 'menuitemcheckbox'}
    tabindex="-1"
    data-entry={inFlyout ? undefined : i}
    aria-disabled={entry.disabled ? 'true' : undefined}
    aria-checked={entry.checked === undefined ? undefined : entry.checked}
    aria-haspopup={sub ? 'menu' : undefined}
    aria-expanded={sub ? subIdx === i : undefined}
    aria-controls={sub && subIdx === i ? 'tab-flyout' : undefined}
    class:disabled={entry.disabled}
    class:danger={entry.danger}
    onclick={(e) => (sub ? clickSub(e, entry) : choose(entry))}
    ><span>{entry.label}</span>{#if sub}<svg class="icon chev" width="14" height="14" viewBox="0 0 24 24" aria-hidden="true"
        ><path d="M9 6l6 6-6 6" /></svg
      >{/if}{#if entry.checked}<svg class="icon check" width="14" height="14" viewBox="0 0 24 24" aria-hidden="true"
        ><path d="M5 12.5l4.5 4.5L19 7.5" /></svg
      >{/if}</button
  >
{/snippet}

<!-- A submenu's list (UI-052). Device names ("Send to device…") may repeat: the position is part of the key. -->
{#if subEntry && subList && subAnchor && menu}
  <Flyout
    onElement={(el, on) => (flyout = on ? el : flyout === el ? undefined : flyout)}
    id="tab-flyout"
    class="tab-flyout"
    anchor={subAnchor}
    {menu}
    label={subEntry.label.replace(/…$/, '')}
    focus={subFocus}
    onClose={() => intent.close()}
    onTab={() => onClose(false)}
    onEnter={() => intent.enterSub()}
  >
    {#each subList as entry, i (entry ? `${i}:${entry.label}` : `sep${i}`)}
      {#if entry}
        {@render row(entry, i, true)}
      {:else}
        <hr />
      {/if}
    {/each}
    {#if !subList.length}<p class="wait">Nothing to show</p>{/if}
  </Flyout>
{/if}

<style>
  /* A raised sheet like the main menu (docs/design/REDESIGN.md, "Menus"), placed at the pointer and growing from it
     (place() sets the transform origin for app.css's arrival). */
  .menu {
    position: fixed;
    left: 0;
    top: 0;
    z-index: 10;
    width: min(232px, calc(100vw - 8px)); /* Fits the narrowest sidebar (200 px, VT-002). */
    max-height: calc(100vh - 8px);
    overflow-y: auto;
    padding: var(--space-1);
    border: var(--border-w) solid var(--border);
    border-radius: var(--radius-lg);
    background: var(--surface-raised);
    box-shadow: var(--rim), var(--shadow-popover);
    scrollbar-width: thin;
    scrollbar-color: var(--border-strong) transparent;
  }
  .menu:focus-visible {
    outline: none;
  }
  /* A long label wraps (narrow sidebar) instead of running into the next item. */
  button[role^='menuitem'] {
    display: flex;
    align-items: center;
    gap: var(--space-2);
    width: 100%;
    min-height: 30px;
    padding: 5px 10px;
    line-height: 1.3;
    border-radius: var(--radius-md);
    color: var(--text-primary);
    text-align: left;
    transition:
      background-color var(--motion-micro) var(--ease-standard),
      scale var(--motion-standard) var(--ease-spring);
  }
  button[role^='menuitem'] > span {
    flex: 1;
    min-width: 0;
  }
  button[role^='menuitem']:hover,
  button[role^='menuitem']:focus-visible {
    background: var(--surface-hover);
    transition-duration: var(--motion-instant), var(--motion-standard);
  }
  button[role^='menuitem']:active:not(.disabled) {
    background: var(--surface-pressed);
    scale: 0.985;
  }
  button[role^='menuitem']:focus-visible {
    outline: none;
    box-shadow: inset 0 0 0 var(--focus-w) var(--focus-ring);
  }
  button.disabled {
    color: var(--text-disabled);
  }
  button.disabled:hover {
    background: none;
  }
  button.danger {
    color: var(--danger);
  }
  button.danger:is(:hover, :focus-visible) {
    background: color-mix(in oklab, var(--danger) 10%, transparent);
  }
  /* A row whose submenu is open stays lit while the pointer is in the flyout. */
  button[aria-expanded='true'] {
    background: var(--surface-hover);
  }
  button[aria-expanded='true'] .chev {
    color: var(--text-secondary);
  }
  .chev {
    flex: none;
    margin: 0 -2px;
    color: var(--text-tertiary);
  }
  button:is(:hover, :focus-visible) .chev {
    color: var(--text-secondary);
  }
  /* A toggle that is on (MEM-009 "Never sleep this tab"): a check at the end, in the accent color. */
  .check {
    flex: none;
    margin: 0 -2px;
    color: var(--accent);
    stroke-width: 2.25;
  }
  hr {
    height: 1px;
    margin: var(--space-1) 10px;
    border: 0;
    background: var(--border);
  }
  /* The group's name and color (and a pinned tile's name): a field with the focus halo, the swatches under it. */
  .editor {
    padding: 6px 6px var(--space-1);
  }
  input {
    width: 100%;
    height: var(--control-h);
    padding: 0 10px;
    border: 0;
    border-radius: var(--radius-md);
    outline: none;
    background: var(--surface);
    box-shadow: inset 0 0 0 var(--border-w) var(--border-strong);
    font-weight: var(--weight-medium);
    user-select: text;
    transition: box-shadow var(--motion-micro) var(--ease-standard);
  }
  input::placeholder {
    color: var(--text-secondary);
    font-weight: var(--weight-regular);
  }
  input:focus-visible {
    box-shadow:
      inset 0 0 0 1.5px var(--focus-ring),
      0 0 0 3px color-mix(in oklab, var(--focus-ring) 24%, transparent);
  }
  .wait,
  .ask {
    margin: var(--space-2) 10px;
    color: var(--text-secondary);
  }
  .ask {
    margin-bottom: 6px;
    color: var(--text-primary);
    line-height: 1.4;
    overflow-wrap: anywhere;
  }
  @media (forced-colors: active) {
    button[role^='menuitem']:hover,
    button[role^='menuitem']:focus-visible {
      outline: 2px solid Highlight;
    }
    input:focus-visible {
      outline: 2px solid Highlight;
    }
  }
</style>