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
  /** A Ctrl/Cmd shortcut in the platform's style (the default, until the registry's answer is in). */
  const keys = (key: string, shift = false, alt = false): Keys => ({
    text: mac ? `${alt ? '⌥' : ''}${shift ? '⇧' : ''}⌘${key}` : `Ctrl+${alt ? 'Alt+' : ''}${shift ? 'Shift+' : ''}${key}`,
    aria: `${mac ? 'Meta' : 'Control'}+${shift ? 'Shift+' : ''}${alt ? 'Alt+' : ''}${key}`,
  });

  // KEY-002: the hints follow the user's own shortcuts (commands.list, asked on every open; docs/bridge/commands.md).
  let live = $state.raw<Map<string, Keys | null> | null>(null);
  void call('commands.list')
    .then((r) => {
      const m = new Map<string, Keys | null>();
      const list = (r as { commands?: unknown }).commands;
      for (const c of Array.isArray(list) ? list.slice(0, 1000) : []) {
        const k = (c as { keys?: unknown }).keys;
        const first = (Array.isArray(k) ? k[0] : null) as { text?: unknown; aria?: unknown } | null;
        const id = (c as { id?: unknown }).id;
        if (typeof id !== 'string') continue;
        m.set(id, first && typeof first.text === 'string' ? { text: first.text.slice(0, 40), aria: String(first.aria ?? '').slice(0, 60) } : null);
      }
      live = m;
    })
    .catch(() => {});
  const hint = (entry: { cmd?: string; keys?: Keys }): Keys | undefined =>
    entry.cmd && live?.has(entry.cmd) ? (live.get(entry.cmd) ?? undefined) : entry.keys;

  interface Entry {
    label: string;
    keys?: Keys;
    /** The registry command whose shortcut the hint shows. */
    cmd?: string;
    run: () => unknown;
  }
  const page = (url: string) => () => send('tabs.new', { url });

  const windows: Entry[] = [
    { label: 'New tab', cmd: 'tab.new', keys: keys('T'), run: () => send('tabs.new', {}) },
    // TAB-017: a tab that closes by itself after a while unused.
    { label: 'New ghost tab', cmd: 'tab.newGhost', keys: keys('N', false, true), run: () => send('tabs.newGhost', {}) },
    { label: 'New window', cmd: 'window.new', keys: keys('N'), run: () => send('window.new', {}) },
    { label: 'New private window', cmd: 'window.newPrivate', keys: keys('N', true), run: () => send('window.newPrivate', {}) },
  ];
  const pages: Entry[] = [
    { label: 'History', cmd: 'history.open', keys: mac ? keys('Y') : keys('H'), run: page('veyra://history/') },
    { label: 'Downloads', cmd: 'downloads.open', keys: keys('J', mac), run: page('veyra://downloads/') },
    // The favorites manager (veyra://bookmarks/; favorites are the bookmarks, BMK-003).
    { label: 'Favorites', cmd: 'bookmarks.manager', keys: mac ? keys('B', false, true) : keys('O', true), run: page('veyra://bookmarks/') },
    // EXT-003: the extensions page (the sidebar shows the extension row only while an extension is enabled;
    // docs/design/REDESIGN.md, "Placement"). Extensions are off in private windows (INC-004).
    ...(ui.private ? [] : [{ label: 'Extensions', run: () => send('extensions.manage', {}) }]),
    // SYNC-011: the sheet over the sidebar (components/synctabs/host.svelte.ts listens). Not in private windows.
    ...(ui.private ? [] : [{ label: 'Tabs from other devices', run: () => document.dispatchEvent(new Event('veyra:synced-tabs')) }]),
    // RL-001: the reading list sheet (components/readinglist/host.ts listens). Not in private windows.
    ...(ui.private ? [] : [{ label: 'Reading list', cmd: 'readinglist.show', keys: keys('L', true), run: () => document.dispatchEvent(new Event('veyra:reading-list')) }]),
  ];
  const tools: Entry[] = [
    { label: 'Command palette…', cmd: 'palette.open', keys: keys('P', true), run: () => send('palette.open', {}) },
    // VT-002: the same command as the shortcut (and the rail's expand button).
    {
      label: ui.layout.collapsed ? 'Expand tab panel' : 'Collapse tab panel',
      cmd: 'tabPanel.toggle',
      keys: keys(',', true),
      run: () => send('commands.run', { id: 'tabPanel.toggle' }),
    },
    // WIN-007: only the page; the panel opens from the window's left edge (Esc or the shortcut again leaves).
    { label: ui.layout.zen ? 'Leave focus mode' : 'Focus mode', cmd: 'window.focusMode', keys: keys('F', true), run: () => send('commands.run', { id: 'window.focusMode' }) },
    { label: 'Print…', cmd: 'page.print', keys: keys('P'), run: () => send('tabs.print', {}) },
    { label: 'Find…', cmd: 'page.find', keys: keys('F'), run: () => send('tabs.find', {}) },
  ];
  const app: Entry[] = [
    { label: 'Manage profiles', run: page('veyra://settings/#profiles') },
    { label: 'Settings', cmd: 'settings.open', keys: mac ? keys(',') : undefined, run: page('veyra://settings/') },
    { label: 'About Veyra', run: page('veyra://settings/#about') },
    { label: mac ? 'Quit Veyra' : 'Exit', keys: mac ? keys('Q') : undefined, run: () => send('app.quit', {}) },
  ];
  // Shown first while a staged update waits for a restart (UPD-001, UPD-006; docs/bridge/update.md).
  const restart: Entry = {
    label: 'Restart to update',
    run: () => call('update.restart').catch((e: unknown) => console.warn('[veyra]', e)),
  };
  const zoom = [
    { label: 'Zoom out', text: '−', cmd: 'page.zoomOut', keys: keys('-'), args: { delta: -1 } as const },
    { label: 'Reset zoom', text: 'Reset', cmd: 'page.zoomReset', keys: keys('0'), args: { reset: true } as const },
    { label: 'Zoom in', text: '+', cmd: 'page.zoomIn', keys: keys('='), args: { delta: 1 } as const },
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
    {@const k = hint(entry)}
    <button type="button" role="menuitem" tabindex="-1" aria-keyshortcuts={k?.aria || undefined} onclick={() => choose(entry)}>
      <span>{entry.label}</span>
      {#if k}<kbd aria-hidden="true">{k.text}</kbd>{/if}
    </button>
  {/each}
{/snippet}

<div bind:this={menu} id="main-menu" class="menu" role="menu" aria-label="Main menu" tabindex="-1" onkeydown={onKeydown}>
  {#if update.ready}
    <button type="button" role="menuitem" tabindex="-1" class="update" class:critical={update.critical} onclick={() => choose(restart)}>
      <i class="mark" aria-hidden="true"></i>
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
    <span class="seg">
      {#each zoom as z (z.label)}
        {@const k = hint(z)}
        <button
          type="button"
          role="menuitem"
          tabindex="-1"
          aria-label={z.label}
          aria-keyshortcuts={k?.aria || undefined}
          title={k ? `${z.label} (${k.text})` : z.label}
          onclick={() => send('tabs.zoom', z.args)}>{z.text}</button
        >
      {/each}
    </span>
  </div>
  <hr />
  {@render group(tools)}
  <hr />
  {@render group(app)}
</div>

<style>
  /* A raised sheet (docs/design/REDESIGN.md, "Menus"): 10 px corners, 4 px padding, 30 px items with 7 px corners,
     shortcut hints in quiet tertiary ink with tabular figures, hairline separators with 4 px of air. Anchored on the
     navigation row (MainMenu's wrapper is not positioned) and as wide as the sidebar allows, so it never runs past
     the sidebar's left edge (200 px minimum width, VT-002); it grows from the menu button (app.css arrival). A narrow
     menu drops the shortcut hints (still announced through aria-keyshortcuts) instead of truncating the names. */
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
    border: var(--border-w) solid var(--border);
    border-radius: var(--radius-lg);
    background: var(--surface-raised);
    box-shadow: var(--rim), var(--shadow-popover);
    transform-origin: calc(100% - 14px) 0;
    scrollbar-width: thin;
    scrollbar-color: var(--border-strong) transparent;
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
    height: 30px;
    padding: 0 10px;
    border-radius: var(--radius-md);
    color: var(--text-primary);
    text-align: left;
    /* The wash appears at once and fades out; a press squeezes the item a little. */
    transition:
      background-color var(--motion-micro) var(--ease-standard),
      scale var(--motion-standard) var(--ease-spring);
  }
  button:hover,
  button:focus-visible {
    background: var(--surface-hover);
    transition-duration: var(--motion-instant), var(--motion-standard);
  }
  button:active {
    background: var(--surface-pressed);
    scale: 0.985;
  }
  button:focus-visible {
    outline: none;
    box-shadow: inset 0 0 0 var(--focus-w) var(--focus-ring);
  }
  button > span {
    flex: 1;
    min-width: 0;
    overflow: hidden;
    text-overflow: ellipsis;
    white-space: nowrap;
  }
  kbd {
    flex: none;
    color: var(--text-tertiary);
    font: inherit;
    font-size: var(--text-xs);
    font-variant-numeric: tabular-nums;
    letter-spacing: 0.01em;
  }
  button:is(:hover, :focus-visible) kbd {
    color: var(--text-secondary);
  }
  /* "Restart to update": the one accent item, marked by a dot as well as by color. */
  .update {
    gap: var(--space-2);
    padding-left: var(--space-2);
    background: var(--accent-soft);
    color: var(--accent);
    font-weight: var(--weight-medium);
  }
  .update:is(:hover, :focus-visible) {
    background: color-mix(in oklab, var(--accent) 18%, transparent);
  }
  .mark {
    flex: none;
    width: 6px;
    height: 6px;
    margin: 0 3px;
    border-radius: 50%;
    background: currentColor;
  }
  .update.critical {
    background: color-mix(in oklab, var(--warning) 14%, transparent);
    color: var(--warning);
    font-weight: var(--weight-semibold);
  }
  .update.critical .mark {
    width: 8px;
    height: 8px;
    margin: 0 2px;
  }
  hr {
    height: 1px;
    margin: var(--space-1) 10px;
    border: 0;
    background: var(--border);
  }
  /* Zoom: the label and a segmented cluster of three keys. */
  .zoom {
    display: flex;
    align-items: center;
    gap: var(--space-2);
    height: 32px;
    padding: 0 2px 0 10px;
  }
  .zoom > span[aria-hidden] {
    flex: 1 0 auto; /* "Zoom" never truncates; the keys get smaller instead. */
  }
  .seg {
    display: flex;
    flex: none;
    gap: 1px;
    padding: 2px;
    border-radius: var(--radius-md);
    background: light-dark(rgb(19 18 26 / 0.05), rgb(247 247 250 / 0.06));
    box-shadow: inset 0 0 0 var(--border-w) var(--border);
  }
  .seg button {
    justify-content: center;
    width: auto;
    min-width: 34px;
    height: 24px;
    padding: 0 var(--space-2);
    border-radius: var(--radius-sm);
    color: var(--text-secondary);
    font-size: var(--text-sm);
    font-variant-numeric: tabular-nums;
  }
  .seg button:is(:hover, :focus-visible) {
    background: light-dark(var(--surface-raised), rgb(247 247 250 / 0.12));
    box-shadow:
      0 0 0 0.5px var(--border-strong),
      0 1px 2px light-dark(rgb(19 18 26 / 0.1), rgb(0 0 0 / 0.3));
    color: var(--text-primary);
  }
  .seg button:focus-visible {
    box-shadow: inset 0 0 0 var(--focus-w) var(--focus-ring);
  }
  .seg button:active {
    background: light-dark(var(--surface-raised), rgb(247 247 250 / 0.12));
    scale: 0.94;
  }
  @container main-menu (max-width: 230px) {
    kbd {
      display: none;
    }
    .seg button {
      min-width: 28px;
      padding: 0 6px;
    }
  }
  @media (forced-colors: active) {
    button:focus-visible,
    button:hover {
      outline: 2px solid Highlight;
    }
    .mark {
      background: CanvasText;
    }
  }
  /* The button that opened this, while it is open (in this lazy chunk, so it costs the startup CSS nothing). */
  :global(.main-menu > .icon-button[aria-expanded='true']) {
    background: var(--surface-pressed);
    color: var(--text-primary);
  }
</style>

