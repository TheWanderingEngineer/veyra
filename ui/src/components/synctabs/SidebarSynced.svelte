<script lang="ts">
  // Other devices' open tabs in the sidebar, under this window's own tabs (SYNC-011): a lazy chunk that
  // synctabs/host.ts mounts into TabList's [data-synctabs-slot] once synctabs.list has some to show. Read-only: one
  // foldable block per device (platform icon, name, "3 min ago"; inactive devices folded and dimmed), its tabs
  // (favicon borrowed from a tab open here on the same site, title; groups as a compact label with their color),
  // at most SIDEBAR_TABS per device until "Show N more". Click opens a copy here, Ctrl/middle click in the
  // background, Shift+click in a new window; nothing ever changes on the other device. The device menu (right-click,
  // the "..." button, the context-menu key) has Open all, the "Tabs from other devices" sheet and Hide from sidebar.
  // Folding is remembered per device (synctabs.setSidebar, prefs of the profile). Nothing is drawn while there is
  // nothing to show (signed out, not synced, "Open tabs" off, the section switched off, no other device's tabs) and
  // in the collapsed rail. ARIA: a flat tree (aria-level) with one roving tabindex, keys as in the tab list
  // (Up/Down/Home/End, Enter/Space, Right/Left expand/collapse, Shift+F10 or the context-menu key opens the menu).
  // Data: synctabs.list + synctabs.changed (docs/bridge/synctabs.md).
  import { tick, untrack } from 'svelte';
  import Favicon from '../Favicon.svelte';
  import { dismissible } from '../../lib/dismiss';
  import { groupColorCss } from '../../lib/groupColorCss';
  import { call, onFeatureEvent, ui } from '../../lib/store.svelte';
  import { toast } from '../../lib/toast';
  import {
    ago,
    hostOf,
    isFoldedIn,
    parseList,
    PLATFORM_GLYPH,
    platformKind,
    SIDEBAR_TABS,
    sidebarDevices,
    sidebarRows,
    tabCount,
    tabLabel,
    urlsOfDevice,
    type RemoteDevice,
    type RemoteTab,
    type TabsList,
  } from './model';
  import { iconsByHost, openTabs } from './view';

  let { initial }: { initial: TabsList } = $props();

  let data = $state.raw<TabsList>(untrack(() => initial));
  let now = $state(Date.now());
  /** Folding changed here that the browser has not confirmed yet (the next list carries it). */
  let pending = $state.raw<Map<string, boolean>>(new Map());
  /** Devices showing all their tabs ("Show N more"). */
  let full = $state.raw<Set<string>>(new Set());
  let focusedKey = $state<string | null>(null);
  let menu = $state<{ id: string; x: number; y: number } | null>(null);
  let tree: HTMLElement | undefined = $state();
  let menuEl: HTMLElement | undefined = $state();

  let timer: ReturnType<typeof setTimeout> | undefined;
  async function load(): Promise<void> {
    try {
      const l = parseList(await call('synctabs.list'));
      data = l;
      if (pending.size) pending = new Map([...pending].filter(([id, v]) => l.folded.get(id) !== v));
    } catch {
      /* Keep what is shown; the next change tries again. */
    }
    now = Date.now();
  }
  const reload = () => {
    clearTimeout(timer);
    timer = setTimeout(() => void load(), 250);
  };
  $effect(() => onFeatureEvent('synctabs.changed', reload));
  $effect(() => onFeatureEvent('sync.changed', reload));
  $effect(() => {
    const t = setInterval(() => (now = Date.now()), 60_000);
    return () => {
      clearInterval(t);
      clearTimeout(timer);
    };
  });

  const devices = $derived(sidebarDevices(data));
  const icons = $derived(iconsByHost(ui.tabs));
  const isFolded = (d: RemoteDevice) => pending.get(d.id) ?? isFoldedIn(data.folded, d);
  const view = $derived(
    devices.map((d) => {
      const fold = isFolded(d);
      return { d, fold, n: tabCount(d), ...(fold ? { rows: [], hidden: 0 } : sidebarRows(d, full.has(d.id) ? Infinity : SIDEBAR_TABS)) };
    }),
  );
  /** The tree items in order: device headers (d:), tabs (t:) and "Show N more" rows (m:). */
  const keys = $derived(
    view.flatMap((v) => [
      `d:${v.d.id}`,
      ...v.rows.filter((r) => r.kind === 'tab').map((r) => `t:${v.d.id}:${r.key}`),
      ...(v.hidden ? [`m:${v.d.id}`] : []),
    ]),
  );
  const rovingKey = $derived(focusedKey && keys.includes(focusedKey) ? focusedKey : keys[0]);

  const deviceOf = (key: string) => devices.find((d) => d.id === key.split(':')[1]);
  const fav = (t: RemoteTab) => ({ id: 0, title: t.title, url: t.url, loading: false, favicon: icons.get(hostOf(t.url)) ?? null });

  function focusKey(key: string | undefined): void {
    if (!key) return;
    focusedKey = key;
    void tick().then(() => tree?.querySelector<HTMLElement>(`[data-sk="${CSS.escape(key)}"]`)?.focus());
  }

  function setFolded(d: RemoteDevice, fold: boolean): void {
    if (fold === isFolded(d)) return;
    pending = new Map(pending).set(d.id, fold);
    call('synctabs.setSidebar', { deviceId: d.id, folded: fold }).catch(() => {
      /* Not remembered (sync stopped meanwhile): it still folds here until the next list. */
    });
  }

  function showMore(d: RemoteDevice, key: string): void {
    // The focus moves to the first tab that was hidden (the row "Show more" stood on).
    const i = keys.indexOf(key);
    full = new Set(full).add(d.id);
    focusKey(keys[i]);
  }

  async function hide(): Promise<void> {
    try {
      await call('synctabs.setSidebar', { show: false });
      toast('Tabs from other devices hidden from the sidebar. Turn them on again in Settings → Sync.', {
        action: { label: 'Undo', run: () => call('synctabs.setSidebar', { show: true }) },
      });
    } catch (e) {
      toast(`Could not hide them (${e instanceof Error ? e.message : String(e)})`, { kind: 'error' });
    }
  }

  function openMenu(d: RemoteDevice, x: number, y: number): void {
    menu = { id: d.id, x: Math.max(4, Math.min(x, innerWidth - 228)), y: Math.max(4, Math.min(y, innerHeight - 140)) };
    void tick().then(() => menuEl?.querySelector<HTMLElement>('[role="menuitem"]')?.focus());
  }
  function closeMenu(returnFocus: boolean): void {
    const key = menu && `d:${menu.id}`;
    menu = null;
    if (returnFocus && key) focusKey(key);
  }
  const menuDevice = $derived(menu ? devices.find((d) => d.id === menu!.id) : undefined);
  $effect(() => {
    if (menu) return dismissible(() => closeMenu(false));
  });
  $effect(() => {
    if (menu && !menuDevice) menu = null;
  });

  function choose(what: 'all' | 'sheet' | 'hide'): void {
    const d = menuDevice;
    closeMenu(what !== 'all');
    if (!d) return;
    if (what === 'all') void openTabs(urlsOfDevice(d));
    else if (what === 'sheet') document.dispatchEvent(new Event('veyra:synced-tabs'));
    else void hide();
  }

  function onMenuKeydown(e: KeyboardEvent): void {
    const items = [...(menuEl?.querySelectorAll<HTMLElement>('[role="menuitem"]') ?? [])];
    const i = items.indexOf(document.activeElement as HTMLElement);
    const to = e.key === 'ArrowDown' ? (i + 1) % items.length : e.key === 'ArrowUp' ? (i - 1 + items.length) % items.length : e.key === 'Home' ? 0 : e.key === 'End' ? items.length - 1 : -1;
    if (e.key === 'Escape') closeMenu(true);
    else if (e.key === 'Tab') closeMenu(false);
    else if (to >= 0) items[to]?.focus();
    else return;
    e.preventDefault();
    e.stopPropagation();
  }

  // Clicks, keys and menus of the rows, delegated to the tree (rows are found by data-sk, buttons by data-act).
  $effect(() => {
    const el = tree;
    if (!el) return;
    const find = (e: Event) => {
      const row = (e.target as Element).closest<HTMLElement>('[data-sk]');
      const key = row?.dataset.sk;
      const d = key ? deviceOf(key) : undefined;
      if (!row || !key || !d || !el.contains(row)) return null;
      return { row, key, d, url: row.dataset.url, act: (e.target as Element).closest<HTMLElement>('[data-act]')?.dataset.act };
    };
    const activate = (h: NonNullable<ReturnType<typeof find>>, e: MouseEvent | KeyboardEvent) => {
      if (h.key[0] === 'd') setFolded(h.d, !isFolded(h.d));
      else if (h.key[0] === 'm') showMore(h.d, h.key);
      else if (h.url) void openTabs([h.url], e);
    };
    const handlers: Record<string, (e: Event, h: NonNullable<ReturnType<typeof find>>) => void> = {
      click: (e, h) => {
        if (h.act === 'menu') {
          const r = (e.target as Element).closest('[data-act]')!.getBoundingClientRect();
          openMenu(h.d, r.right - 224, r.bottom + 2);
        } else {
          activate(h, e as MouseEvent);
        }
      },
      // Middle click: in the background; no autoscroll.
      auxclick: (e, h) => (e as MouseEvent).button === 1 && h.url && void openTabs([h.url], e as MouseEvent),
      mousedown: (e) => ((e as MouseEvent).button === 1 || (e.target as Element).closest('[data-act]')) && e.preventDefault(),
      contextmenu: (e, h) => {
        e.preventDefault();
        openMenu(h.d, (e as MouseEvent).clientX, (e as MouseEvent).clientY);
      },
      keydown: (ev, h) => {
        const e = ev as KeyboardEvent;
        const k = e.key;
        const i = keys.indexOf(h.key);
        const header = h.key[0] === 'd';
        if (k === 'ArrowDown' || k === 'ArrowUp' || k === 'Home' || k === 'End') {
          focusKey(keys[k === 'ArrowDown' ? Math.min(keys.length - 1, i + 1) : k === 'ArrowUp' ? Math.max(0, i - 1) : k === 'Home' ? 0 : keys.length - 1]);
        } else if (k === 'ArrowRight' && header) {
          if (isFolded(h.d)) setFolded(h.d, false);
          else focusKey(keys[i + 1]);
        } else if (k === 'ArrowLeft') {
          if (!header) focusKey(`d:${h.d.id}`);
          else setFolded(h.d, true);
        } else if (k === 'Enter' || k === ' ') {
          activate(h, e);
        } else if (k === 'ContextMenu' || (k === 'F10' && e.shiftKey)) {
          const r = h.row.getBoundingClientRect();
          openMenu(h.d, r.left + 24, r.bottom);
        } else {
          return;
        }
        e.preventDefault();
      },
      focusin: (_, h) => (focusedKey = h.key),
    };
    const offs = Object.entries(handlers).map(([type, fn]) => {
      const l = (e: Event) => {
        const h = find(e);
        if (h) fn(e, h);
      };
      el.addEventListener(type, l);
      return () => el.removeEventListener(type, l);
    });
    return () => offs.forEach((off) => off());
  });
