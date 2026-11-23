<script lang="ts">
  // Main menu button (UI-050) at the right end of the navigation row. Only the button is in the sidebar's
  // startup bundle; the menu itself (MenuPanel.svelte) is a lazy chunk loaded on first open. A dot on the button
  // marks a staged update (UPD-001, UPD-006), more prominent for a security update.
  import { tick } from 'svelte';
  import { update } from '../../lib/update.svelte';

  let open = $state(false);
  let Panel = $state.raw<typeof import('./MenuPanel.svelte').default | null>(null);
  let button: HTMLButtonElement | undefined = $state();
  // Keyboard opening focuses the first item (or the last, with ArrowUp); a mouse click focuses the menu.
  let focusFirst = $state<'first' | 'last'>('first');
  const label = $derived(update.ready ? `Main menu - ${update.critical ? 'security update' : 'update'} ready` : 'Main menu');

  async function show(which: 'first' | 'last') {
    focusFirst = which;
    Panel ??= (await import('./MenuPanel.svelte')).default;
    open = true;
  }

  async function close(returnFocus: boolean) {
    open = false;
    if (returnFocus) {
      await tick();
      button?.focus();
    }
  }

  function onKeydown(e: KeyboardEvent) {
    if (e.key === 'ArrowDown' || e.key === 'ArrowUp') {
      e.preventDefault();
      void show(e.key === 'ArrowUp' ? 'last' : 'first');
    }
  }
</script>

<div class="main-menu">
  <button
    bind:this={button}
    class="icon-button"
    type="button"
    aria-label={label}
    title={label}
    aria-haspopup="menu"
    aria-expanded={open}
    aria-controls={open ? 'main-menu' : undefined}
    onclick={() => (open ? close(false) : show('first'))}
    onkeydown={onKeydown}
  >
    <svg class="icon" width="16" height="16" viewBox="0 0 24 24" aria-hidden="true">
      <path d="M5.5 12h.01M12 12h.01M18.5 12h.01" stroke-width="3" />
    </svg>
    {#if update.ready}<span class="dot" class:critical={update.critical}></span>{/if}
  </button>
  {#if open && Panel}
    <Panel {button} focus={focusFirst} onClose={close} />
  {/if}
</div>

<style>
  /* The wrapper is not positioned: the menu spans the navigation row (NavBar's .nav), so it stays inside a narrow
     sidebar. */
  .icon-button {
    position: relative;
  }
  .dot {
    position: absolute;
    top: 4px;
    right: 4px;
    width: 6px;
    height: 6px;
    border-radius: 50%;
    background: var(--accent);
  }
  .dot.critical {
    top: 2px;
    right: 2px;
    width: 9px;
    height: 9px;
    background: var(--warning);
    box-shadow: 0 0 0 2px var(--bg);
  }
  @media (forced-colors: active) {
    .dot {
      background: Highlight;
      forced-color-adjust: none;
    }
  }
</style>
