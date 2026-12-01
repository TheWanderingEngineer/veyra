<script lang="ts">
  // One saved password, in place of the list in the Passwords section (loaded on first use): site, username (copy),
  // the password masked until revealed (passwords.reveal: the OS confirms it is the user), copy (the browser clears the
  // clipboard after 30 s), notes and earlier passwords after a reveal, dates, edit (passwords.update; a new username
  // gives the entry a new id) and delete (the section shows Undo). A revealed password is forgotten when this view
  // closes, when the page is hidden and after 60 s. Esc goes back to the list (or cancels editing).
  import { onMount, tick } from 'svelte';
  import PasswordInput from './PasswordInput.svelte';
  import {
    codeOf,
    failure,
    NOTES_MAX,
    passwords,
    reauthMessage,
    USERNAME_MAX,
    type Entry,
    type Reauth,
    type Revealed,
  } from './passwordsApi';
  import { hueBucket, monogram } from '../../lib/url';

  interface Props {
    entry: Entry;
    reauth: Reauth;
    say: (message: string, error?: boolean) => void;
    onback: () => void;
    ondelete: (entry: Entry) => void;
    /** After an edit: the entry as saved (its id changes with the username). */
    onchanged: (entry: Entry) => void;
  }
  let { entry, reauth, say, onback, ondelete, onchanged }: Props = $props();

  /** How long a revealed password stays on screen. */
  const REVEAL_MS = 60_000;

  let revealed = $state.raw<Revealed | null>(null);
  /** A calm line under the password: the OS prompt was cancelled or is already open. */
  let note = $state('');
  let busy = $state(false);
  let editing = $state(false);
  let username = $state('');
  let newPassword = $state('');
  let notes = $state('');
  /** False while the entry has notes that were not revealed yet (they cannot be edited unseen). */
  let notesLoaded = $state(false);
  /** The notes the edit started from (to send them only when changed). */
  let originalNotes = '';
  let editMessage = $state('');
  let root: HTMLElement;
  let timer: ReturnType<typeof setTimeout> | undefined;

  function forget(): void {
    clearTimeout(timer);
    revealed = null;
  }

  onMount(() => {
    root.querySelector<HTMLElement>('.back')?.focus();
    const onVisibility = () => document.hidden && forget();
    document.addEventListener('visibilitychange', onVisibility);
    return () => {
      document.removeEventListener('visibilitychange', onVisibility);
      forget();
      newPassword = '';
    };
  });

  // Another entry (a new id after a username change, or the list moved on): nothing revealed carries over.
  let shownId = '';
  $effect(() => {
    if (entry.id !== shownId) {
      shownId = entry.id;
      forget();
      note = '';
    }
  });

  /** The OS confirmation failed calmly (cancelled / already open): a note, not an error. */
  function trouble(e: unknown, what: string): void {
    const calm = reauthMessage(e, reauth);
    if (calm) note = calm;
    else say(failure(what, e), true);
  }

  async function reveal(): Promise<boolean> {
    if (revealed) return true;
    busy = true;
    note = '';
    try {
      const id = entry.id;
      const r = await passwords.reveal(id);
      if (id !== entry.id) return false;
      revealed = r;
      clearTimeout(timer);
      timer = setTimeout(forget, REVEAL_MS);
      return true;
    } catch (e) {
      trouble(e, 'Could not show the password');
      return false;
    } finally {
      busy = false;
    }
  }

  async function copy(field: 'username' | 'password'): Promise<void> {
    note = '';
    try {
      const ms = await passwords.copy(entry.id, field);
      say(field === 'username' ? 'Username copied.' : `Password copied. The clipboard is cleared in ${Math.round(ms / 1000)} seconds.`);
    } catch (e) {
      trouble(e, `Could not copy the ${field}`);
    }
  }

  async function edit(): Promise<void> {
    username = entry.username;
    newPassword = '';
    notesLoaded = !entry.hasNotes || revealed !== null;
    notes = originalNotes = revealed?.notes ?? '';
    editMessage = '';
    editing = true;
    await tick();
    root.querySelector<HTMLInputElement>('#pw-edit-user')?.focus();
  }

  async function loadNotes(): Promise<void> {
    if (await reveal()) {
      notes = originalNotes = revealed?.notes ?? '';
      notesLoaded = true;
    }
  }

  async function cancelEdit(): Promise<void> {
    editing = false;
    newPassword = '';
    await tick();
    root.querySelector<HTMLElement>('.edit-button')?.focus();
  }

  async function save(e: SubmitEvent): Promise<void> {
    e.preventDefault();
    if (busy) return;
    const patch: { username?: string; password?: string; notes?: string } = {};
    if (username !== entry.username) patch.username = username;
    if (newPassword) patch.password = newPassword;
    if (notesLoaded && notes !== originalNotes) patch.notes = notes;
    if (!Object.keys(patch).length) return void cancelEdit();
    busy = true;
    editMessage = '';
    try {
      const saved = await passwords.update(entry.id, patch);
      editing = false;
      newPassword = '';
      forget();
      onchanged(saved);
      say(`Changes saved for ${saved.host}`);
    } catch (err) {
      const code = codeOf(err);
      const text = err instanceof Error ? err.message : String(err);
      if (code === 409 && !/re-?authentication/i.test(text)) {
        editMessage = 'Another saved password for this site already uses that username.';
      } else {
        editMessage = reauthMessage(err, reauth) ?? failure('Could not save the changes', err);
      }
    } finally {
      busy = false;
    }
  }

  function onKeydown(e: KeyboardEvent): void {
    if (e.key !== 'Escape' || e.defaultPrevented) return;
    e.preventDefault();
    if (editing) void cancelEdit();
    else onback();
  }

  const date = (ms: number) =>
    ms ? new Date(ms).toLocaleDateString(undefined, { year: 'numeric', month: 'long', day: 'numeric' }) : 'Never';
  const hue = $derived(hueBucket(entry.host));
