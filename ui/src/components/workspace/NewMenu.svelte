<script lang="ts">
  // The sidebar's "new" menu (WRK-001), a lazy chunk (./open.ts): right-click on the tab list's empty space or on
  // the New tab row. "New browser tab", then the Workspace section (a new document of that kind in a new tab,
  // workspace.open), the Utilities section (Vault: its page; Stash: the footer's popover) and "Customize menu",
  // which shows, hides and reorders the items in place (pref appearance.workspaceMenu, workspace.setMenu).
  // WAI-ARIA menu like the tab menu: Up/Down/Home/End move, Enter/Space activate, Esc closes (or leaves Customize),
  // Tab or a click elsewhere closes. In Customize, Space shows/hides an item and Alt+Up/Down moves it; rows can be
  // dragged by their grip too. A live region says what changed.
  import { onMount, tick } from 'svelte';
  import { flip } from 'svelte/animate';
  import { dismissible } from '../../lib/dismiss';
  import { call, send, ui } from '../../lib/store.svelte';
  import { WS_ICONS, type WsIconName } from '../../lib/workspaceIcons';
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
    DEFAULT_MENU,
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
  const keys = newTabKeys(mac);
  const still = matchMedia('(prefers-reduced-motion: reduce)').matches;

  // svelte-ignore state_referenced_locally
  let entries = $state<MenuEntry[]>(parseMenuPref(initial));
  let view = $state<'menu' | 'customize'>('menu');
  let menu: HTMLDivElement | undefined = $state();
  let announce = $state('');
  const sections: Section[] = ['workspace', 'utilities'];

  // Stash lives in the footer, which private windows do not show (<html data-private>).
  const available = (id: MenuItemId) => !(id === 'stash' && ui.private);
  const shownIn = (s: Section) => sectionEntries(entries, s).filter((e) => e.shown && available(e.id));

  function run(id: MenuItemId | 'tab' | 'customize') {
    if (id === 'customize') {
      view = 'customize';
      void tick().then(() => (place(), first()?.focus()));
      return;
    }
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
        next = e.key === 'ArrowDown' ? (i + 1) % all.length : (i - 1 + all.length) % all.length;
        break;
      case 'Home':
        next = 0;
        break;
      case 'End':
        next = all.length - 1;
        break;
      case 'Escape':
        e.preventDefault();
        if (view === 'customize') {
          view = 'menu';
          void tick().then(() => (place(), first()?.focus()));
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
    if (!menu?.contains(e.target as Node)) onClose(false);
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
  aria-label={view === 'menu' ? 'New' : 'Customize menu'}
  data-view={view}
  onkeydown={onKeydown}
>
  {#if view === 'menu'}
    <button type="button" role="menuitem" tabindex="-1" data-run="tab" aria-keyshortcuts={keys.aria} onclick={() => run('tab')}>
      {@render icon('newTab')}<span class="label">New browser tab</span><kbd aria-hidden="true">{keys.text}</kbd>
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
    <button type="button" role="menuitem" tabindex="-1" data-run="customize" class="quiet" onclick={() => run('customize')}>
      {@render icon('customize')}<span class="label">Customize menu</span>
    </button>
  {:else}
    <div class="top">
      <button
        type="button"
        role="menuitem"
        tabindex="-1"
        class="back"
        aria-label="Back"
        onclick={() => {
          view = 'menu';
          void tick().then(() => (place(), first()?.focus()));
        }}
      >
        <svg class="icon chev" width="14" height="14" viewBox="0 0 24 24" aria-hidden="true"><path d="M15 6l-6 6 6 6" /></svg>
        <span class="label">Customize menu</span>
      </button>
    </div>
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
    <button type="button" role="menuitem" tabindex="-1" class="quiet" onclick={reset}>
      <span class="label">Reset to default</span>
    </button>
  {/if}
  {#if view === 'customize'}<p class="sr-only" id="ws-menu-hint">Space shows or hides an item; Alt+Up and Alt+Down move it.</p>{/if}
  <p class="sr-only" aria-live="polite">{announce}</p>
</div>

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
  .quiet {
    color: var(--text-secondary);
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
