<script lang="ts">
  // Extension action buttons (EXT-003), under the address field. The native side places the popup next to the clicked button.
  import Favicon from './Favicon.svelte';
  import Icon from './Icon.svelte';
  import { onFeatureEvent, send, ui } from '../lib/store.svelte';

  const items = $derived(ui.extensions.filter((x) => x.enabled));

  // The popup floats next to the button that opened it (EXT-009).
  const anchor = (el: HTMLElement) => {
    const r = el.getBoundingClientRect();
    return { x: r.left, y: r.top, width: r.width, height: r.height };
  };

  // Shown pressed while its popup is open ("extensions.popup" event from the native side).
  let openId = $state<string | null>(null);
  $effect(() =>
    onFeatureEvent('extensions.popup', (d) => {
      if (typeof d.id !== 'string') return;
      if (d.open === true) openId = d.id;
      else if (openId === d.id) openId = null;
    }),
  );
</script>

<div class="extensions" role="toolbar" aria-label="Extensions">
  {#each items as x (x.id)}
    <button
      class="icon-button"
      style:background={openId === x.id ? 'var(--surface-pressed)' : undefined}
      style:color={openId === x.id ? 'var(--text-primary)' : undefined}
      type="button"
      aria-haspopup={x.hasPopup ? 'dialog' : undefined}
      aria-expanded={x.hasPopup ? openId === x.id : undefined}
      aria-disabled={x.hasPopup ? undefined : 'true'}
      aria-label={x.hasPopup ? `${x.name} extension` : `${x.name} extension (no popup)`}
      title={x.hasPopup ? x.name : `${x.name} (no popup)`}
      onclick={(e) => x.hasPopup && send('extensions.open', { id: x.id, anchor: anchor(e.currentTarget) })}
    >
      <!-- Favicon gives the same data: image / letter placeholder treatment as the tab rows. -->
      <Favicon tab={{ id: 0, title: x.name, url: '', loading: false, favicon: x.icon }} />
    </button>
  {/each}
  <!-- UI-009: with no extension the row would be one unexplained icon, so it says what it opens. -->
  <button
    class="icon-button"
    class:labelled={!items.length}
    type="button"
    aria-label="Manage extensions"
    title="Extensions"
    onclick={() => send('extensions.manage', {})}
  >
    <Icon name="puzzle" />{#if !items.length}<span>Extensions</span>{/if}
  </button>
</div>

<style>
  .extensions {
    display: flex;
    flex-wrap: wrap;
    gap: var(--space-1);
    padding: 0 var(--space-2) var(--space-1);
  }
  .labelled {
    display: inline-flex;
    gap: var(--space-2);
    width: auto;
    padding: 0 var(--space-2);
    font-size: var(--text-sm);
  }
  /* De-emphasized: extension without a popup. Shape and tooltip carry the state too (A11Y-005). */
  [aria-disabled='true'] :global(.favicon) {
    opacity: 0.45;
    filter: grayscale(1);
  }
</style>
