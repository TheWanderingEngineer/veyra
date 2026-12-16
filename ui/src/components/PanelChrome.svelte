<script lang="ts">
  // Window chrome of the sidebar (WIN-002, OSW-001, VT-002), a lazy chunk (sidebar JS budget) that App.svelte
  // mounts right after the bridge connects: reports the theme colors for the native title strip, and renders the
  // tab panel's resize handle (expanded) or the icon rail's own buttons (collapsed, with styles/rail.css). It also
  // opens a collapsed panel over the page on hover / closes it when the pointer or the focus leaves (lib/panel.ts).
  // It also starts lib/sidebarBasics.ts (sidebar text drops, active tab kept in view) and synctabs/host.ts
  // (tabs from other devices, tabs sent to this device: SYNC-011, SYNC-012) and readinglist/host.ts (reading list
  // sheet and the address field's reader buttons: RL-001, PG-006) and the translate button (translate/control.svelte.ts:
  // TRN-001, TRN-004) and the VPN badge (vpn/control.svelte.ts: VPN-009) and spaces (spaces/host.ts: WS-002, TAB-013).
  import { onMount } from 'svelte';
  import Icon from './Icon.svelte';
  import { startSyncTabs } from './synctabs/host';
  import { startReadingList } from './readinglist/host';
  import { startAgent } from './agent/host.svelte';
  import { startExtensionMenu } from './extensions/hook';
  import { focusOut, grip, gripKey, hover, startFrameColors } from '../lib/panel';
  import { onFeatureEvent, send, ui } from '../lib/store.svelte';
  import { startSidebarBasics } from '../lib/sidebarBasics';
  import { keysOf } from '../lib/commandKeys.svelte';

  let anchor: HTMLElement | undefined = $state();

  // VT-002: the rail's expand button; its shortcut in the platform's style (as in the main menu), the user's own
  // once known (KEY-002).
  const shortcut = $derived(
    keysOf(
      'tabPanel.toggle',
      /mac/i.test(navigator.platform) ? { text: '⇧⌘,', aria: 'Meta+Shift+Comma' } : { text: 'Ctrl+Shift+,', aria: 'Control+Shift+Comma' },
    ),
  );
  const expand = () => send('sidebar.setCollapsed', { collapsed: false });
  // <html data-peek>: the collapsed panel is open over the page (styles/rail.css: menus opened from the rail).
  $effect(() => void document.documentElement.toggleAttribute('data-peek', ui.layout.collapsed && ui.layout.peek));
  // WIN-007 focus mode: <html data-zen> while the panel is only its thin edge (lazy styles/zen.css).
  $effect(() => {
    const zen = !!ui.layout.zen && !ui.layout.peek;
    document.documentElement.toggleAttribute('data-zen', zen);
    if (zen) void import('../styles/zen.css');
  });
  // VT-006: the auto-hiding panel slides in natively (its width grows); <html data-autohide> pins the content to the
  // full width at the right edge meanwhile (lazy styles/autohide.css), so it slides instead of reflowing.
  $effect(() => {
    const on = !!ui.layout.autoHide;
    const root = document.documentElement;
    root.toggleAttribute('data-autohide', on);
    root.toggleAttribute('data-autohide-out', on && !ui.layout.autoHideShown);
    if (on) {
      root.style.setProperty('--autohide-w', `${ui.layout.width}px`);
      void import('../styles/autohide.css');
    }
  });
  // WRK-001: a right-click (or the context-menu key) on the tab list's empty space or on its New tab row opens the
  // "new" menu (components/workspace, a lazy chunk); a tab or group keeps its own menu (TabList). Here, not in the
  // tab list, so the sidebar's startup code stays as is.
  onMount(() => {
    const open = (e: MouseEvent) => {
      const t = e.target as Element;
      if (!t.closest?.('.scroller') || t.closest('[data-key]')) return;
      e.preventDefault();
      void import('./workspace/open').then((m) =>
        m.openNewMenu(e.clientX, e.clientY, document.querySelector<HTMLElement>('.scroller .new-tab')),
      );
    };
    document.addEventListener('contextmenu', open);
    return () => document.removeEventListener('contextmenu', open);
  });
  // TAB-012: "Already open in another tab" (the tabs pack chunk, lib/tabsPlus.svelte.ts).
  onFeatureEvent('tabs.duplicate', (d) => void import('../lib/tabsPlus.svelte').then((m) => m.showDuplicate(d)));
  // TAB-016: the undo notice (lib/tabsPlus2.ts). TAB-017: ghost tabs' rows get data-ghost (styles/ghost.css, loaded
  // with the first ghost) and say so to assistive technology; kept here so the tab list's startup code stays as is.
  onFeatureEvent('tabs.undo', (d) => void import('../lib/tabsPlus2').then((m) => m.showUndo(d)));
  // MEM-009: tabs that never sleep get data-awake (styles/awake.css, loaded with the first one) the same way.
  let ghosts = new Set<string>();
  let awake = new Set<string>();
  let marked = false;
  function markGhosts(): void {
    if (!ghosts.size && !awake.size && !marked) return;
    marked = ghosts.size + awake.size > 0;
    for (const row of document.querySelectorAll<HTMLElement>('.tabs .tab[data-key]')) {
      const key = row.dataset.key ?? '';
      const on = ghosts.has(key);
      const keep = awake.has(key);
      if (on === row.hasAttribute('data-ghost') && keep === row.hasAttribute('data-awake')) continue;
      row.toggleAttribute('data-ghost', on);
      row.toggleAttribute('data-awake', keep);
      const say = [on && 'Ghost tab', keep && 'Never sleeps'].filter(Boolean).join(', ');
      if (say) row.setAttribute('aria-description', say);
      else row.removeAttribute('aria-description');
    }
  }
  $effect(() => {
    ghosts = new Set(ui.tabs.filter((t) => t.ghost).map((t) => `t${t.id}`));
    awake = new Set(ui.tabs.filter((t) => t.keepAwake).map((t) => `t${t.id}`));
    if (ghosts.size) void import('../styles/ghost.css');
    if (awake.size) void import('../styles/awake.css');
    markGhosts();
  });
  // SYNC-019: the first item another device put on the clipboard (once per profile; docs/bridge/clipshare.md).
  onFeatureEvent('clipshare.received', (d) => void import('../lib/toast').then((m) => m.toast(`Copied on your ${String(d.from).slice(0, 40)}: ready to paste here`)));

  onMount(() => {
    startFrameColors();
    const aside = anchor?.closest<HTMLElement>('.sidebar');
    if (!aside) return;
    const enter = () => hover(true);
    const leave = () => hover(false);
    // VT-006: the auto-hiding panel stays in while it has the keyboard focus: a text field (the address field, a
    // tab's name), a dialog, or anything reached with the keyboard. A click on a tab row only focuses it in passing
    // (the panel still slides out once the pointer leaves).
    let holding = false;
    const hold = (on: boolean) => {
      if (on === holding || (on && !ui.layout.autoHide)) return;
      holding = on;
      void send('sidebar.autoHideHold', { on });
    };
    const focusIn = (e: FocusEvent) => {
      const t = e.target as Element;
      hold(!!t.closest?.('input, textarea, [contenteditable="true"], [role="dialog"]') || !!t.matches?.(':focus-visible'));
    };
    const out = (e: FocusEvent) => {
      focusOut(e, aside);
      if (!aside.contains(e.relatedTarget as Node | null)) hold(false);
    };
    aside.addEventListener('focusin', focusIn);
    // A double-click on the rail's empty space (not on a control, a tab or the window's drag area) expands it.
    const dbl = (e: MouseEvent) => {
      if (ui.rail && !(e.target as Element).closest('button, input, a, [data-key], [role="menu"], [role="dialog"], .spacer, .lights')) void expand();
    };
    aside.addEventListener('pointerenter', enter);
    aside.addEventListener('pointerleave', leave);
    aside.addEventListener('focusout', out);
    aside.addEventListener('dblclick', dbl);
    // Text drops onto the sidebar (DND-001) and the active tab kept in view (TAB-007).
    const stopBasics = startSidebarBasics(aside);
    const stopSyncTabs = startSyncTabs(aside);
    const stopReadingList = startReadingList(aside);
    // AGT-004/005: Claude's approval cards, the glow and pill with Stop (agent/host.svelte.ts, overlay lazy).
    const stopAgent = startAgent(aside);
    // WS-001: the rows of a split view pair look joined (lib/splitMarks.ts, lazy).
    let stopSplit: (() => void) | undefined;
    void import('../lib/splitMarks').then((m) => {
      if (!gone) stopSplit = m.startSplitMarks(aside);
    });
    // TAB-017: rows the tab list creates later (a group expanded, a tab moved) get their ghost mark too.
    const rows = new MutationObserver(markGhosts);
    rows.observe(aside, { childList: true, subtree: true });
    const stopExtensionMenu = startExtensionMenu(aside); // EXT-011: the extension buttons' menu.
    // TRN-001/004: the translate button of the navigation row, its own lazy chunk (translate/control.svelte.ts).
    let stopTranslate: (() => void) | undefined;
    let gone = false;
    void import('./translate/control.svelte').then((m) => {
      if (!gone) stopTranslate = m.install(aside);
    });
    // VPN-009: the address field's VPN badge and quick switch, its own lazy chunk (vpn/control.svelte.ts).
    let stopVpn: (() => void) | undefined;
    void import('./vpn/control.svelte').then((m) => {
      if (!gone) stopVpn = m.install(aside);
    });
    // WS-002 spaces (switcher, swipe, tint) and TAB-013's cleanup sheet, their own lazy chunk (spaces/host.ts).
    let stopSpaces: (() => void) | undefined;
    void import('./spaces/host').then((m) => {
      if (!gone) stopSpaces = m.startSpaces(aside);
    });
    return () => {
      stopBasics();
      stopSyncTabs();
      stopReadingList();
      stopAgent();
      rows.disconnect();
      stopExtensionMenu();
      gone = true;
      stopTranslate?.();
      stopSplit?.();
      stopVpn?.();
      stopSpaces?.();
      aside.removeEventListener('pointerenter', enter);
      aside.removeEventListener('pointerleave', leave);
      aside.removeEventListener('focusout', out);
      aside.removeEventListener('focusin', focusIn);
      aside.removeEventListener('dblclick', dbl);
    };
  });
