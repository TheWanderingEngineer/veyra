<script lang="ts">
  // Vertical tab list (VT-001, VT-003): pinned tabs as an icon grid at the top (PIN-001), the "New tab" button, then
  // the other tabs, with
  // groups as collapsible blocks (GRP-001/002): a header row and its tabs share a tint of the group color, a rail and
  // one rounded outline; a click on the header toggles it. The group look and the header's contents are
  // GroupHead.svelte, a lazy chunk loaded once the window has a group (the sidebar's CSS budget). Drag and drop
  // (TAB-001, GRP-003) is lib/tabDrag.ts and the tab/group menu (TAB-006, GRP-005) TabMenu.svelte, one lazy chunk
  // (lib/tabExtras.ts) loaded on first use. ARIA: a flat tree (aria-level) of tiles, rows and group headers with one
  // roving tabindex (Up/Down/Home/End, Enter/Space, Delete closes, the context-menu key or Shift+F10 opens the menu;
  // on a header Right/Left expand/collapse and F2 renames it; Left on a group's tab goes to its header). Renaming a tab
  // (TAB-014): F2, a double-click on its title or the menu's "Rename tab…" puts the name field (TabRename.svelte, same
  // chunk) in place of the row's title; a pinned tile has no room for it and opens it in its menu.
  // Tabs pack (lib/tabsPlus.svelte.ts, lazy): hover cards (TAB-008), several selected tabs (TAB-011: Ctrl/Cmd-click,
  // Shift-click, Shift+Up/Down, Esc clears; the menu and a drag act on all of them) and the "Already open" notice.
  import { tick } from 'svelte';
  import Favicon from './Favicon.svelte';
  import Icon from './Icon.svelte';
  import { onFeatureEvent, send, ui } from '../lib/store.svelte';
  import { tabFlip, tabIn, tabOut } from '../lib/motion';
  import { colorName, paintGroupColors } from '../lib/groupColor';
  import { hostOf } from '../lib/url';
  import type { Row } from '../lib/tabDrag';
  import type { Tab, TabGroup } from '../lib/types';

  const isMac = /Mac/i.test(navigator.platform);

  let scroller: HTMLDivElement | undefined = $state();
  let list: HTMLDivElement | undefined = $state();
  let newTabButton: HTMLButtonElement | undefined = $state();
  /** Element that owns the roving tabindex (last focused), falling back to the active tab. */
  let focusedKey: string | null = $state(null);
  let pendingFocus: { key: string; index: number } | null = null;

  /** While dragging (and until the next snapshot): the tabs as they will be after the drop. */
  let preview: Tab[] | null = $state.raw(null);
  let dragging = false;
  const tabs = $derived(preview ?? ui.tabs);

  function buildRows(from: Tab[]): Row[] {
    const out: Row[] = [];
    let last = 0;
    let pos = 0;
    let size = 0;
    for (const t of from) {
      if (t.pinned) continue;
      const g = ui.groups.find((x) => x.id === t.group);
      if (g && g.id !== last) {
        size = from.filter((x) => x.group === g.id).length;
        pos = 0;
        out.push({ key: `g${g.id}`, head: g, count: size });
      }
      last = g?.id ?? 0;
      pos++;
      if (!g?.collapsed) out.push({ key: `t${t.id}`, tab: t, group: g ?? null, pos, size });
    }
    return out;
  }

  // Group headers and the group look (lazy, loaded with the first group; its rows wait for it).
  let GroupHead = $state.raw<typeof import('./GroupHead.svelte').default | null>(null);
  $effect(() => {
    if (ui.groups.length && !GroupHead) void import('./GroupHead.svelte').then((m) => (GroupHead = m.default));
  });

  const pinned = $derived(tabs.filter((t) => t.pinned));
  const rows = $derived(buildRows(tabs));
  /** Pinned tiles first, then the rows: the tree items, in order. */
  const keys = $derived([...pinned.map((t) => `t${t.id}`), ...rows.map((r) => r.key)]);
  /**
   * What the list draws: the tiles, the "New tab" row (NEW: a button, not a tree item, between the tiles and the
   * rows, so it is always near the top), then the rows. One keyed list, so a tile dragged into the rows (or back)
   * stays the same element and the rows below slide when the button moves.
   */
  const NEW = 'new';
  const items: (Row | { key: typeof NEW })[] = $derived([
    ...pinned.map((t) => ({ key: `t${t.id}`, tab: t, group: null })),
    { key: NEW },
    ...rows,
  ]);
  // Tabs pack: the selected tab ids (TAB-011, two or more, or none) and whether hover cards replace the tooltips.
  let sel: number[] = $state.raw([]);
  let cards = $state(false);
  const plus = () => import('../lib/tabsPlus.svelte');
  const plusHost = () =>
    scroller && { scroller, keys: () => keys, cards: (on: boolean) => (cards = on), get: () => sel, set: (s: number[]) => (sel = s) };
  const clearSel = () => (sel = []);
  const rovingKey = $derived(focusedKey && keys.includes(focusedKey) ? focusedKey : keys.includes(`t${ui.activeId}`) ? `t${ui.activeId}` : keys[0]);

  const label = (t: Tab) => t.title.trim() || hostOf(t.url) || t.url || 'New Tab';
  const groupName = (g: TabGroup) => g.title || `${colorName(g.color)} group`;
  // A renamed tab (TAB-014) says so here only (no mark in the row): its name, then the page's own title.
  // TAB-018: a shortened title shows in full (pageTitle). TAB-017's ghost mark is PanelChrome's (lazy).
  const tooltip = (t: Tab) => {
    const host = hostOf(t.url);
    const name = label(t);
    return (t.renamed ? `${name}\nRenamed · page: ${t.pageTitle || t.url}` : t.pageTitle || name) + (host && host !== name ? `\n${host}` : '');
  };

  function focusKey(key: string | undefined): void {
    if (!key) return;
    focusedKey = key;
    scroller?.querySelector<HTMLElement>(`[data-key="${key}"]`)?.focus();
  }

  function activate(id: number): void {
    focusedKey = `t${id}`;
    if (id !== ui.activeId) send('tabs.activate', { id });
  }

  /** Ids already sent to tabs.close; repeated clicks before the next snapshot are ignored. */
  const closing = new Set<number>();

  function close(id: number): void {
    if (closing.has(id)) return;
    closing.add(id);
    if (scroller?.contains(document.activeElement)) pendingFocus = { key: `t${id}`, index: keys.indexOf(`t${id}`) };
    void send('tabs.close', { id }).then(() => closing.delete(id));
  }

  $effect(() => {
    const k = keys;
    if (!pendingFocus || k.includes(pendingFocus.key)) return;
    const index = Math.min(pendingFocus.index, k.length - 1);
    pendingFocus = null;
    if (index >= 0) focusKey(k[index]);
    else newTabButton?.focus();
  });

  // A new snapshot replaces the preview of a finished drop.
  let lastSnapshot = ui.tabs;
  $effect(() => {
    if (ui.tabs === lastSnapshot) return;
    lastSnapshot = ui.tabs;
    if (!dragging) preview = null;
  });

  $effect(() => {
    void rows;
    paintGroupColors(list);
  });

  function press(e: PointerEvent, kind: 'tab' | 'group', id: number): void {
    if (!scroller) return;
    const host = {
      scroller,
      list,
      buildRows,
      selection: kind === 'tab' && sel.includes(id) ? sel : undefined, // TAB-011: dragged together.
      setPreview: (t: Tab[] | null, d: boolean) => {
        preview = t;
        dragging = d;
      },
    };
    void import('../lib/tabExtras').then((m) => m.startDrag(host, e, kind, id));
  }

  // Context menus (lazy chunk).
  let Menu = $state.raw<typeof import('../lib/tabExtras').TabMenu | null>(null);
  let menu: { kind: 'tab' | 'group'; id: number; x: number; y: number; rename?: boolean; ids?: number[] } | null = $state(null);

  async function openMenu(kind: 'tab' | 'group', id: number, x: number, y: number, rename = false) {
    Menu ??= (await import('../lib/tabExtras')).TabMenu;
    // TAB-011: on a selected tab the menu is the selection's; on another tab the selection goes.
    const many = kind === 'tab' && sel.includes(id) ? sel : undefined;
    if (kind === 'tab' && !many) clearSel();
    menu = { kind, id, x, y, rename, ids: many }; // An open menu switches to the new target.
  }

  // TAB-014: the name field (lazy chunk) in place of a row's title; a pinned tile opens it in its menu.
  const rename = (id: number) => void import('../lib/tabExtras').then((m) => m.renameTab(scroller, id, openMenu));
  // The palette's "Rename tab" (tab.rename): the native side names the tab.
  $effect(() => onFeatureEvent('tabs.rename', (d) => rename(Number(d.id))));
  function closeMenu(returnFocus: boolean) {
    const key = menu && `${menu.kind[0]}${menu.id}`;
    menu = null;
    if (returnFocus && key) void tick().then(() => focusKey(key));
  }

  // Events of tiles, rows, group headers and their buttons, delegated to the scroller (one set of listeners
  // instead of seven per row). A row is found by its data-key ("t<tab id>" / "g<group id>"), a button by data-act.
  $effect(() => {
    const el = scroller;
    if (!el) return;
    const find = (e: Event) => {
      const t = e.target as Element;
      const row = t.closest<HTMLElement>('[data-key]');
      const key = row?.dataset.key;
      if (!row || !key || !el.contains(row)) return null;
      const id = Number(key.slice(1));
      const tab = (key[0] === 't' && ui.tabs.find((x) => x.id === id)) || null;
      const group = key[0] === 'g' && ui.groups.find((x) => x.id === id);
      return { row, key, id, tab, group, act: t.closest<HTMLElement>('[data-act]')?.dataset.act };
    };
    const handlers: Record<string, (e: Event, h: NonNullable<ReturnType<typeof find>>) => void> = {
      click: (_, h) => {
        if (h.act === 'close' && h.tab) close(h.id);
        else if (h.act === 'mute' && h.tab) send('tabs.mute', { id: h.id, muted: !h.tab.muted });
        else if (h.tab) activate(h.id);
        // A header's own buttons are GroupHead's.
        else if (h.group && !h.act) send('groups.update', { id: h.id, collapsed: !h.group.collapsed });
      },
      pointerdown: (e, h) => {
        if ((e as PointerEvent).button === 0 && !h.act) press(e as PointerEvent, h.tab ? 'tab' : 'group', h.id);
      },
      // No autoscroll on middle click; the buttons do not take focus.
      mousedown: (e, h) => ((e as MouseEvent).button === 1 || h.act) && e.preventDefault(),
      auxclick: (e, h) => (e as MouseEvent).button === 1 && h.tab && close(h.id),
      // A double-click on a row's title renames the tab (TAB-014); elsewhere on the row it does nothing.
      dblclick: (e, h) => h.tab && (e.target as Element).closest('.title') && rename(h.id),
      contextmenu: (e, h) => {
        e.preventDefault();
        void openMenu(h.tab ? 'tab' : 'group', h.id, (e as MouseEvent).clientX, (e as MouseEvent).clientY);
      },
      // Up/Down/Home/End move the focus, Enter/Space act like a click, Delete (and Backspace on macOS) closes,
      // the context-menu key or Shift+F10 opens the menu. Left on a group's tab goes to its header (the header's
      // own tree keys are GroupHead's).
      keydown: (ev, h) => {
        const e = ev as KeyboardEvent;
        const k = e.key;
        const i = keys.indexOf(h.key);
        const to = k === 'ArrowDown' ? i + 1 : k === 'ArrowUp' ? i - 1 : k === 'Home' ? 0 : k === 'End' ? keys.length - 1 : -2;
        if (to > -2) {
          // Up/Down step over the "New tab" row between the tiles and the rows (Home/End stay in the tree).
          const n = pinned.length;
          if ((k === 'ArrowDown' && i === n - 1) || (k === 'ArrowUp' && i === n)) newTabButton?.focus();
          else if (to >= 0 && to < keys.length) focusKey(keys[to]);
        } else if (k === 'ArrowLeft' && h.tab?.group) {
          focusKey(`g${h.tab.group}`);
        } else if (k === 'Enter' || k === ' ') {
          h.row.click();
        } else if (k === 'Delete' || (k === 'Backspace' && isMac)) {
          if (h.tab) close(h.id);
        } else if (k === 'F2' && h.tab) {
          rename(h.id);
        } else if (k === 'ContextMenu' || (k === 'F10' && e.shiftKey)) {
          const r = h.row.getBoundingClientRect();
          void openMenu(h.tab ? 'tab' : 'group', h.id, r.left + 24, r.bottom);
        } else {
          return;
        }
        e.preventDefault();
      },
      focusin: (_, h) => (focusedKey = h.key),
    };
    const listeners = Object.entries(handlers).map(([type, fn]) => {
      const l = (e: Event) => {
        const h = find(e);
        // The header's name field (F2) handles its own keys and clicks.
        if (h && (h.act !== 'edit' || type === 'focusin')) fn(e, h);
      };
      el.addEventListener(type, l);
      return () => el.removeEventListener(type, l);
    });
    // The tabs pack (lib/tabsPlus.svelte.ts: hover cards, selecting several tabs) comes with the pointer or the focus.
    const load = (e: Event) => {
      const host = plusHost();
      if (host) void plus().then((p) => p.attach(host, e.type[0] === 'p'));
    };
    el.addEventListener('pointerenter', load);
    el.addEventListener('focusin', load);
    return () => {
      listeners.forEach((off) => off());
      el.removeEventListener('pointerenter', load);
      el.removeEventListener('focusin', load);
    };
  });

  /** On the "New tab" row: Up to the last tile, Down to the first row, Home/End to the ends of the tree. */
  function onNewTabKeydown(e: KeyboardEvent): void {
    const n = pinned.length;
    const k = e.key;
    const to = k === 'ArrowUp' ? n - 1 : k === 'ArrowDown' ? n : k === 'Home' ? 0 : k === 'End' ? keys.length - 1 : -1;
    if (to < 0 || to >= keys.length) return;
    e.preventDefault();
    focusKey(keys[to]);
  }