</script>

<svelte:window onpointerdown={(e) => menu && !menuEl?.contains(e.target as Node) && closeMenu(false)} onblur={() => menu && closeMenu(false)} />

{#if view.length}
  <section class="synced" aria-labelledby="synced-caption">
    <h2 class="caption" id="synced-caption">On other devices</h2>
    <div class="tree" role="tree" aria-labelledby="synced-caption" bind:this={tree}>
      {#each view as v, vi (v.d.id)}
        {@const d = v.d}
        {@const dkey = `d:${d.id}`}
        <div
          class="row head"
          class:stale={d.stale}
          role="treeitem"
          aria-selected="false"
          aria-level={1}
          aria-posinset={vi + 1}
          aria-setsize={view.length}
          aria-expanded={!v.fold}
         
          aria-keyshortcuts="Shift+F10"
          tabindex={rovingKey === dkey ? 0 : -1}
          data-sk={dkey}
          title={`${d.name}\n${v.n} ${v.n === 1 ? 'tab' : 'tabs'} · ${d.stale ? 'not active for more than 30 days · ' : ''}updated ${ago(d.updated, now)}`}
        >
          <svg class="chev" class:open={!v.fold} width="10" height="10" viewBox="0 0 24 24" aria-hidden="true"><path d="M9 6l6 6-6 6" /></svg>
          <svg class="glyph" width="16" height="16" viewBox="0 0 24 24" aria-hidden="true"><path d={PLATFORM_GLYPH[platformKind(d.platform)]} /></svg>
          <span class="name">{d.name}</span>
          <span class="meta">{ago(d.updated, now)}</span>
          <span class="sr-only">, {v.n} {v.n === 1 ? 'tab' : 'tabs'}{d.stale ? ', inactive' : ''}</span>
          <button class="more-btn" type="button" tabindex="-1" data-act="menu" aria-label="More for {d.name}" title="More">
            <svg width="14" height="14" viewBox="0 0 24 24" aria-hidden="true"><path d="M6 12h.01M12 12h.01M18 12h.01" /></svg>
          </button>
        </div>
        {#each v.rows as r (r.key)}
          {#if r.kind === 'group'}
            <div class="glabel" role="presentation" style:--g={groupColorCss(r.group.color)}>
              <span class="gdot"></span><span class="gname">{r.group.title || 'Unnamed group'}</span><span class="gcount">{r.count}</span>
            </div>
          {:else}
            {@const t = r.tab}
            {@const key = `t:${d.id}:${r.key}`}
            <div
              class="row tab"
              class:grouped={!!r.group}
              style:--g={r.group ? groupColorCss(r.group.color) : undefined}
              role="treeitem"
              aria-selected="false"
              aria-level={2}
             
              tabindex={rovingKey === key ? 0 : -1}
              data-sk={key}
              data-url={t.url}
              title={`${tabLabel(t)}\n${t.url}`}
            >
              <Favicon tab={fav(t)} />
              <span class="title">{tabLabel(t)}</span>
              <span class="sr-only">{t.pinned ? ', pinned' : ''}{r.group ? `, group ${r.group.title || 'Unnamed group'}` : ''}, on {d.name}</span>
            </div>
          {/if}
        {/each}
        {#if v.hidden}
          {@const key = `m:${d.id}`}
          <div class="row showmore" role="treeitem" aria-selected="false" aria-level={2} tabindex={rovingKey === key ? 0 : -1} data-sk={key}>
            Show {v.hidden} more
          </div>
        {/if}
      {/each}
    </div>
  </section>
{/if}

{#if menu && menuDevice}
  {@const n = tabCount(menuDevice)}
  <!-- svelte-ignore a11y_no_noninteractive_element_interactions -->
  <div class="menu" role="menu" tabindex="-1" aria-label={menuDevice.name} bind:this={menuEl} style:left="{menu.x}px" style:top="{menu.y}px" onkeydown={onMenuKeydown}>
    {#if n > 1}
      <button type="button" role="menuitem" tabindex="-1" onclick={() => choose('all')}>Open all {Math.min(n, 100)} tabs</button>
    {/if}
    <button type="button" role="menuitem" tabindex="-1" onclick={() => choose('sheet')}>Search tabs from other devices…</button>
    <hr />
    <button type="button" role="menuitem" tabindex="-1" onclick={() => choose('hide')}>Hide from sidebar</button>
  </div>
{/if}

<style>
  .synced {
    margin-top: var(--space-3);
    padding-top: var(--space-2);
    border-top: var(--border-w) solid var(--border);
  }
  /* The collapsed rail (52 px) has no room for it. */
  :global(:root[data-rail]) .synced {
    display: none;
  }
  .caption {
    margin: 0 var(--space-2) var(--space-1);
    color: var(--text-secondary);
    font-size: var(--text-xs);
    font-weight: var(--weight-medium);
  }
  .tree {
    display: flex;
    flex-direction: column;
    gap: 2px;
  }
  .row {
    position: relative;
    display: flex;
    align-items: center;
    gap: var(--space-2);
    height: var(--row-h);
    padding: 0 var(--space-1) 0 var(--space-2);
    border-radius: var(--radius-md);
    color: var(--text-primary);
    cursor: default;
    transition: background-color var(--motion-micro) var(--ease-standard);
  }
  .row:hover {
    background: var(--surface-hover);
    transition-duration: var(--motion-instant);
  }
  .row:active:not(:has(button:active)) {
    background: var(--surface-pressed);
  }
  .row:focus-visible {
    outline: none;
    box-shadow: inset 0 0 0 var(--focus-w) var(--focus-ring);
  }
  .head {
    gap: 6px;
    padding-left: var(--space-1);
  }
  .head + .head {
    margin-top: 2px;
  }
  .head.stale > :not(.more-btn) {
    opacity: 0.65;
  }
  .chev,
  .glyph,
  .more-btn svg {
    flex: none;
    fill: none;
    stroke: currentColor;
    stroke-width: 1.8;
    stroke-linecap: round;
    stroke-linejoin: round;
  }
  .chev {
    color: var(--text-secondary);
    transition: transform var(--motion-standard) var(--ease-spring);
  }
  .chev.open {
    transform: rotate(90deg);
  }
  .glyph {
    color: var(--text-secondary);
    stroke-width: 1.6;
  }
  .name,
  .title,
  .gname {
    min-width: 0;
    overflow: hidden;
    text-overflow: ellipsis;
    white-space: nowrap;
  }
  .name {
    flex: 0 1 auto;
    font-weight: var(--weight-medium);
  }
  .meta {
    flex: 1 0 auto;
    color: var(--text-secondary);
    font-size: var(--text-xs);
    white-space: nowrap;
  }
  .more-btn {
    display: grid;
    place-items: center;
    flex: none;
    width: var(--hit-min);
    height: var(--hit-min);
    margin-left: auto;
    border-radius: var(--radius-sm);
    color: var(--text-secondary);
    opacity: 0;
    transition: opacity var(--motion-micro) var(--ease-standard);
  }
  .more-btn svg {
    stroke-width: 2.6;
  }
  .head:hover .more-btn,
  .head:focus-visible .more-btn {
    opacity: 1;
  }
  .more-btn:hover {
    background: var(--surface-pressed);
    color: var(--text-primary);
  }
  .title {
    flex: 1;
  }
  .tab.grouped {
    margin-left: calc(var(--space-2) + 3px);
    border-top-left-radius: 0;
    border-bottom-left-radius: 0;
    box-shadow: inset 2px 0 0 color-mix(in oklab, var(--g, var(--group-grey)) 70%, transparent);
  }
  .glabel {
    display: flex;
    align-items: center;
    gap: var(--space-2);
    height: 22px;
    padding: 0 var(--space-2);
    font-size: var(--text-xs);
  }
  .gdot {
    flex: none;
    width: 8px;
    height: 8px;
    border-radius: var(--radius-full);
    background: var(--g, var(--group-grey));
  }
  .gname {
    color: var(--text-primary);
    font-weight: var(--weight-medium);
  }
  .gcount {
    color: var(--text-secondary);
  }
  .showmore {
    padding-left: calc(var(--space-2) + var(--icon-size) + var(--space-2));
    color: var(--text-secondary);
    font-size: var(--text-sm);
  }
  .showmore:hover {
    color: var(--text-primary);
  }

  /* The device's menu: a raised sheet like the tab menu, growing from the pointer. */
  .menu {
    position: fixed;
    z-index: 10;
    width: min(232px, calc(100vw - 8px));
    padding: var(--space-1);
    border: var(--border-w) solid var(--border);
    border-radius: var(--radius-lg);
    background: var(--surface-raised);
    box-shadow: var(--rim), var(--shadow-popover);
    transform-origin: 0 0;
  }
  .menu:focus-visible {
    outline: none;
  }
  button[role='menuitem'] {
    display: flex;
    align-items: center;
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
  button[role='menuitem']:hover,
  button[role='menuitem']:focus-visible {
    background: var(--surface-hover);
    transition-duration: var(--motion-instant), var(--motion-standard);
  }
  button[role='menuitem']:active {
    background: var(--surface-pressed);
    scale: 0.985;
  }
  button[role='menuitem']:focus-visible {
    outline: none;
    box-shadow: inset 0 0 0 var(--focus-w) var(--focus-ring);
  }
  hr {
    height: 1px;
    margin: var(--space-1) 10px;
    border: 0;
    background: var(--border);
  }
  @media (forced-colors: active) {
    .gdot {
      background: CanvasText;
    }
    .tab.grouped {
      border-left: 2px solid CanvasText;
    }
    button[role='menuitem']:hover,
    button[role='menuitem']:focus-visible {
      outline: 2px solid Highlight;
    }
  }
</style>
