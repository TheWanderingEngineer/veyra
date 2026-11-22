<script lang="ts">
  // Update status for the sidebar (UPD-001, UPD-006, UPD-008; docs/bridge/update.md): reads update.status once
  // and follows update.changed into lib/update.svelte.ts, which drives the main menu's dot and "Restart to
  // update" item. A critical (security) update also gets this one-line prompt under the navigation row, more
  // prominent than the dot shown for a normal update (UPD-001).
  import { call, onFeatureEvent, ui } from '../../lib/store.svelte';
  import { applyUpdateStatus, update } from '../../lib/update.svelte';

  $effect(() => onFeatureEvent('update.changed', applyUpdateStatus));
  // Asked once the bridge is up (first snapshot). Builds without the update feature answer 404: nothing to show.
  $effect(() => {
    if (ui.connected) call('update.status').then(applyUpdateStatus, () => {});
  });
</script>

<div role="status">
  {#if update.critical}
    <button
      class="prompt"
      type="button"
      title="A security update is ready. Veyra closes every window and starts the new version."
      onclick={() => call('update.restart').catch((e: unknown) => console.warn('[veyra]', e))}
    >
      Restart to install security update
    </button>
  {/if}
</div>

<style>
  .prompt {
    display: block;
    width: calc(100% - 2 * var(--space-2));
    height: 28px;
    margin: 0 var(--space-2) var(--space-1);
    padding: 0 var(--space-2);
    overflow: hidden;
    border-radius: var(--radius-md);
    background: color-mix(in oklab, var(--warning) 16%, transparent);
    color: var(--warning);
    font-size: var(--text-sm);
    font-weight: var(--weight-semibold);
    text-align: left;
    text-overflow: ellipsis;
    white-space: nowrap;
  }
  .prompt:hover {
    background: color-mix(in oklab, var(--warning) 24%, transparent);
  }
  @media (forced-colors: active) {
    .prompt {
      border: 1px solid ButtonText;
    }
  }
</style>
