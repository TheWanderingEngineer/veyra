<script lang="ts">
  // "Restart to install security update" under the navigation row (UPD-001, UPD-008): a lazy chunk mounted by
  // UpdatePrompt.svelte while a critical update is staged. docs/bridge/update.md.
  import { call } from '../../lib/store.svelte';
</script>

<button
  class="prompt"
  type="button"
  title="A security update is ready. Veyra closes every window and starts the new version."
  onclick={() => call('update.restart').catch((e: unknown) => console.warn('[veyra]', e))}
>
  Restart to install security update
</button>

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
