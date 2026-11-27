<script lang="ts">
  // "Delete forever?" and "Empty the Trash?" (VAULT_SPEC §12.1 dialogs): counts in the text, Cancel focused first.
  import Modal from './Modal.svelte';

  let { title, text, action, danger = false, run, onclose }: { title: string; text: string; action: string; danger?: boolean; run: () => unknown; onclose: () => void } =
    $props();
  let busy = $state(false);

  async function go(): Promise<void> {
    busy = true;
    try {
      await run();
    } finally {
      onclose();
    }
  }
</script>

<Modal {title} {onclose} onsubmit={go}>
  <p>{text}</p>
  {#snippet actions()}
    <!-- svelte-ignore a11y_autofocus -->
    <button class="button" type="button" autofocus onclick={onclose}>Cancel</button>
    <button class="button" class:danger class:primary={!danger} type="submit" disabled={busy}>{action}</button>
  {/snippet}
</Modal>