</script>

<span class="anchor" bind:this={anchor} hidden></span>
{#if ui.rail}
  <!-- First in the rail (styles/rail.css): back to the full tab panel. Same as Ctrl+Shift+, and the main menu's
       "Expand tab panel"; a double-click on the rail's empty space does it too. -->
  <button
    class="icon-button rail-btn rail-expand"
    type="button"
    aria-label="Expand sidebar"
    title={shortcut ? `Expand sidebar (${shortcut.text})` : 'Expand sidebar'}
    aria-keyshortcuts={shortcut?.aria || undefined}
    onclick={expand}
  >
    <!-- A panel with a narrow left column and an arrow out of it. -->
    <svg class="icon" width="18" height="18" viewBox="0 0 24 24" aria-hidden="true">
      <path d="M5 4.5h14A1.5 1.5 0 0 1 20.5 6v12a1.5 1.5 0 0 1-1.5 1.5H5A1.5 1.5 0 0 1 3.5 18V6A1.5 1.5 0 0 1 5 4.5zM9.5 4.5v15M13.5 9l3 3-3 3" />
    </svg>
  </button>
  <!-- The address field becomes a search button that opens the panel over the page and focuses the field. -->
  <button class="icon-button rail-btn rail-search" type="button" aria-label="Search or enter address" title="Search or enter address" onclick={() => send('sidebar.peek', { open: true, focus: true })}>
    <Icon name="search" />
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
</style>
