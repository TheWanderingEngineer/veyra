<script lang="ts">
  // The window's profile (PRF-002, PRF-003): its avatar in the sidebar footer. Click (or Down/Up) opens the
  // profile switcher. Only the button is in the startup bundle; the menu (ProfilesMenu.svelte) is a lazy chunk.
  import { tick } from 'svelte';
  import Avatar from './Avatar.svelte';
  import { ui } from '../../lib/store.svelte';

  let open = $state(false);
  let Menu = $state.raw<typeof import('./ProfilesMenu.svelte').default | null>(null);
  let button: HTMLButtonElement | undefined = $state();
  let focus = $state<'first' | 'last'>('first');

  async function show(which: 'first' | 'last') {
    focus = which;
    Menu ??= (await import('./ProfilesMenu.svelte')).default;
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

  const label = $derived(ui.profile ? `Profile: ${ui.profile.name}` : '');
</script>

{#if ui.profile}
  <button
    bind:this={button}
    class="icon-button profile"
    type="button"
    aria-label="{label}. Switch profile"
    title={label}
    aria-haspopup="menu"
    aria-expanded={open}
    aria-controls={open ? 'profiles-menu' : undefined}
    onclick={() => (open ? close(false) : show('first'))}
    onkeydown={onKeydown}
  >
    <!-- Private windows show the profile as before pictures existed: its letters or emoji (INC-003). -->
    <Avatar name={ui.profile.name} color={ui.profile.color} avatar={ui.profile.avatar} picture={ui.private ? '' : ui.profile.picture} />
  </button>
  {#if open && Menu}
    <Menu {button} {focus} onClose={close} />
  {/if}
{/if}

<style>
  .profile {
    --avatar-size: 20px;
  }
</style>
