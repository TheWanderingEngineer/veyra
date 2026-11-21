<script lang="ts">
  // Extension action buttons (EXT-003), above the footer. Popups are positioned by the native side.
  import Favicon from './Favicon.svelte';
  import Icon from './Icon.svelte';
  import { send, ui } from '../lib/store.svelte';

  const items = $derived(ui.extensions.filter((x) => x.enabled));
</script>

<div class="extensions" role="toolbar" aria-label="Extensions">
  {#each items as x (x.id)}
    <button
      class="icon-button"
      type="button"
      aria-disabled={x.hasPopup ? undefined : 'true'}
      aria-label={x.hasPopup ? `${x.name} extension` : `${x.name} extension (no popup)`}
      title={x.hasPopup ? x.name : `${x.name} (no popup)`}
      onclick={() => x.hasPopup && send('extensions.open', { id: x.id })}
    >
      <!-- Favicon gives the same data: image / letter placeholder treatment as the tab rows. -->
      <Favicon tab={{ id: 0, title: x.name, url: '', loading: false, favicon: x.icon }} />
    </button>
  {/each}
  <button class="icon-button" type="button" aria-label="Manage extensions" title="Extensions" onclick={() => send('extensions.manage', {})}>
    <Icon name="puzzle" />
  </button>
</div>

<style>
  .extensions {
    display: flex;
    flex-wrap: wrap;
    gap: var(--space-1);
    padding: var(--space-1) var(--space-2);
    border-top: var(--border-w) solid var(--border);
  }
  /* De-emphasized: extension without a popup. Shape and tooltip carry the state too (A11Y-005). */
  [aria-disabled='true'] :global(.favicon) {
    opacity: 0.45;
    filter: grayscale(1);
  }
</style>
