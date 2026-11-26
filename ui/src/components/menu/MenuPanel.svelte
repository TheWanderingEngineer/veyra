<script lang="ts">
  // The main menu itself (UI-050), loaded on first open (lazy chunk). WAI-ARIA menu pattern: Up/Down (and
  // Left/Right in the zoom row) move between items, Home/End jump, Enter/Space activate, Esc closes and returns
  // focus to the menu button, Tab or a click elsewhere closes. Every action goes through a core bridge command
  // (ui/BRIDGE.md), the same code as the keyboard shortcut shown next to it. Shortcuts are announced through
  // aria-keyshortcuts; the visible hint is hidden from assistive technology so item names stay plain.
  import { onMount } from 'svelte';
  import { dismissible } from '../../lib/dismiss';
  import { call, send, ui } from '../../lib/store.svelte';
  import { update } from '../../lib/update.svelte';

  let {
    button,
    focus,
    onClose,
  }: { button?: HTMLElement; focus: 'first' | 'last'; onClose: (returnFocus: boolean) => void } = $props();

  let menu: HTMLDivElement | undefined = $state();

  const mac = /mac/i.test(navigator.platform);

  interface Keys {
    text: string; // "Ctrl+Shift+N" / "⇧⌘N"
    aria: string; // "Control+Shift+N" / "Meta+Shift+N"
  }
  /** A Ctrl/Cmd shortcut in the platform's style. */
  const keys = (key: string, shift = false, alt = false): Keys => ({
    text: mac ? `${alt ? '⌥' : ''}${shift ? '⇧' : ''}⌘${key}` : `Ctrl+${shift ? 'Shift+' : ''}${alt ? 'Alt+' : ''}${key}`,
    aria: `${mac ? 'Meta' : 'Control'}+${shift ? 'Shift+' : ''}${alt ? 'Alt+' : ''}${key}`,
  });

  interface Entry {
    label: string;
    keys?: Keys;
    run: () => unknown;
  }
  const page = (url: string) => () => send('tabs.new', { url });

  const windows: Entry[] = [
    { label: 'New tab', keys: keys('T'), run: () => send('tabs.new', {}) },
    { label: 'New window', keys: keys('N'), run: () => send('window.new', {}) },
    { label: 'New private window', keys: keys('N', true), run: () => send('window.newPrivate', {}) },
  ];
  const pages: Entry[] = [
    { label: 'History', keys: mac ? keys('Y') : keys('H'), run: page('veyra://history/') },
    { label: 'Downloads', keys: keys('J', mac), run: page('veyra://downloads/') },
    // The favorites manager (veyra://bookmarks/; favorites are the bookmarks, BMK-003).
    { label: 'Favorites', keys: mac ? keys('B', false, true) : keys('O', true), run: page('veyra://bookmarks/') },
    // SYNC-011: the sheet over the sidebar (components/synctabs/host.svelte.ts listens). Not in private windows.
    ...(ui.private ? [] : [{ label: 'Tabs from other devices', run: () => document.dispatchEvent(new Event('veyra:synced-tabs')) }]),
  ];
  const tools: Entry[] = [
    { label: 'Command palette…', keys: keys('P', true), run: () => send('palette.open', {}) },
    // VT-002: the same command as the shortcut (and the rail's expand button).
    {
      label: ui.layout.collapsed ? 'Expand tab panel' : 'Collapse tab panel',
      keys: keys(',', true),
      run: () => send('commands.run', { id: 'tabPanel.toggle' }),
    },
    { label: 'Print…', keys: keys('P'), run: () => send('tabs.print', {}) },
    { label: 'Find…', keys: keys('F'), run: () => send('tabs.find', {}) },
  ];
  const app: Entry[] = [
    { label: 'Manage profiles', run: page('veyra://settings/#profiles') },
    { label: 'Settings', keys: mac ? keys(',') : undefined, run: page('veyra://settings/') },
    { label: 'About Veyra', run: page('veyra://settings/#about') },
    { label: mac ? 'Quit Veyra' : 'Exit', keys: mac ? keys('Q') : undefined, run: () => send('app.quit', {}) },
  ];
  // Shown first while a staged update waits for a restart (UPD-001, UPD-006; docs/bridge/update.md).
  const restart: Entry = {
    label: 'Restart to update',
    run: () => call('update.restart').catch((e: unknown) => console.warn('[veyra]', e)),
  };
  const zoom = [
    { label: 'Zoom out', text: '−', keys: keys('-'), args: { delta: -1 } as const },
    { label: 'Reset zoom', text: 'Reset', keys: keys('0'), args: { reset: true } as const },
    { label: 'Zoom in', text: '+', keys: keys('='), args: { delta: 1 } as const },
  ];

  const items = () => [...(menu?.querySelectorAll<HTMLElement>('[role="menuitem"]') ?? [])];

  onMount(() => {
    const all = items();
    (focus === 'last' ? all[all.length - 1] : all[0])?.focus();
    return dismissible(() => onClose(false)); // Presses in the page, frame, other windows (lib/dismiss.ts).
  });

  function choose(entry: Entry) {
    void entry.run();
    onClose(false);
  }

  function onKeydown(e: KeyboardEvent) {
    const all = items();
    const i = all.indexOf(document.activeElement as HTMLElement);
    let next = -1;
    switch (e.key) {
      case 'ArrowDown':
      case 'ArrowRight':
        next = (i + 1) % all.length;
        break;
      case 'ArrowUp':
      case 'ArrowLeft':
        next = (i - 1 + all.length) % all.length;
        break;
      case 'Home':
        next = 0;
        break;
      case 'End':
        next = all.length - 1;
        break;
      case 'Escape':
        e.preventDefault();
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
    const target = e.target as Node;
    if (!menu?.contains(target) && !button?.contains(target)) onClose(false);
  }
</script>

<svelte:window onpointerdown={onPointerDown} onblur={() => onClose(false)} />

{#snippet group(entries: Entry[])}
  {#each entries as entry (entry.label)}
    <button type="button" role="menuitem" tabindex="-1" aria-keyshortcuts={entry.keys?.aria} onclick={() => choose(entry)}>
      <span>{entry.label}</span>
      {#if entry.keys}<kbd aria-hidden="true">{entry.keys.text}</kbd>{/if}
    </button>
  {/each}
{/snippet}

<div bind:this={menu} id="main-menu" class="menu" role="menu" aria-label="Main menu" tabindex="-1" onkeydown={onKeydown}>
  {#if update.ready}
    <button type="button" role="menuitem" tabindex="-1" class="update" class:critical={update.critical} onclick={() => choose(restart)}>
      <span>{update.critical ? 'Restart to install security update' : restart.label}</span>
    </button>
    <hr />
  {/if}
  {@render group(windows)}
  <hr />
  {@render group(pages)}
  <hr />
  <!-- Zoom keeps the menu open, like Chrome's, so several steps can be taken. -->
  <div class="zoom" role="group" aria-label="Zoom">
    <span aria-hidden="true">Zoom</span>
    {#each zoom as z (z.label)}
      <button
        type="button"
        role="menuitem"
        tabindex="-1"
        aria-label={z.label}
        aria-keyshortcuts={z.keys.aria}
        title="{z.label} ({z.keys.text})"
        onclick={() => send('tabs.zoom', z.args)}>{z.text}</button
      >
    {/each}
  </div>
  {@render group(tools)}
  <hr />
  {@render group(app)}
</div>

<style>
  /* Anchored on the navigation row (MainMenu's wrapper is not positioned) and as wide as the sidebar allows, so it
     never runs past the sidebar's left edge (200 px minimum width, VT-002). A narrow menu drops the shortcut hints
     (still announced through aria-keyshortcuts) instead of truncating the item names. */
  .menu {
    position: absolute;
    z-index: 10;
    top: calc(100% + var(--space-1));
    right: var(--space-2);
    left: var(--space-2);
    max-width: 252px;
    max-height: calc(100vh - 48px);
    overflow-y: auto;
    margin-left: auto;
    padding: var(--space-1);
    border: var(--border-w) solid var(--border-strong);
    border-radius: var(--radius-lg);
    background: var(--surface);
    box-shadow: var(--shadow-popover);
    container: main-menu / inline-size;
  }
  .menu:focus-visible {
    outline: none; /* Its items show the ring. */
  }
  button {
    display: flex;
    align-items: center;
    gap: var(--space-3);
    width: 100%;
    min-height: var(--row-h);
    padding: 0 var(--space-3);
    border-radius: var(--radius-md);
    color: var(--text-primary);
    text-align: left;
  }
  button:hover,
  button:focus-visible {
    background: var(--surface-hover);
  }
  button:focus-visible {
    outline-offset: -2px;
  }
  span {
    flex: 1;
    min-width: 0;
    overflow: hidden;
    text-overflow: ellipsis;
    white-space: nowrap;
  }
  .update {
    color: var(--accent);
    font-weight: var(--weight-medium);
  }
  .update.critical {
    color: var(--warning);
    font-weight: var(--weight-semibold);
  }
  kbd {
    flex: none;
    color: var(--text-secondary);
    font: inherit;
    font-size: var(--text-xs);
    font-variant-numeric: tabular-nums;
  }
  hr {
    margin: var(--space-1) var(--space-2);
    border: 0;
    border-top: var(--border-w) solid var(--border);
  }
  .zoom {
    display: flex;
    align-items: center;
    gap: var(--space-1);
    padding-left: var(--space-3);
  }
  .zoom > span {
    flex: 1 0 auto; /* "Zoom" never truncates; the buttons get smaller instead. */
  }
  .zoom button {
    flex: none;
    justify-content: center;
    width: auto;
    min-width: 36px;
    padding: 0 var(--space-2);
    border: var(--border-w) solid var(--border);
  }
  @container main-menu (max-width: 230px) {
    kbd {
      display: none;
    }
    .zoom button {
      min-width: 28px;
      padding: 0 6px;
    }
  }
  @media (forced-colors: active) {
    button:focus-visible,
    button:hover {
      outline: 2px solid Highlight;
    }
  }
</style>