</script>

<!-- svelte-ignore a11y_no_static_element_interactions -->
<div class="detail" bind:this={root} onkeydown={onKeydown}>
  <button class="link-button back" type="button" onclick={onback}>
    <svg class="icon" width="14" height="14" viewBox="0 0 24 24" aria-hidden="true"><path d="M15 5l-7 7l7 7" /></svg>
    All passwords
  </button>
  <div class="card">
    <div class="row head">
      <span class="avatar mono-{hue}" aria-hidden="true">{monogram(entry.origin, entry.host)}</span>
      <div class="text">
        <h3 class="site" id="pw-detail-title">{entry.host}</h3>
        <span class="hint mono">{entry.origin}</span>
      </div>
      {#if entry.weak}<span class="badge warn">Weak</span>{/if}
      {#if entry.reused}<span class="badge warn">Reused</span>{/if}
    </div>

    {#if !editing}
      <div class="row">
        <div class="text">
          <span class="label">Username</span>
          <span class="value" class:none={!entry.username}>{entry.username || 'No username'}</span>
        </div>
        <button class="button" type="button" disabled={!entry.username} aria-label="Copy username" onclick={() => copy('username')}>Copy</button>
      </div>
      <div class="row column">
        <div class="line">
          <div class="text">
            <span class="label">Password</span>
            {#if revealed}
              <span class="value mono secret">{revealed.password}</span>
            {:else}
              <span class="value dots" aria-label="Hidden">••••••••••••</span>
            {/if}
          </div>
          <button class="button" type="button" disabled={busy} aria-pressed={revealed !== null} onclick={() => (revealed ? forget() : reveal())}>
            {revealed ? 'Hide' : 'Reveal'}
          </button>
          <button class="button" type="button" aria-label="Copy password" onclick={() => copy('password')}>Copy</button>
        </div>
        {#if note}<p class="hint" role="status">{note}</p>{/if}
        {#if revealed}<p class="hint">Hidden again in a minute.</p>{/if}
      </div>
      {#if entry.hasNotes}
        <div class="row">
          <div class="text">
            <span class="label">Notes</span>
            {#if revealed}
              <span class="value notes">{revealed.notes}</span>
            {:else}
              <span class="hint">Reveal the password to see the notes.</span>
            {/if}
          </div>
        </div>
      {/if}
      {#if revealed?.history.length}
        <div class="row column">
          <details>
            <summary>Earlier passwords ({revealed.history.length})</summary>
            <ul class="list">
              {#each revealed.history as h, i (i)}
                <li><span class="mono secret">{h.password}</span><span class="hint">{h.replacedMs ? `Replaced ${date(h.replacedMs)}` : ''}</span></li>
              {/each}
            </ul>
          </details>
        </div>
      {/if}
      {#if entry.weak || entry.reused}
        <div class="row">
          <p class="hint">
            {#if entry.weak}This password is easy to guess.{/if}
            {#if entry.reused}You use it for another site or account too, so a leak on one puts the others at risk.{/if}
            Change it on {entry.host}, then save the new one here.
          </p>
        </div>
      {/if}
      <div class="row">
        <dl class="dates">
          <div><dt>Saved</dt><dd>{date(entry.createdMs)}</dd></div>
          <div><dt>Changed</dt><dd>{date(entry.modifiedMs)}</dd></div>
          <div>
            <dt>Last used</dt>
            <dd>{date(entry.usedMs)}{entry.timesUsed > 1 ? ` (${entry.timesUsed} times)` : ''}</dd>
          </div>
        </dl>
      </div>
      <div class="row actions">
        <button class="link-button delete" type="button" onclick={() => ondelete(entry)}>Delete</button>
        <span class="grow"></span>
        <button class="button edit-button" type="button" onclick={edit}>Edit</button>
      </div>
    {:else}
      <form class="row column" onsubmit={save}>
        <div class="fields">
          <label for="pw-edit-user">Username</label>
          <input id="pw-edit-user" class="field" type="text" bind:value={username} maxlength={USERNAME_MAX} spellcheck="false" autocomplete="off" />
          <label for="pw-edit-pass">New password</label>
          <PasswordInput id="pw-edit-pass" value={newPassword} oninput={(v) => (newPassword = v)} placeholder="Unchanged" onerror={(m) => (editMessage = m)} />
          <label for="pw-edit-notes">Notes</label>
          {#if notesLoaded}
            <textarea class="field" id="pw-edit-notes" rows="3" bind:value={notes} maxlength={NOTES_MAX}></textarea>
          {:else}
            <div><button id="pw-edit-notes" class="button" type="button" disabled={busy} onclick={loadNotes}>Show notes to edit them</button></div>
          {/if}
        </div>
        {#if username !== entry.username}
          <p class="hint">The password is saved under the new username; the old one is removed.</p>
        {/if}
        {#if editMessage}<p class="hint warn" role="alert">{editMessage}</p>{/if}
        {#if note && !editMessage}<p class="hint" role="status">{note}</p>{/if}
        <div class="actions">
          <button class="button" type="button" onclick={cancelEdit}>Cancel</button>
          <button class="button primary" type="submit" disabled={busy}>Save</button>
        </div>
      </form>
    {/if}
  </div>
</div>

<style>
  .back {
    display: inline-flex;
    align-items: center;
    gap: 2px;
    margin: 0 0 var(--space-3) calc(-1 * var(--space-1));
  }
  .head {
    gap: var(--space-3);
  }
  .avatar {
    display: grid;
    flex: none;
    place-items: center;
    width: 40px;
    height: 40px;
    border-radius: var(--st-radius-inner);
    font-size: var(--text-lg);
    font-weight: var(--weight-semibold);
  }
  .site {
    margin: 0;
    padding: 0;
    overflow: hidden;
    color: var(--text-primary);
    font-size: var(--text-lg);
    letter-spacing: 0;
    text-overflow: ellipsis;
    white-space: nowrap;
  }
  .text .mono {
    font-size: var(--text-xs);
  }
  .line {
    display: flex;
    align-items: center;
    gap: var(--space-2);
  }
  .line .text {
    margin-right: var(--space-2);
  }
  .label {
    color: var(--text-secondary);
    font-size: var(--text-sm);
    font-weight: var(--weight-regular);
  }
  .value {
    overflow-wrap: anywhere;
  }
  .none {
    color: var(--text-secondary);
  }
  .dots {
    letter-spacing: 0.12em;
  }
  .text .secret {
    font-size: var(--text-base);
  }
  .notes {
    white-space: pre-wrap;
  }
  summary {
    cursor: pointer;
    font-weight: var(--weight-medium);
  }
  details .list {
    margin-top: var(--space-2);
  }
  .dates {
    display: flex;
    flex-wrap: wrap;
    gap: var(--space-2) var(--space-6);
    margin: 0;
  }
  dt {
    color: var(--text-secondary);
    font-size: var(--text-xs);
  }
  dd {
    margin: 0;
    font-size: var(--text-sm);
  }
  .actions {
    display: flex;
    align-items: center;
    gap: var(--space-2);
  }
  form .actions {
    justify-content: flex-end;
  }
  .grow {
    flex: 1;
  }
  .link-button.delete {
    color: var(--warning);
  }
  .badge.warn {
    background: color-mix(in oklab, var(--warning) 14%, transparent);
    color: var(--warning);
  }
  .fields {
    display: grid;
    grid-template-columns: max-content minmax(0, 1fr);
    align-items: center;
    gap: var(--space-3) var(--space-4);
  }
  .fields > label {
    color: var(--text-secondary);
    font-size: var(--text-sm);
  }
  .fields .field,
  textarea {
    width: 100%;
  }
  textarea {
    padding: var(--space-2) var(--space-3);
    resize: vertical;
    font: inherit;
  }
  .mono-0 { background: var(--mono-0-bg); color: var(--mono-0-fg); }
  .mono-1 { background: var(--mono-1-bg); color: var(--mono-1-fg); }
  .mono-2 { background: var(--mono-2-bg); color: var(--mono-2-fg); }
  .mono-3 { background: var(--mono-3-bg); color: var(--mono-3-fg); }
  .mono-4 { background: var(--mono-4-bg); color: var(--mono-4-fg); }
  .mono-5 { background: var(--mono-5-bg); color: var(--mono-5-fg); }
</style>
