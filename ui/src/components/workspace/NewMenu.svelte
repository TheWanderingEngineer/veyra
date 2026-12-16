<script lang="ts">
  // The sidebar's "new" menu (WRK-001), a lazy chunk (./open.ts): right-click on the tab list's empty space or on
  // the New tab row. "New browser tab", then the Workspace section (a new document of that kind in a new tab,
  // workspace.open), the Utilities section (Vault: its page; Stash: the footer's popover) and "Customize menu",
  // which shows, hides and reorders the items in place (pref appearance.workspaceMenu, workspace.setMenu).
  // WAI-ARIA menu like the tab menu: Up/Down/Home/End move, Enter/Space activate, Esc closes (or leaves Customize),
  // Tab or a click elsewhere closes. In Customize, Space shows/hides an item and Alt+Up/Down moves it; rows can be
  // dragged by their grip too. A live region says what changed.
  // WRK-007: "Recent" lists the documents of every kind, last changed first (one opens in its tab, or a new one), and
  // "Recently deleted" the ones deleted in the last 30 days (one is restored and opens). Closing a workspace tab never
  // deletes its document: these lists are how one gets back to it. Both are submenus (UI-052): their list opens as a
  // flyout on hover (lib/submenu.ts, menu/Flyout.svelte), on a click, or with Right / Enter (Left / Esc close it).
  import { onMount, tick } from 'svelte';
  import { flip } from 'svelte/animate';
  import { dismissible } from '../../lib/dismiss';
  import { call, send, ui } from '../../lib/store.svelte';
  import { keysOf } from '../../lib/commandKeys.svelte';
  import { WS_ICONS, type WsIconName } from '../../lib/workspaceIcons';
  import { SubmenuIntent, type OpenedBy } from '../../lib/submenu';
  import Flyout from '../menu/Flyout.svelte';
  import {
    itemDef,
    menuPrefText,
    moveEntry,
    newTabKeys,
    parseMenuPref,
    placeEntry,
    SECTION_LABEL,
    sectionEntries,
    toggleEntry,
    parseDocList,
    timeAgo,
    DEFAULT_MENU,
    type DocRow,
    type MenuEntry,
    type MenuItemId,
    type Section,
  } from './menuModel';

  let {
    x,
    y,
    initial,
    onClose,
    onPref,
  }: { x: number; y: number; initial: string; onClose: (returnFocus: boolean) => void; onPref?: (items: string) => void } =
    $props();

  const mac = /Mac/i.test(navigator.platform);
  const VIEW_LABEL = { customize: 'Customize menu' } as const;
  const SUB_LABEL = { recent: 'Recent', deleted: 'Recently deleted' } as const;
  type Sub = keyof typeof SUB_LABEL;
  const CLOCK = ['M12 3.5a8.5 8.5 0 1 0 0 17a8.5 8.5 0 1 0 0-17z', 'M12 7.5V12l3 2'];
  const TRASH = ['M4.5 6.5h15', 'M9.5 6.5V4.5h5v2', 'M6.5 6.5l1 13h9l1-13', 'M10.5 10.5v5.5', 'M13.5 10.5v5.5'];
  // KEY-002: the user's own keys for "New tab" once known.
  const keys = $derived(keysOf('tab.new', newTabKeys(mac)));
  const still = matchMedia('(prefers-reduced-motion: reduce)').matches;

  // svelte-ignore state_referenced_locally
  let entries = $state<MenuEntry[]>(parseMenuPref(initial));
  let view = $state<'menu' | 'customize'>('menu');
  // The open submenu (Recent / Recently deleted), its item, and whether the keyboard opened it.
  let sub = $state<Sub | null>(null);
  // Counts submenu openings: a list that answers after another opening (or a close) is dropped.
  let opening = 0;
  let subAnchor = $state<HTMLElement | null>(null);
  let subFocus = $state(false);
  let flyout: HTMLDivElement | undefined = $state();
  // Its documents: null while workspace.list answers.
  let docs = $state<DocRow[] | null>(null);
  let docsFailed = $state(false);
  let now = $state(Date.now());
  let menu: HTMLDivElement | undefined = $state();
  let announce = $state('');
  const sections: Section[] = ['workspace', 'utilities'];

  // Stash lives in the footer, which private windows do not show (<html data-private>).
  const available = (id: MenuItemId) => !(id === 'stash' && ui.private);
  const shownIn = (s: Section) => sectionEntries(entries, s).filter((e) => e.shown && available(e.id));

  function show(next: typeof view) {
    intent.close();
    view = next;
    void tick().then(() => (place(), first()?.focus()));
  }

  // ---- Submenus: the hover intent numbers the menu's items in order (items()); Recent and Recently deleted carry
  // data-sub.
  const intent = new SubmenuIntent({
    onOpen: (i, by) => openSub(items()[i], by),
    onClose: () => {
      opening++;
      sub = null;
      subAnchor = null;
    },
    subRect: () => flyout?.getBoundingClientRect() ?? null,
  });
  $effect(() => () => intent.dispose());

  function openSub(item: HTMLElement | undefined, by: OpenedBy) {
    const id = item?.dataset.sub as Sub | undefined;
    if (!item || !id) return intent.close();
    subFocus = by === 'key';
    if (sub === id) {
      // Open already (hovered): a key moves the focus into it.
      if (by === 'key') flyout?.querySelector<HTMLElement>('[role^="menuitem"]')?.focus();
      return;
    }
    // Shown with its list (placed once, at its full size: it does not jump when the list comes), or after a moment
    // with "Loading" when the list is slow.
    const token = ++opening;
    const reveal = () => {
      if (token !== opening || sub === id) return;
      sub = id;
      subAnchor = item;
    };
    const deleted = id === 'deleted';
    docs = null;
    docsFailed = false;
    now = Date.now();
    sub = null;
    subAnchor = null;
    setTimeout(reveal, 150);
    call('workspace.list', deleted ? { deleted: true } : {}).then(
      (r) => {
        if (token !== opening) return;
        docs = parseDocList(r, deleted);
        reveal();
        if (subFocus) void tick().then(() => flyout?.querySelector<HTMLElement>('[role^="menuitem"]')?.focus());
      },
      () => {
        if (token !== opening) return;
        docs = [];
        docsFailed = true;
        reveal();
      },
    );
  }

  /** The pointer over the menu: which item (and whether it has a submenu), for the hover intent. */
  function onMenuPointer(e: PointerEvent) {
    if (view !== 'menu') return;
    const item = (e.target as Element | null)?.closest<HTMLElement>('[role^="menuitem"]');
    const i = item && menu?.contains(item) ? items().indexOf(item) : -1;
    if (i < 0) return intent.leave();
    intent.pointer(i, !!item!.dataset.sub, { x: e.clientX, y: e.clientY });
  }

  function run(id: MenuItemId | 'tab' | 'customize') {
    if (id === 'customize') return show('customize');
    onClose(false);
    if (id === 'tab') void send('tabs.new', {});
    else if (id === 'vault') void send('commands.run', { id: 'vault.open' });
    // After this menu is gone, so its dismissal does not close the popover it opens.
    else if (id === 'stash') setTimeout(() => document.querySelector<HTMLElement>('[data-stash]')?.click(), 0);
    else call('workspace.open', { kind: id }).catch((e: unknown) => console.warn('[veyra] workspace.open', e));
  }

  // ---- Customize: saved as the user goes (one write per change, the last one wins).
  let saveTimer: ReturnType<typeof setTimeout> | undefined;
  function commit(next: MenuEntry[], said = '') {
    entries = next;
    if (said) announce = said;
    clearTimeout(saveTimer);
    onPref?.(menuPrefText(entries));
    saveTimer = setTimeout(() => {
      call('workspace.setMenu', { items: menuPrefText(entries) }).catch((e: unknown) => console.warn('[veyra]', e));
    }, 150);
  }
  const toggle = (id: MenuItemId) => {
    const e = entries.find((x) => x.id === id);
    commit(toggleEntry(entries, id), `${itemDef(id).label} ${e?.shown ? 'hidden' : 'shown'}`);
  };
  async function move(id: MenuItemId, step: -1 | 1) {
    const next = moveEntry(entries, id, step);
    if (menuPrefText(next) === menuPrefText(entries)) return;
    commit(next, `${itemDef(id).label} moved ${step < 0 ? 'up' : 'down'}`);
    await tick();
    menu?.querySelector<HTMLElement>(`[data-item="${id}"]`)?.focus();
  }
  const reset = () => commit(parseMenuPref(DEFAULT_MENU), 'Menu reset');

  function openDoc(d: DocRow, restore: boolean) {
    onClose(false);
    call('workspace.openDoc', { id: d.id, ...(restore ? { restore: true } : {}) }).catch((e: unknown) =>
      console.warn('[veyra] workspace.openDoc', e),
    );
  }

  // Dragging a row by its grip: the list reorders as the pointer passes the middle of a neighbour.
  let dragging: MenuItemId | null = $state(null);
  function startDrag(e: PointerEvent, id: MenuItemId) {
    if (e.button !== 0) return;
    e.preventDefault();
    const grip = e.currentTarget as HTMLElement;
    grip.setPointerCapture(e.pointerId);
    dragging = id;
    const section = itemDef(id).section;
    const onMove = (ev: PointerEvent) => {
      const rows = [...(menu?.querySelectorAll<HTMLElement>(`[data-section="${section}"] [data-item]`) ?? [])];
      let index = rows.findIndex((r) => {
        const b = r.getBoundingClientRect();
        return ev.clientY < b.top + b.height / 2;
      });
      if (index < 0) index = rows.length;
      const from = rows.findIndex((r) => r.dataset.item === id);
      if (index > from) index--;
      if (index !== from) entries = placeEntry(entries, id, index);
    };
    const onUp = () => {
      grip.removeEventListener('pointermove', onMove);
      grip.removeEventListener('pointerup', onUp);
      grip.removeEventListener('pointercancel', onUp);
      dragging = null;
      commit(entries, `${itemDef(id).label} moved`);
    };
    grip.addEventListener('pointermove', onMove);
    grip.addEventListener('pointerup', onUp);
    grip.addEventListener('pointercancel', onUp);
  }

  // ---- Placement and keys (as TabMenu.svelte).
  const items = () => [...(menu?.querySelectorAll<HTMLElement>('[role^="menuitem"]') ?? [])];
  const first = () => items()[0];

  function place() {
    const el = menu;
    if (!el) return;
    const w = el.offsetWidth;
    const h = el.offsetHeight;
    const up = y + h > innerHeight - 4;
    const at = Math.max(4, Math.min(x, innerWidth - w - 4));
    el.style.left = `${at}px`;
    el.style.top = `${up ? Math.max(4, y - h) : y}px`;
    el.style.transformOrigin = `${Math.min(w, Math.max(0, x - at))}px ${up ? '100%' : '0'}`;
    el.style.setProperty('--pop-from', up ? '4px' : '-4px');
  }

  function onKeydown(e: KeyboardEvent) {
    const all = items();
    const i = all.indexOf(document.activeElement as HTMLElement);
    const row = (document.activeElement as HTMLElement | null)?.dataset.item as MenuItemId | undefined;
    let next = -1;
    switch (e.key) {
      case 'ArrowDown':
      case 'ArrowUp':
        if (e.altKey && view === 'customize' && row) {
          e.preventDefault();
          void move(row, e.key === 'ArrowUp' ? -1 : 1);
          return;
        }
        intent.close();
        next = e.key === 'ArrowDown' ? (i + 1) % all.length : (i - 1 + all.length) % all.length;
        break;
      case 'Home':
        intent.close();
        next = 0;
        break;
      case 'End':
        intent.close();
        next = all.length - 1;
        break;
      case 'ArrowRight':
        if (i >= 0 && all[i]!.dataset.sub) {
          e.preventDefault();
          intent.openNow(i, 'key');
        }
        return;
      case 'Escape':
        e.preventDefault();
        if (sub) {
          intent.close();
          return;
        }
        if (view !== 'menu') {
          show('menu');
          return;
        }
        onClose(true);
        return;
      case 'Tab':
        onClose(false);
        return;
      default:
        return;
    }
    e.preventDefault();
    all[next]?.focus();
  }

  function onPointerDown(e: PointerEvent) {
    if (!menu?.contains(e.target as Node) && !flyout?.contains(e.target as Node)) onClose(false);
  }

  onMount(() => {
    void tick().then(() => {
      place();
      first()?.focus();
    });
    return dismissible(() => onClose(false));
  });
  // The pref may have changed since the menu last opened (another window, sync): the current value.
  onMount(() => {
    call('workspace.menu').then(
      (r) => {
        const items = (r as { items?: unknown } | null)?.items;
        if (typeof items === 'string' && view === 'menu') {
          entries = parseMenuPref(items);
          onPref?.(items);
          void tick().then(place);
        }
      },
      () => {},
    );
  });