</script>

<div class="scroller" bind:this={scroller}>
  {#if !ui.connected}
    <div class="skeleton" aria-hidden="true">
      <span></span><span></span><span></span>
    </div>
  {:else}
    <div class="tabs" role="tree" aria-label="Open tabs" aria-multiselectable="true" bind:this={list}>
      {#each items as row (row.key)}
        {@const g = 'head' in row ? row.head : 'tab' in row ? row.group : null}
        <!-- One animated wrapper per tile, row or group header; dragging moves the wrapper. Pinned tiles are
             grid cells, the other rows span the whole width. A group's header (gh) and tabs (grp) draw its block. -->
        <div
          class="row"
          class:cell={'tab' in row && row.tab.pinned}
          class:grp={g}
          class:gh={'head' in row}
          class:newrow={row.key === NEW}
          role={row.key === NEW ? 'none' : undefined}
          data-drag={row.key === NEW ? undefined : row.key}
          data-gc={g?.color}
          data-g={g?.id}
          animate:tabFlip
          in:tabIn
          out:tabOut
        >
          {#if !('head' in row || 'tab' in row)}
            <!-- Not a tree item: a plain button (Tab reaches it; Up/Down step onto it from the tiles and rows). -->
            <button class="tab new-tab" type="button" bind:this={newTabButton} onclick={() => send('tabs.new', {})} onkeydown={onNewTabKeydown}>
              <span class="plus"><Icon name="plus" size={14} /></span>
              <span>New tab</span>
            </button>
          {:else if 'head' in row}
            {#if GroupHead}
              <GroupHead group={row.head} count={row.count} name={groupName(row.head)} focusable={rovingKey === row.key} />
            {:else}
              <div class="tab"></div>
            {/if}
          {:else}
            {@const tab = row.tab}
            <div
              class="tab"
              class:tile={tab.pinned}
              class:active={tab.id === ui.activeId}
              class:sleeping={tab.sleeping}
              class:selected={sel.includes(tab.id)}
              role="treeitem"
              data-key={row.key}
              aria-level={g ? 2 : 1}
              aria-posinset={g ? row.pos : undefined}
              aria-setsize={g ? row.size : undefined}
              aria-selected={tab.id === ui.activeId || sel.includes(tab.id)}
              aria-busy={tab.loading}
              aria-keyshortcuts="Delete F2"
              tabindex={rovingKey === row.key ? 0 : -1}
              title={cards ? undefined : tooltip(tab)}
            >
              <Favicon {tab} />
              <!-- A tile shows its icon only; its title is for assistive technology. -->
              <span class="title" class:sr-only={tab.pinned}>{label(tab)}{tab.pinned ? ', pinned' : ''}</span>
              {#if tab.loading}<span class="sr-only">, loading</span>{/if}
              {#if g}<span class="sr-only">, group {groupName(g)}</span>{/if}
              <!-- TAB-005: the speaker while the tab plays sound (and ~2 s after), the muted speaker while muted;
                   a click mutes or unmutes without switching tabs. On a tile it is a small badge in the corner. -->
              {#if tab.muted || tab.audible}
                <button
                  class="btn on"
                  class:mute={tab.muted}
                  class:badge={tab.pinned}
                  type="button"
                  tabindex="-1"
                  data-act="mute"
                  aria-label="{tab.muted ? 'Unmute' : 'Mute'} {label(tab)}"
                  title="{tab.muted ? 'Unmute' : 'Mute'} tab"
                >
                  <Icon name={tab.muted ? 'muted' : 'volume'} size={tab.pinned ? 11 : 16} />
                </button>
              {/if}
              {#if !tab.pinned}
                <button class="btn" type="button" tabindex="-1" data-act="close" aria-label="Close {label(tab)}" title="Close tab">
                  <Icon name="close" size={14} />
                </button>
              {/if}
            </div>
          {/if}
        </div>
      {/each}
    </div>
    {#if ui.tabs.length === 0}
      <p class="empty">No open tabs</p>
    {/if}
  {/if}
  <!-- SYNC-011: other devices' tabs, a lazy section that synctabs/host.ts mounts here. -->
  <div data-synctabs-slot></div>
</div>

{#if menu && Menu}
  <Menu kind={menu.kind} id={menu.id} x={menu.x} y={menu.y} editName={menu.rename} onRename={rename} onClose={closeMenu} ids={menu.ids} onClearSelection={clearSel} />
{/if}

<style>
  .scroller {
    flex: 1;
    min-height: 0;
    overflow-x: hidden;
    overflow-y: auto;
    --pad-x: var(--space-2);
    padding: var(--space-1) var(--pad-x) var(--space-2);
    scrollbar-width: thin;
    scrollbar-color: var(--border-strong) transparent;
  }

  /* Pinned tabs (VT-003) are icon tiles of at least 44 px; every other row spans the width. The wrappers are the
     containing blocks for rows animating out, and the list their offset parent while dragging. */
  .tabs {
    position: relative;
    display: grid;
    grid-template-columns: repeat(auto-fill, minmax(44px, 1fr));
    gap: 2px 4px;
  }
  .row {
    position: relative;
    grid-column: 1 / -1;
    border-radius: var(--radius-md);
  }
  .cell {
    grid-column: auto;
  }
  /* A line between the pinned tiles and the other tabs. */
  .cell + :not(.cell) {
    margin-top: var(--space-2);
  }
  .cell + :not(.cell)::before {
    content: '';
    position: absolute;
    inset: -6px 0 auto;
    border-top: var(--border-w) solid var(--border);
  }

  /* Rows, tiles, group headers and the "New tab" button. */
  .tab {
    position: relative;
    display: flex;
    align-items: center;
    gap: var(--space-2);
    width: 100%;
    height: var(--row-h);
    padding: 0 var(--space-1) 0 var(--space-2);
    border-radius: var(--radius-md);
    color: var(--text-primary);
    /* Hover answers at once and lets go slowly; a press squeezes the row a little (docs/design/REDESIGN.md). */
    transition:
      background-color var(--motion-micro) var(--ease-standard),
      scale var(--motion-standard) var(--ease-spring);
  }
  .tab:hover {
    background: var(--surface-hover);
    transition-duration: var(--motion-instant), var(--motion-standard);
  }
  .tab:active:not(:has(button:active)) {
    background: var(--surface-pressed);
    scale: 0.985;
  }
  .tab:focus-visible {
    outline-offset: -2px;
  }
  .tile {
    justify-content: center;
    padding: 0;
    background: var(--surface-hover);
  }
  .tile:active:not(:has(button:active)) {
    scale: 0.94;
  }
  /* The active tab is a sheet lifted off the window. */
  .tab.active {
    background: var(--tab-active);
    box-shadow: var(--rim), var(--shadow-1);
  }
  .tab.active:hover {
    background: var(--tab-active-hover);
  }
  /* Accent marker: shape, not only color, distinguishes the active tab (a bottom bar on a tile). Every row has
     it; it springs in when the tab becomes active. */
  .tab:not(.new-tab)::before {
    content: '';
    position: absolute;
    inset: 9px auto 9px 0;
    width: 3px;
    border-radius: var(--radius-full);
    background: var(--accent);
    opacity: 0;
    scale: 1 0.2;
    transition:
      opacity var(--motion-micro) var(--ease-standard),
      scale var(--motion-emphasis) var(--ease-spring);
  }
  .tab.tile::before {
    inset: auto 15px 2px;
    width: auto;
    height: 3px;
    scale: 0.2 1;
  }
  .tab.active::before {
    opacity: 1;
    scale: 1;
  }
  .sleeping > :global(.favicon),
  .sleeping > .title {
    opacity: 0.6;
  }
  /* Groups (GRP-001): GroupHead.svelte (lazy) styles the blocks. */

  .title {
    flex: 1;
    min-width: 0;
    overflow: hidden;
    white-space: nowrap;
    text-overflow: ellipsis;
  }
  .active .title {
    font-weight: var(--weight-medium);
  }

  .btn {
    display: grid;
    place-items: center;
    flex: none;
    width: var(--hit-min);
    height: var(--hit-min);
    border-radius: var(--radius-sm);
    color: var(--text-secondary);
    opacity: 0;
    transition:
      opacity var(--motion-micro) var(--ease-standard),
      scale var(--motion-standard) var(--ease-spring);
  }
  .btn:active {
    scale: 0.88;
  }
  .tab:hover .btn,
  .tab:focus-visible .btn,
  .btn.on {
    opacity: 1;
  }
  /* The speaker (TAB-005): solid body, bolder waves, full contrast. */
  .btn.on {
    color: var(--text-primary);
  }
  .on :global(.icon) {
    stroke-width: 2;
  }
  .on :global(path:first-child) {
    fill: currentColor;
  }
  .btn:hover {
    background: var(--surface-pressed);
    color: var(--text-primary);
  }
  /* The speaker of a tile (TAB-005): a small round badge in its corner, ringed so it reads over any favicon, with
     the inner wave only; its hit area (::after) reaches past the badge to 24 px. */
  .badge {
    position: absolute;
    top: 2px;
    right: 2px;
    width: 16px;
    height: 16px;
    border-radius: 50%;
    background: var(--surface);
    box-shadow: 0 0 0 1px var(--border-strong);
  }
  .badge::after {
    content: '';
    position: absolute;
    inset: -4px;
  }
  .badge:hover {
    background: var(--surface);
    color: var(--accent);
  }
  .badge:not(.mute) :global(path:last-child) {
    display: none;
  }

  /* The "New tab" row, between the pinned tiles and the other rows (a little apart from them). By default it stays
     at the top while the list scrolls (appearance.stickyNewTab; off: <html data-snt="0">, lib/theme.ts): full width,
     on the sidebar's background (finish.css draws the finish's layers) so rows pass under it, with a line under it
     only while something is under it. Focused rows scroll into view below it (scroll-padding). */
  .newrow {
    margin-bottom: 2px;
  }
  :global(:root:not([data-snt='0'])) .scroller {
    scroll-padding-top: calc(var(--row-h) + 6px);
  }
  :global(:root:not([data-snt='0'])) .newrow {
    position: sticky;
    top: calc(-1 * var(--space-1)); /* Sticky offsets start inside the scroller's padding: up to its very top. */
    z-index: 1;
    /* Full width, but it stops short of the sidebar's hairline on the right (App.svelte) so it never hides it. */
    margin-inline: calc(-1 * var(--pad-x)) calc(var(--border-w) - var(--pad-x));
    padding-inline: var(--pad-x) calc(var(--pad-x) - var(--border-w));
    border-radius: 0;
    background: var(--bg);
    container-type: scroll-state; /* finish.css: the line under it while stuck. */
  }
  .new-tab {
    color: var(--text-secondary);
    text-align: left;
  }
  .new-tab:hover {
    color: var(--text-primary);
  }
  .plus {
    display: grid;
    place-items: center;
    width: var(--icon-size);
    height: var(--icon-size);
  }

  .empty {
    margin: var(--space-2) var(--space-2) var(--space-1);
    color: var(--text-secondary);
    font-size: var(--text-sm);
  }

  .skeleton {
    display: flex;
    flex-direction: column;
    gap: 2px;
  }
  .skeleton span {
    height: var(--row-h);
    border-radius: var(--radius-md);
    background: var(--skeleton);
  }
  .skeleton span:nth-child(2) {
    width: 80%;
  }
  .skeleton span:nth-child(3) {
    width: 60%;
  }

  @media (forced-colors: active) {
    .tab.active {
      outline: 2px solid Highlight;
      outline-offset: -2px;
    }
    .active::before {
      background: Highlight;
    }
  }
</style>
