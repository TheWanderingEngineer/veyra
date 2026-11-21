<script lang="ts">
  // Main menu button (UI-050) at the right end of the navigation row. Only the button is in the sidebar's
  // startup bundle; the menu itself (MenuPanel.svelte) is a lazy chunk loaded on first open.
  import { tick } from 'svelte';

  let open = $state(false);
  let Panel = $state.raw<typeof import('./MenuPanel.svelte').default | null>(null);
  let button: HTMLButtonElement | undefined = $state();
  // Keyboard opening focuses the first item (or the last, with ArrowUp); a mouse click focuses the menu.
  let focusFirst = $state<'first' | 'last'>('first');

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
    aria-label="Main menu"
    title="Main menu"
    aria-haspopup="menu"
    aria-expanded={open}
    aria-controls={open ? 'main-menu' : undefined}
    onclick={() => (open ? close(false) : show('first'))}
    onkeydown={onKeydown}
  >
    <svg class="icon" width="16" height="16" viewBox="0 0 24 24" aria-hidden="true">
      <path d="M5.5 12h.01M12 12h.01M18.5 12h.01" stroke-width="3" />
    </svg>
  </button>
  {#if open && Panel}
    <Panel {button} focus={focusFirst} onClose={close} />
  {/if}
</div>

<style>
  .main-menu {
    position: relative;
  }
</style>
