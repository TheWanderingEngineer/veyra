<script lang="ts">
  // "Add password" dialog of the Passwords section (passwords.add), loaded on first use with ./dialog.css. A site
  // typed without a scheme is saved as https://. Failures stay in the dialog (toasts sit under a modal dialog).
  import { onMount } from 'svelte';
  import './dialog.css';
  import PasswordInput from './PasswordInput.svelte';
  import { codeOf, failure, normalizeUrl, NOTES_MAX, passwords, URL_MAX, USERNAME_MAX, type Entry } from './passwordsApi';

  interface Props {
    /** Called once when the dialog closes, with the saved entry (null: cancelled). */
    onclose: (saved: Entry | null) => void;
  }
  let { onclose }: Props = $props();

  let dialog: HTMLDialogElement;
  let url = $state('');
  let username = $state('');
  let password = $state('');
  let notes = $state('');
  let message = $state('');
  let busy = $state(false);
  let saved: Entry | null = null;

  onMount(() => dialog.showModal());

  async function submit(e: SubmitEvent): Promise<void> {
    e.preventDefault();
    if (busy) return;
    message = '';
    if (!url.trim() || !password) {
      message = !url.trim() ? 'Enter the address of the site.' : 'Enter the password.';
      return;
    }
    busy = true;
    try {
      saved = await passwords.add({ url: normalizeUrl(url), username, password, ...(notes ? { notes } : {}) });
      password = '';
      dialog.close();
    } catch (err) {
      const code = codeOf(err);
      message =
        code === 400
          ? 'Enter a web address, such as https://example.com.'
          : code === 409
            ? 'A password for this site and username is already saved. Open it in the list to change it.'
            : failure('Could not save the password', err);
    } finally {
      busy = false;
    }
  }

  function cancel(): void {
    password = '';
    dialog.close();
  }
</script>

<dialog class="st-dialog pw-dialog" bind:this={dialog} aria-labelledby="pw-add-title" onclose={() => onclose(saved)}>
  <form onsubmit={submit} novalidate>
    <!-- svelte-ignore a11y_autofocus -->
    <h2 id="pw-add-title" tabindex="-1" autofocus>Add password</h2>
    <div class="fields">
      <label for="pw-add-url">Site</label>
      <input id="pw-add-url" class="field" type="text" bind:value={url} maxlength={URL_MAX} placeholder="https://example.com" spellcheck="false" autocomplete="off" required />
      <label for="pw-add-user">Username</label>
      <input id="pw-add-user" class="field" type="text" bind:value={username} maxlength={USERNAME_MAX} placeholder="Email address or username" spellcheck="false" autocomplete="off" />
      <label for="pw-add-pass">Password</label>
      <PasswordInput id="pw-add-pass" value={password} oninput={(v) => (password = v)} required onerror={(m) => (message = m)} />
      <label for="pw-add-notes">Notes</label>
      <textarea class="field" id="pw-add-notes" rows="3" bind:value={notes} maxlength={NOTES_MAX} placeholder="Optional"></textarea>
    </div>
    <p class="hint warn msg" role="alert">{message}</p>
    <div class="actions">
      <button class="button" type="button" onclick={cancel}>Cancel</button>
      <button class="button primary" type="submit" disabled={busy}>Save</button>
    </div>
  </form>
</dialog>

<style>
  .fields {
    display: grid;
    grid-template-columns: max-content minmax(0, 1fr);
    align-items: center;
    gap: var(--space-3) var(--space-4);
  }
  label {
    color: var(--text-secondary);
    font-size: var(--text-sm);
  }
  .fields :global(.field),
  textarea {
    width: 100%;
  }
  textarea {
    padding: var(--space-2) var(--space-3);
    resize: vertical;
    font: inherit;
  }
  label[for='pw-add-notes'] {
    align-self: start;
    padding-top: var(--space-2);
  }
  .msg:empty {
    display: none;
  }
  .msg {
    margin-top: var(--space-3);
  }
  :global(.st .st-dialog.pw-dialog) {
    width: min(520px, calc(100vw - 32px));
  }
</style>
