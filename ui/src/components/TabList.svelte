<script lang="ts">
  import Favicon from './Favicon.svelte';
  import Icon from './Icon.svelte';
  import { send, ui } from '../lib/store.svelte';
  import { slideUpFrom, tabFlip, tabIn, tabOut } from '../lib/motion';
  import { hostOf } from '../lib/url';
  import type { Tab } from '../lib/types';

  const isMac = /Mac/i.test(navigator.platform);

  let list: HTMLDivElement | undefined = $state();
  let newTabButton: HTMLButtonElement | undefined = $state();
  /** Tab that owns the roving tabindex (last focused), falling back to the active tab. */
  let focusedId: number | null = $state(null);
  /** Set when a focused tab is closed from the keyboard; focus moves to its neighbour once it is gone. */
  let pendingFocus: { closedId: number; index: number } | null = null;

  const rovingId = $derived(
    focusedId !== null && ui.tabs.some((t) => t.id === focusedId) ? focusedId : (ui.activeId ?? ui.tabs[0]?.id ?? null),
  );

  const label = (t: Tab) => t.title.trim() || hostOf(t.url) || t.url || 'New Tab';
  const tooltip = (t: Tab) => {
    const host = hostOf(t.url);
    return host && host !== label(t) ? `${label(t)}\n${host}` : label(t);
  };

  function focusIndex(index: number): void {
    const tab = ui.tabs[index];
    if (!tab) return;
    focusedId = tab.id;
    list?.querySelector<HTMLElement>(`[data-tab-id="${tab.id}"]`)?.focus();
  }

  function activate(id: number): void {
    focusedId = id;
    if (id !== ui.activeId) send('tabs.activate', { id });
  }

  /** Ids already sent to tabs.close; repeated clicks before the next snapshot are ignored. */
  const closing = new Set<number>();

  function close(id: number): void {
    if (closing.has(id)) return;
    closing.add(id);
    if (list?.contains(document.activeElement)) {
      pendingFocus = { closedId: id, index: ui.tabs.findIndex((t) => t.id === id) };
    }
    void send('tabs.close', { id }).then(() => closing.delete(id));
  }

  $effect(() => {
    const tabs = ui.tabs;
    if (!pendingFocus || tabs.some((t) => t.id === pendingFocus!.closedId)) return;
    const index = Math.min(pendingFocus.index, tabs.length - 1);
    pendingFocus = null;
    if (index >= 0) focusIndex(index);
    else newTabButton?.focus();
  });

  // When a row is removed the rows below slide up (animate:tabFlip); move the "New tab" row with them.
  let newTabTop: number | null = null;
  $effect.pre(() => {
    void ui.tabs;
    newTabTop = newTabButton?.getBoundingClientRect().top ?? null;
  });
  $effect(() => {
    void ui.tabs;
    if (!newTabButton || newTabTop === null) return;
    slideUpFrom(newTabButton, newTabTop - newTabButton.getBoundingClientRect().top);
    newTabTop = null;
  });

  function onTabKeydown(e: KeyboardEvent, index: number, id: number): void {
    const last = ui.tabs.length - 1;
    switch (e.key) {
      case 'ArrowDown':
        if (index < last) focusIndex(index + 1);
        else newTabButton?.focus();
        break;
      case 'ArrowUp':
        focusIndex(Math.max(0, index - 1));
        break;
      case 'Home':
        focusIndex(0);
        break;
      case 'End':
        focusIndex(last);
        break;
      case 'Enter':
      case ' ':
        activate(id);
        break;
      case 'Delete':
        close(id);
        break;
      case 'Backspace':
        if (!isMac) return;
        close(id);
        break;
      default:
        return;
    }
    e.preventDefault();
  }

  function onNewTabKeydown(e: KeyboardEvent): void {
    if (e.key === 'ArrowUp' && ui.tabs.length > 0) {
      e.preventDefault();
      focusIndex(ui.tabs.length - 1);
    }
  }
</script>

