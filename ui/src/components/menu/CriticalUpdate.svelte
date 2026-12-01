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
  <span>Restart to install security update</span>
</button>

<style>
  /* A quiet banner in the warning tone, marked by a dot as well as by color (the main menu's update item matches). */
  .prompt {
    display: flex;
    align-items: center;
    gap: var(--space-2);
    width: calc(100% - 2 * var(--space-2));
    height: 30px;
    margin: 0 var(--space-2) var(--space-1);
    padding: 0 10px;
    overflow: hidden;
    border-radius: var(--radius-md);
    background: color-mix(in oklab, var(--warning) 14%, transparent);
    color: var(--warning);
    font-size: var(--text-sm);
    font-weight: var(--weight-semibold);
    text-align: left;
    white-space: nowrap;
    transition:
      background-color var(--motion-micro) var(--ease-standard),
      scale var(--motion-standard) var(--ease-spring);
  }
  .prompt span {
    min-width: 0;
    overflow: hidden;
    text-overflow: ellipsis;
  }
  .prompt::before {
    content: '';
    flex: none;
    width: 7px;
    height: 7px;
    border-radius: 50%;
    background: currentColor;
  }
  .prompt:hover {
    background: color-mix(in oklab, var(--warning) 22%, transparent);
    transition-duration: var(--motion-instant), var(--motion-standard);
  }
  .prompt:active {
    scale: 0.985;
  }
  @media (forced-colors: active) {
    .prompt {
      border: 1px solid ButtonText;
    }
    .prompt span {
    min-width: 0;
    overflow: hidden;
    text-overflow: ellipsis;
  }
  .prompt::before {
      background: ButtonText;
    }
  }
</style>