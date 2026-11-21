<script lang="ts">
  // The main menu itself (UI-050), loaded on first open (lazy chunk). WAI-ARIA menu pattern: Up/Down (and
  // Left/Right in the zoom row) move between items, Home/End jump, Enter/Space activate, Esc closes and returns
  // focus to the menu button, Tab or a click elsewhere closes. Every action goes through a core bridge command
  // (ui/BRIDGE.md), the same code as the keyboard shortcut shown next to it.
  import { onMount } from 'svelte';
  import { send } from '../../lib/store.svelte';

  let {
    button,
    focus,
    onClose,
  }: { button?: HTMLElement; focus: 'first' | 'last'; onClose: (returnFocus: boolean) => void } = $props();

  let menu: HTMLDivElement | undefined = $state();

  const mac = /mac/i.test(navigator.platform);
  /** Shortcut hint in the platform's style: "Ctrl+Shift+N" or "⇧⌘N". */
  const hint = (key: string, shift = false) => (mac ? `${shift ? '⇧' : ''}⌘${key}` : `Ctrl+${shift ? 'Shift+' : ''}${key}`);

  const items = () => [...(menu?.querySelectorAll<HTMLElement>('[role="menuitem"]') ?? [])];

  onMount(() => {
    const all = items();
    (focus === 'last' ? all[all.length - 1] : all[0])?.focus();
  });

  function run(action: () => unknown, keepOpen = false) {
    void action();
    if (!keepOpen) onClose(false);
  }
  const openPage = (url: string) => run(() => send('tabs.new', { url }));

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

<div bind:this={menu} id="main-menu" class="menu" role="menu" aria-label="Main menu" tabindex="-1" onkeydown={onKeydown}>
  <button type="button" role="menuitem" tabindex="-1" onclick={() => run(() => send('tabs.new', {}))}>
    <span>New tab</span><kbd>{hint('T')}</kbd>
  </button>
  <button type="button" role="menuitem" tabindex="-1" onclick={() => run(() => send('window.new', {}))}>
    <span>New window</span><kbd>{hint('N')}</kbd>
  </button>
  <button type="button" role="menuitem" tabindex="-1" onclick={() => run(() => send('window.newPrivate', {}))}>
    <span>New private window</span><kbd>{hint('N', true)}</kbd>
  </button>
  <hr />
  <button type="button" role="menuitem" tabindex="-1" onclick={() => openPage('veyra://history/')}>
    <span>History</span><kbd>{mac ? '⌘Y' : hint('H')}</kbd>
  </button>
  <button type="button" role="menuitem" tabindex="-1" onclick={() => openPage('veyra://downloads/')}>
    <span>Downloads</span><kbd>{hint('J', mac)}</kbd>
  </button>
  <button type="button" role="menuitem" tabindex="-1" onclick={() => openPage('veyra://bookmarks/')}>
    <span>Bookmarks</span><kbd>{mac ? '⌥⌘B' : hint('O', true)}</kbd>
  </button>
  <hr />
  <div class="zoom" role="group" aria-label="Zoom">
    <span class="zoom-label" aria-hidden="true">Zoom</span>
    <button
      type="button"
      role="menuitem"
      tabindex="-1"
      aria-label="Zoom out"
      title="Zoom out ({hint('-')})"
      onclick={() => run(() => send('tabs.zoom', { delta: -1 }), true)}>−</button
    >
    <button
      type="button"
      role="menuitem"
      tabindex="-1"
      aria-label="Reset zoom"
      title="Reset zoom ({hint('0')})"
      onclick={() => run(() => send('tabs.zoom', { reset: true }), true)}>Reset</button
    >
    <button
      type="button"
      role="menuitem"
      tabindex="-1"
      aria-label="Zoom in"
      title="Zoom in ({hint('=')})"
      onclick={() => run(() => send('tabs.zoom', { delta: 1 }), true)}>+</button
    >
  </div>
  <button type="button" role="menuitem" tabindex="-1" onclick={() => run(() => send('tabs.print', {}))}>
    <span>Print…</span><kbd>{hint('P')}</kbd>
  </button>
  <button type="button" role="menuitem" tabindex="-1" onclick={() => run(() => send('tabs.find', {}))}>
    <span>Find…</span><kbd>{hint('F')}</kbd>
  </button>
  <hr />
  <button type="button" role="menuitem" tabindex="-1" onclick={() => openPage('veyra://settings/')}>
    <span>Settings</span>{#if mac}<kbd>⌘,</kbd>{/if}
  </button>
  <button type="button" role="menuitem" tabindex="-1" onclick={() => openPage('veyra://settings/#about')}>
    <span>About Veyra</span>
  </button>
  <button type="button" role="menuitem" tabindex="-1" onclick={() => run(() => send('app.quit', {}))}>
    <span>{mac ? 'Quit Veyra' : 'Exit'}</span>{#if mac}<kbd>⌘Q</kbd>{/if}
  </button>
</div>

<style>
  .menu {
    position: absolute;
    top: calc(100% + var(--space-1));
    right: 0;
    width: 236px;
    max-height: calc(100vh - 48px);
    overflow-y: auto;
    padding: var(--space-1);
    border: var(--border-w) solid var(--border-strong);
    border-radius: var(--radius-lg);
    background: var(--surface);
    box-shadow: 0 8px 24px rgb(19 18 26 / 0.18);
  }
  button {
    display: flex;
    align-items: center;
    width: 100%;
    height: var(--row-h);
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
  }
  kbd {
    color: var(--text-secondary);
    font: inherit;
    font-size: var(--text-xs);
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
  .zoom-label {
    color: var(--text-primary);
  }
  .zoom button {
    flex: none;
    justify-content: center;
    width: auto;
    min-width: 36px;
    padding: 0 var(--space-2);
    border: var(--border-w) solid var(--border);
  }
  @media (forced-colors: active) {
    button:focus-visible,
    button:hover {
      outline: 2px solid Highlight;
    }
  }
</style>
