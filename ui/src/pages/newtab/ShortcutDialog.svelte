<script lang="ts">
  // Add / edit a shortcut. A native modal <dialog>: focus moves into it, Tab stays inside, Escape closes, and
  // focus returns to the opener. The browser validates the URL (http/https only) and reports errors.
  import './shortcut-dialog.css';
  import { call, errorCode, errorText, type Shortcut } from './api';

  let {
    target,
    onDone,
    onClose,
  }: {
    /** null = add a new shortcut. */
    target: Shortcut | null;
    onDone: () => void;
    onClose: () => void;
  } = $props();

  let dialog: HTMLDialogElement | undefined = $state();
  // svelte-ignore state_referenced_locally
  let title = $state(target?.title ?? '');
  // svelte-ignore state_referenced_locally
  let url = $state(target?.url ?? '');
  let error = $state('');
  let busy = $state(false);

  $effect(() => {
    dialog?.showModal();
  });

  function message(e: unknown): string {
    const code = errorCode(e);
    const text = errorText(e);
    if (code === 400) return 'Enter a web address, for example example.com or https://example.com.';
    if (code === 409) return text === 'already a shortcut' ? 'That address is already a shortcut.' : 'You have reached the limit of 24 shortcuts.';
    if (code === 404 && target) return 'This shortcut no longer exists.';
    return `Could not save the shortcut (${text}).`;
  }

  async function submit(event: SubmitEvent) {
    event.preventDefault();
    if (busy) return;
    busy = true;
    error = '';
    try {
      const args = { title: title.trim(), url: url.trim() };
      if (target) await call('newtab.updateShortcut', { id: target.id, ...args });
      else await call('newtab.addShortcut', args);
      dialog?.close();
      onDone();
    } catch (e) {
      error = message(e);
    } finally {
      busy = false;
    }
  }
</script>

<dialog bind:this={dialog} class="sheet nt-shortcut" aria-labelledby="shortcut-title" onclose={onClose}>
  <form onsubmit={submit} novalidate>
    <h2 id="shortcut-title">{target ? 'Edit shortcut' : 'Add shortcut'}</h2>
    <label>
      <span>Name</span>
      <input bind:value={title} maxlength="80" autocomplete="off" placeholder="Optional" />
    </label>
    <label>
      <span>Address</span>
      <input
        bind:value={url}
        type="url"
        required
        maxlength="2048"
        autocomplete="off"
        spellcheck="false"
        placeholder="example.com"
        aria-invalid={error ? 'true' : undefined}
        aria-describedby={error ? 'shortcut-error' : undefined}
      />
    </label>
    {#if error}<p id="shortcut-error" class="error" role="alert">{error}</p>{/if}
    <div class="actions">
      <button type="button" class="btn" onclick={() => dialog?.close()}>Cancel</button>
      <button type="submit" class="btn primary" disabled={busy || !url.trim()}>{target ? 'Save' : 'Add'}</button>
    </div>
  </form>
</dialog>