<div class="scroller">
  {#if !ui.connected}
    <div class="skeleton" aria-hidden="true">
      <span></span><span></span><span></span>
    </div>
  {:else}
    <div class="tabs" role="tablist" aria-orientation="vertical" aria-label="Open tabs" bind:this={list}>
      {#each ui.tabs as tab, index (tab.id)}
        {@const active = tab.id === ui.activeId}
        <div
          class="tab"
          class:active
          role="tab"
          data-tab-id={tab.id}
          aria-selected={active}
          aria-busy={tab.loading}
          aria-keyshortcuts="Delete"
          tabindex={tab.id === rovingId ? 0 : -1}
          title={tooltip(tab)}
          animate:tabFlip
          in:tabIn
          out:tabOut
          onclick={() => activate(tab.id)}
          onmousedown={(e) => {
            if (e.button === 1) e.preventDefault(); // no autoscroll on middle click
          }}
          onauxclick={(e) => {
            if (e.button === 1) close(tab.id);
          }}
          onkeydown={(e) => onTabKeydown(e, index, tab.id)}
          onfocus={() => (focusedId = tab.id)}
        >
          <Favicon {tab} />
          <span class="title">{label(tab)}</span>
          {#if tab.loading}<span class="sr-only">, loading</span>{/if}
          <button
            class="close"
            type="button"
            tabindex="-1"
            aria-label="Close {label(tab)}"
            title="Close tab"
            onmousedown={(e) => e.preventDefault()}
            onclick={(e) => {
              e.stopPropagation();
              close(tab.id);
            }}
          >
            <Icon name="close" size={14} />
          </button>
        </div>
      {/each}
    </div>
    {#if ui.tabs.length === 0}
      <p class="empty">No open tabs</p>
    {/if}
    <button class="new-tab" type="button" bind:this={newTabButton} onclick={() => send('tabs.new', {})} onkeydown={onNewTabKeydown}>
      <span class="plus"><Icon name="plus" size={14} /></span>
      <span>New tab</span>
    </button>
  {/if}
</div>

<style>
  .scroller {
    flex: 1;
    min-height: 0;
    overflow-x: hidden;
    overflow-y: auto;
    padding: var(--space-1) var(--space-2) var(--space-2);
    scrollbar-width: thin;
    scrollbar-color: var(--border-strong) transparent;
  }

  .tabs {
    position: relative; /* containing block for rows animating out */
    display: flex;
    flex-direction: column;
    gap: 2px;
  }

  .tab,
  .new-tab {
    position: relative;
    display: flex;
    align-items: center;
    gap: var(--space-2);
    width: 100%;
    height: var(--row-h);
    padding: 0 var(--space-1) 0 var(--space-2);
    border-radius: var(--radius-md);
    color: var(--text-primary);
    transition: background-color var(--motion-micro) var(--ease-standard);
  }
  .tab:hover,
  .new-tab:hover {
    background: var(--surface-hover);
  }
  .tab:active:not(:has(.close:active)) {
    background: var(--surface-pressed);
  }
  .tab:focus-visible,
  .new-tab:focus-visible {
    outline-offset: -2px;
  }

  .tab.active {
    background: var(--tab-active);
  }
  .tab.active:hover {
    background: var(--tab-active-hover);
  }
  /* Accent marker: shape, not only color, distinguishes the active row. */
  .tab.active::before {
    content: '';
    position: absolute;
    left: 0;
    top: 8px;
    bottom: 8px;
    width: 3px;
    border-radius: var(--radius-full);
    background: var(--accent);
  }

  .title {
    flex: 1;
    min-width: 0;
    overflow: hidden;
    white-space: nowrap;
    text-overflow: ellipsis;
  }
  .tab.active .title {
    font-weight: var(--weight-medium);
  }

  .close {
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
      background-color var(--motion-micro) var(--ease-standard);
  }
  .tab:hover .close,
  .tab:focus-visible .close {
    opacity: 1;
  }
  .close:hover {
    background: var(--surface-pressed);
    color: var(--text-primary);
  }

  .new-tab {
    margin-top: 2px;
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
    .tab.active::before {
      background: Highlight;
    }
  }
</style>