</script>

<svelte:window onpointerdown={onPointerDown} onblur={() => onClose(false)} onresize={place} />

{#snippet glyph(paths: readonly string[])}
  <svg class="icon glyph" width="16" height="16" viewBox="0 0 24 24" aria-hidden="true" focusable="false">
    {#each paths as d (d)}<path {d} />{/each}
  </svg>
{/snippet}
{#snippet more()}
  <svg class="icon chev more" width="14" height="14" viewBox="0 0 24 24" aria-hidden="true"><path d="M9 6l6 6-6 6" /></svg>
{/snippet}

{#snippet icon(name: WsIconName)}
  <svg class="icon glyph" width="16" height="16" viewBox="0 0 24 24" aria-hidden="true" focusable="false">
    {#each WS_ICONS[name] as d (d)}<path {d} />{/each}
  </svg>
{/snippet}

<!-- svelte-ignore a11y_no_noninteractive_element_interactions -->
<div
  bind:this={menu}
  class="menu ws-menu"
  role="menu"
  tabindex="-1"
  aria-label={view === 'menu' ? 'New' : VIEW_LABEL[view]}
  data-view={view}
  onkeydown={onKeydown}
  onpointermove={onMenuPointer}
  onpointerover={onMenuPointer}
  onpointerleave={() => intent.leave()}
>
  {#if view === 'menu'}
    <button type="button" role="menuitem" tabindex="-1" data-run="tab" aria-keyshortcuts={keys?.aria || undefined} onclick={() => run('tab')}>
      {@render icon('newTab')}<span class="label">New browser tab</span>{#if keys}<kbd aria-hidden="true">{keys.text}</kbd>{/if}
    </button>
    {#each sections as s (s)}
      {@const list = shownIn(s)}
      {#if list.length}
        <div class="group" role="group" aria-label={SECTION_LABEL[s]}>
          <p class="heading" aria-hidden="true">{SECTION_LABEL[s]}</p>
          {#each list as e (e.id)}
            <button type="button" role="menuitem" tabindex="-1" data-run={e.id} onclick={() => run(e.id)}>
              {@render icon(itemDef(e.id).icon)}<span class="label">{itemDef(e.id).label}</span>
            </button>
          {/each}
        </div>
      {/if}
    {/each}
    <hr />
    {#each ['recent', 'deleted'] as const as id (id)}
      <button
        type="button"
        role="menuitem"
        tabindex="-1"
        data-run={id}
        data-sub={id}
        aria-haspopup="menu"
        aria-expanded={sub === id}
        aria-controls={sub === id ? 'ws-flyout' : undefined}
        onclick={(e) => intent.openNow(items().indexOf(e.currentTarget), e.detail === 0 ? 'key' : 'click')}
      >
        {@render glyph(id === 'recent' ? CLOCK : TRASH)}<span class="label">{SUB_LABEL[id]}</span>{@render more()}
      </button>
    {/each}
    <hr />
    <button type="button" role="menuitem" tabindex="-1" data-run="customize" class="foot" onclick={() => run('customize')}>
      {@render icon('customize')}<span class="label">Customize menu</span>
    </button>
  {:else}
    <div class="top">
      <button type="button" role="menuitem" tabindex="-1" class="back" aria-label="Back" onclick={() => show('menu')}>
        <svg class="icon chev" width="14" height="14" viewBox="0 0 24 24" aria-hidden="true"><path d="M15 6l-6 6 6 6" /></svg>
        <span class="label">{VIEW_LABEL[view]}</span>
      </button>
    </div>
  {/if}
  {#if view === 'customize'}
    {#each sections as s (s)}
      <div class="group" role="group" aria-label={SECTION_LABEL[s]} data-section={s}>
        <p class="heading" aria-hidden="true">{SECTION_LABEL[s]}</p>
        {#each sectionEntries(entries, s) as e (e.id)}
          <div class="crow" class:off={!e.shown} class:dragging={dragging === e.id} animate:flip={{ duration: still ? 0 : 180 }}>
            <span
              class="grip"
              aria-hidden="true"
              title="Drag to reorder"
              onpointerdown={(ev) => startDrag(ev, e.id)}
            >
              <svg width="10" height="14" viewBox="0 0 10 14"><circle cx="3" cy="3" r="1.1" /><circle cx="7" cy="3" r="1.1" /><circle cx="3" cy="7" r="1.1" /><circle cx="7" cy="7" r="1.1" /><circle cx="3" cy="11" r="1.1" /><circle cx="7" cy="11" r="1.1" /></svg>
            </span>
            <button
              type="button"
              role="menuitemcheckbox"
              tabindex="-1"
              data-item={e.id}
              aria-checked={e.shown}
              aria-describedby="ws-menu-hint"
              onclick={() => toggle(e.id)}
            >
              {@render icon(itemDef(e.id).icon)}<span class="label">{itemDef(e.id).label}</span>
              <span class="eye" aria-hidden="true">
                <svg class="icon" width="15" height="15" viewBox="0 0 24 24">
                  <path d="M2.5 12s3.5-6.5 9.5-6.5 9.5 6.5 9.5 6.5-3.5 6.5-9.5 6.5S2.5 12 2.5 12z" />
                  <path d="M12 9.5a2.5 2.5 0 1 0 0 5a2.5 2.5 0 1 0 0-5z" />
                  {#if !e.shown}<path d="M4 20 20 4" />{/if}
                </svg>
              </span>
            </button>
          </div>
        {/each}
      </div>
    {/each}
    <hr />
    <button type="button" role="menuitem" tabindex="-1" class="foot" onclick={reset}>
      <span class="label">Reset to default</span>
    </button>
  {/if}
  {#if view === 'customize'}<p class="sr-only" id="ws-menu-hint">Space shows or hides an item; Alt+Up and Alt+Down move it.</p>{/if}
  <p class="sr-only" aria-live="polite">{announce}</p>
</div>

{#if sub && subAnchor && menu}
  {@const deleted = sub === 'deleted'}
  <Flyout
    onElement={(el, on) => (flyout = on ? el : flyout === el ? undefined : flyout)}
    id="ws-flyout"
    class="ws-flyout"
    anchor={subAnchor}
    {menu}
    label={SUB_LABEL[sub]}
    focus={subFocus}
    onClose={() => intent.close()}
    onTab={() => onClose(false)}
    onEnter={() => intent.enterSub()}
  >
    <div class="sub-list" data-sub={sub}>
      {#if docs === null}
        <p class="empty" aria-live="polite">Loading…</p>
      {:else if docs.length === 0}
        <p class="empty" role="status">
          {docsFailed ? 'Could not load the list' : deleted ? 'Nothing deleted in the last 30 days' : 'No documents yet'}
        </p>
      {:else}
        <div class="group docs" role="group" aria-label={SUB_LABEL[sub]}>
          {#each docs as d (d.id)}
            {@const when = timeAgo(d.at, now)}
            <button
              type="button"
              role="menuitem"
              tabindex="-1"
              class="doc"
              data-doc={d.id}
              aria-label={deleted
                ? `Restore ${d.title}, deleted ${when.toLowerCase()}`
                : `${d.title}, ${itemDef(d.kind).label}, edited ${when.toLowerCase()}`}
              onclick={() => openDoc(d, deleted)}
            >
              {@render icon(itemDef(d.kind).icon)}
              <span class="text">
                <span class="label">{d.title}</span>
                <span class="sub">{deleted ? `Deleted ${when.toLowerCase()}` : `${itemDef(d.kind).label} · ${when}`}</span>
              </span>
              {#if deleted}<span class="restore" aria-hidden="true">Restore</span>{/if}
            </button>
          {/each}
        </div>
        {#if deleted}<p class="note">Kept for 30 days, then removed for good.</p>{/if}
      {/if}
    </div>
  </Flyout>
{/if}

<style>
  .ws-menu {
    position: fixed;
    left: 0;
    top: 0;
    z-index: 10;
    width: min(236px, calc(100vw - 8px));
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
  .ws-menu:focus-visible {
    outline: none;
  }
  [role^='menuitem'] {
    display: flex;
    align-items: center;
    gap: 10px;
    width: 100%;
    min-height: 30px;
    padding: 5px 10px 5px 8px;
    border-radius: var(--radius-md);
    color: var(--text-primary);
    text-align: start;
    line-height: 1.3;
    transition:
      background-color var(--motion-micro) var(--ease-standard),
      scale var(--motion-standard) var(--ease-spring);
  }
  [role^='menuitem']:hover,
  [role^='menuitem']:focus-visible {
    background: var(--surface-hover);
    transition-duration: var(--motion-instant), var(--motion-standard);
  }
  [role^='menuitem']:active {
    background: var(--surface-pressed);
    scale: 0.985;
  }
  [role^='menuitem']:focus-visible {
    outline: none;
    box-shadow: inset 0 0 0 var(--focus-w) var(--focus-ring);
  }
  .label {
    flex: 1;
    min-width: 0;
    overflow: hidden;
    text-overflow: ellipsis;
    white-space: nowrap;
  }
  .glyph {
    flex: none;
    color: var(--text-secondary);
    transition: color var(--motion-micro) var(--ease-standard);
  }
  [role^='menuitem']:is(:hover, :focus-visible) .glyph {
    color: var(--accent);
  }
  kbd {
    flex: none;
    color: var(--text-tertiary);
    font: inherit;
    font-size: var(--text-xs);
    font-variant-numeric: tabular-nums;
    letter-spacing: 0.01em;
  }
  .heading {
    margin: 8px 10px 3px;
    color: var(--text-tertiary);
    font-size: var(--text-2xs);
    font-weight: var(--weight-semibold);
    letter-spacing: 0.08em;
    text-transform: uppercase;
    user-select: none;
  }
  /* The menu's last row ("Customize menu", "Reset to default"): a normal item (never dimmed like a disabled one),
     set apart by the separator above it; its icon stays quiet until hovered like every icon here. */
  .foot {
    color: var(--text-primary);
  }
  hr {
    height: 1px;
    margin: var(--space-1) 10px;
    border: 0;
    background: var(--border);
  }
  /* Customize. */
  .top {
    margin-bottom: 2px;
  }
  .back {
    font-weight: var(--weight-semibold);
  }
  .chev {
    flex: none;
    margin: 0 -1px;
    color: var(--text-tertiary);
  }
  .crow {
    position: relative;
    display: flex;
    align-items: center;
    border-radius: var(--radius-md);
  }
  .crow [role='menuitemcheckbox'] {
    padding-inline-start: 22px;
  }
  .crow.off .label,
  .crow.off .glyph {
    color: var(--text-tertiary);
  }
  .crow.dragging {
    z-index: 1;
    background: var(--surface-raised);
    box-shadow: var(--shadow-popover);
  }
  .grip {
    position: absolute;
    inset-inline-start: 4px;
    z-index: 1;
    display: grid;
    place-items: center;
    width: 16px;
    height: 24px;
    color: var(--text-tertiary);
    fill: currentColor;
    cursor: grab;
    opacity: 0;
    touch-action: none;
    transition: opacity var(--motion-micro) var(--ease-standard);
  }
  .crow:hover .grip,
  .crow:focus-within .grip,
  .crow.dragging .grip {
    opacity: 1;
  }
  .crow.dragging .grip {
    cursor: grabbing;
  }
  /* Recent / Recently deleted: their flyout (menu/Flyout.svelte) and the open item. */
  [role='menuitem'][aria-expanded='true'] {
    background: var(--surface-hover);
  }
  [role='menuitem'][aria-expanded='true'] .glyph {
    color: var(--accent);
  }
  [role='menuitem'][aria-expanded='true'] .chev {
    color: var(--text-secondary);
  }
  .sub-list {
    width: 216px;
    max-width: 100%;
  }
  .more {
    margin-inline-end: -3px;
  }
  .chev:dir(rtl) {
    scale: -1 1;
  }
  .doc {
    min-height: 40px;
    padding-block: 4px;
  }
  .text {
    display: flex;
    flex: 1;
    flex-direction: column;
    min-width: 0;
  }
  .sub {
    overflow: hidden;
    color: var(--text-tertiary);
    font-size: var(--text-xs);
    text-overflow: ellipsis;
    white-space: nowrap;
  }
  .restore {
    flex: none;
    padding: 2px 8px;
    border-radius: var(--radius-full);
    background: var(--surface-hover);
    color: var(--text-secondary);
    font-size: var(--text-xs);
    font-weight: var(--weight-semibold);
    transition:
      background-color var(--motion-micro) var(--ease-standard),
      color var(--motion-micro) var(--ease-standard);
  }
  .doc:is(:hover, :focus-visible) .restore {
    background: var(--accent);
    color: var(--accent-text);
  }
  .empty,
  .note {
    margin: 6px 10px 8px;
    color: var(--text-tertiary);
    font-size: var(--text-xs);
    line-height: 1.4;
  }
  .empty {
    padding-block: 6px;
    color: var(--text-secondary);
    font-size: inherit;
  }
  .note {
    margin-top: 4px;
  }
  .eye {
    display: grid;
    flex: none;
    place-items: center;
    color: var(--text-tertiary);
  }
  [role='menuitemcheckbox'][aria-checked='true'] .eye {
    color: var(--text-secondary);
  }
  @media (forced-colors: active) {
    [role^='menuitem']:hover,
    [role^='menuitem']:focus-visible {
      outline: 2px solid Highlight;
    }
  }
</style>
