<script lang="ts">
  // Window chrome of the sidebar (WIN-002, OSW-001, VT-002), a lazy chunk (sidebar JS budget) that App.svelte
  // mounts right after the bridge connects: reports the theme colors for the native title strip, and renders the
  // tab panel's resize handle (expanded) or the icon rail's own buttons (collapsed, with styles/rail.css). It also
  // opens a collapsed panel over the page on hover / closes it when the pointer or the focus leaves (lib/panel.ts).
  // It also starts lib/sidebarBasics.ts (sidebar text drops, active tab kept in view) and synctabs/host.ts
  // (tabs from other devices, tabs sent to this device: SYNC-011, SYNC-012).
  import { onMount } from 'svelte';
  import Icon from './Icon.svelte';
  import { startSyncTabs } from './synctabs/host';
  import { focusOut, grip, gripKey, hover, startFrameColors } from '../lib/panel';
  import { send, ui } from '../lib/store.svelte';
  import { startSidebarBasics } from '../lib/sidebarBasics';

  let anchor: HTMLElement | undefined = $state();

  onMount(() => {
    startFrameColors();
    const aside = anchor?.closest<HTMLElement>('.sidebar');
    if (!aside) return;
    const enter = () => hover(true);
    const leave = () => hover(false);
    const out = (e: FocusEvent) => focusOut(e, aside);
    aside.addEventListener('pointerenter', enter);
    aside.addEventListener('pointerleave', leave);
    aside.addEventListener('focusout', out);
    // Text drops onto the sidebar (DND-001) and the active tab kept in view (TAB-007).
    const stopBasics = startSidebarBasics(aside);
    const stopSyncTabs = startSyncTabs(aside);
    return () => {
      stopBasics();
      stopSyncTabs();
      aside.removeEventListener('pointerenter', enter);
      aside.removeEventListener('pointerleave', leave);
      aside.removeEventListener('focusout', out);
    };
  });
</script>

<span class="anchor" bind:this={anchor} hidden></span>
{#if ui.rail}
  <!-- The address field becomes a search button that opens the panel over the page and focuses the field. -->
  <button class="icon-button rail-btn" type="button" aria-label="Search or enter address" title="Search or enter address" onclick={() => send('sidebar.peek', { open: true, focus: true })}>
    <Icon name="search" />
  </button>
  <button class="icon-button rail-btn" type="button" aria-label="Expand tab panel" title="Expand tab panel" onclick={() => send('sidebar.setCollapsed', { collapsed: false })}>
    <Icon name="chevron" />
  </button>
{:else}
  <!-- A window splitter (focusable separator): drag, Left/Right keys, double-click resets the width. -->
  <!-- svelte-ignore a11y_no_noninteractive_element_interactions, a11y_no_noninteractive_tabindex -->
  <div
    class="grip"
    role="separator"
    aria-orientation="vertical"
    aria-label="Resize tab panel"
    aria-valuemin={200}
    aria-valuemax={480}
    aria-valuenow={ui.layout.width}
    tabindex="0"
    onpointerdown={(e) => grip(e, e.currentTarget)}
    ondblclick={() => send('commands.run', { id: 'tabPanel.resetWidth' })}
    onkeydown={gripKey}
  ></div>
{/if}

<style>
  /* On the sidebar's right edge (the sidebar is position: relative). */
  .grip {
    position: absolute;
    inset: 0 0 0 auto;
    width: 5px;
    z-index: 7;
    cursor: col-resize;
  }
  .rail-btn {
    margin: 2px auto 0;
  }
</style>
