<script lang="ts">
  // New link (VAULT_SPEC §12.1): URL (http/https) and an optional title; the browser names it after the page or host
  // when the title is empty. Errors stay in the dialog.
  import Modal from './Modal.svelte';
  import { ops as api } from '../api2';
  import { errorText } from '../model';
  import { say } from '../store.svelte';

  let { folderId, onclose }: { folderId: string; onclose: () => void } = $props();
  let url = $state('');
  let title = $state('');
  let error = $state('');
  let busy = $state(false);
  const uid = $props.id();

  async function save(): Promise<void> {
    let u = url.trim();
    if (u && !/^[a-z][a-z0-9+.-]*:/i.test(u)) u = `https://${u}`;
    if (!/^https?:\/\/\S+$/i.test(u)) {
      error = 'Enter a web address that starts with http:// or https://.';
      return;
    }
    busy = true;
    try {
      const item = await api.createLink(folderId, u, title.trim());
      say(`Link “${item.name}” saved`);
      onclose();
    } catch (e) {
      error = errorText(e);
    } finally {
      busy = false;
    }
  }
</script>

<Modal title="New link" {onclose} onsubmit={save}>
  <label class="lab" for="{uid}-u">Address</label>
  <!-- svelte-ignore a11y_autofocus -->
  <input id="{uid}-u" class="field" type="url" bind:value={url} placeholder="https://" autofocus autocomplete="off" spellcheck="false" aria-invalid={!!error} aria-describedby={error ? `${uid}-e` : undefined} oninput={() => (error = '')} />
  <label class="lab" for="{uid}-t">Title <span class="opt">(optional)</span></label>
  <input id="{uid}-t" class="field" type="text" bind:value={title} maxlength="255" autocomplete="off" />
  {#if error}<p class="err" id="{uid}-e" role="alert">{error}</p>{/if}
  {#snippet actions()}
    <button class="button" type="button" onclick={onclose}>Cancel</button>
    <button class="button primary" type="submit" disabled={busy || !url.trim()}>Save link</button>
  {/snippet}
</Modal>

<style>
  .lab {
    margin-bottom: calc(-1 * var(--space-2));
    font-size: var(--text-sm);
    font-weight: var(--weight-medium);
  }
  .opt {
    color: var(--text-secondary);
    font-weight: var(--weight-regular);
  }
</style>
