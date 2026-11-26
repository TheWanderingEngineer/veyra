<script lang="ts">
  // Confirmation before exporting the passwords to a CSV file (passwords.export runs after it closes: the OS asks the
  // user to confirm it is them, then for the file). Loaded on first use with ./dialog.css.
  import { onMount } from 'svelte';
  import './dialog.css';

  let { count, onclose }: { count: number; onclose: (confirmed: boolean) => void } = $props();
  let dialog: HTMLDialogElement;

  onMount(() => {
    dialog.returnValue = '';
    dialog.showModal();
  });
</script>

<dialog class="st-dialog" bind:this={dialog} aria-labelledby="pw-export-title" aria-describedby="pw-export-text" onclose={() => onclose(dialog.returnValue === 'ok')}>
  <form method="dialog">
    <!-- svelte-ignore a11y_autofocus -->
    <h2 id="pw-export-title" tabindex="-1" autofocus>Export {count === 1 ? 'your saved password' : `${count} saved passwords`}?</h2>
    <div id="pw-export-text">
      <p class="hint">
        The file holds every saved password in plain text. Anyone who can open the file can read them, and other
        apps on this computer or a cloud folder it syncs to may copy it.
      </p>
      <p class="hint">Keep it only as long as you need it, then delete it (and empty the Recycle Bin or Trash).</p>
    </div>
    <div class="actions">
      <button class="button" value="">Cancel</button>
      <button class="button danger" value="ok">Export…</button>
    </div>
  </form>
</dialog>

<style>
  .hint + .hint {
    margin-top: var(--space-2);
  }
</style>
