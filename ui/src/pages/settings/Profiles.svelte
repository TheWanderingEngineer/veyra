<script lang="ts">
  // Profiles section of veyra://settings/#profiles (PRF-001..003, PRF-007), a lazy chunk (sections.ts).
  // Rename, color, picture (PictureEditor.svelte), avatar (initials or one emoji), reorder, open, delete with a confirmation, add, and the startup
  // picker switch. Changes apply immediately (UI-020). Contract: docs/bridge/profiles.md.
  import Switch from '../../lib/controls/Switch.svelte';
  import { onMount, tick } from 'svelte';
  import type { SectionProps } from './sections';
  import './dialog.css';
  import { api, onPageEvent } from './api';
  import Avatar, { avatarText } from '../../components/profiles/Avatar.svelte';
  import StatePanel from '../../components/feedback/StatePanel.svelte';
  import PictureEditor from '../../components/profiles/PictureEditor.svelte';
  import {
    avatarError,
    COLOR_NAMES,
    COLORS,
    EMOJI,
    parseProfileList,
    profileErrorText,
    type Profile,
    type ProfileList,
  } from '../../lib/profiles';

  let { say }: SectionProps = $props();

  let list: ProfileList | null = $state.raw(null);
  let unavailable = $state(false);
  let editing: number | null = $state(null);
  let deleting: Profile | null = $state.raw(null);
  let newName = $state('');
  let customError = $state('');

  async function load(): Promise<void> {
    try {
      list = parseProfileList(await api.call('profiles.list'));
      unavailable = false;
    } catch {
      unavailable = list === null;
    }
  }

  let timer: ReturnType<typeof setTimeout> | undefined;
  onMount(() => {
    const off = onPageEvent((e) => {
      if (e.event === 'profiles.changed') {
        clearTimeout(timer);
        timer = setTimeout(() => void load(), 100);
      }
    });
    void load();
    return () => {
      off();
      clearTimeout(timer);
    };
  });

  /** Runs a profiles.* command, reports a failure, then reloads the list. Resolves true on success. */
  async function run(cmd: string, args: Record<string, unknown>, failure: string): Promise<boolean> {
    try {
      await api.call(cmd, args);
      return true;
    } catch (e) {
      say(`${failure}: ${profileErrorText(e)}`, true);
      return false;
    } finally {
      await load();
    }
  }

  const update = (p: Profile, fields: Record<string, unknown>) => run('profiles.update', { id: p.id, ...fields }, `Could not change ${p.name}`);

  async function rename(p: Profile, input: HTMLInputElement): Promise<void> {
    const name = input.value.trim();
    if (name === p.name) return;
    if (!name) {
      input.value = p.name;
      say('A profile needs a name.', true);
      return;
    }
    if (!(await update(p, { name }))) input.value = p.name;
  }

  function toggle(p: Profile): void {
    editing = editing === p.id ? null : p.id;
    customError = '';
  }

  function setCustom(p: Profile, value: string): void {
    const v = value.trim();
    customError = avatarError(v) ?? '';
    if (!customError && v && v !== p.avatar) void update(p, { avatar: v });
  }

  // Profile picture (PRF-003): the editor dialog crops and re-encodes; the browser stores and syncs the result.
  let picturing: Profile | null = $state.raw(null);

  async function savePicture(p: Profile, picture: string): Promise<boolean> {
    const ok = await run('profiles.setPicture', { id: p.id, picture }, `Could not save the picture of ${p.name}`);
    if (ok) say(`Picture of ${p.name} saved`);
    return ok;
  }

  async function removePicture(p: Profile): Promise<void> {
    if (await run('profiles.setPicture', { id: p.id, picture: '' }, `Could not remove the picture of ${p.name}`)) {
      say(`Picture of ${p.name} removed`);
      await tick();
      document.getElementById(`picture-choose-${p.id}`)?.focus();
    }
  }

  async function closePicture(): Promise<void> {
    const p = picturing;
    picturing = null;
    await tick();
    if (p) document.getElementById(`picture-choose-${p.id}`)?.focus();
  }

  async function move(index: number, delta: -1 | 1): Promise<void> {
    if (!list) return;
    const ids = list.profiles.map((p) => p.id);
    const id = ids[index]!;
    ids.splice(index, 1);
    ids.splice(index + delta, 0, id);
    await run('profiles.reorder', { ids }, 'Could not reorder the profiles');
    // Keep keyboard focus on the moved profile (its row moved in the DOM).
    await tick();
    const keep = document.getElementById(`move-${delta < 0 ? 'up' : 'down'}-${id}`) as HTMLButtonElement | null;
    (keep && !keep.disabled ? keep : document.getElementById(`move-${delta < 0 ? 'down' : 'up'}-${id}`))?.focus();
  }

  async function add(e: SubmitEvent): Promise<void> {
    e.preventDefault();
    const name = newName.trim();
    try {
      const reply = (await api.call('profiles.create', name ? { name } : {})) as { profile?: { id?: unknown; name?: unknown } };
      newName = '';
      say(`${typeof reply?.profile?.name === 'string' ? reply.profile.name : 'Profile'} added`);
      if (typeof reply?.profile?.id === 'number') editing = reply.profile.id;
    } catch (err) {
      say(`Could not add the profile: ${profileErrorText(err)}`, true);
    }
    await load();
  }

  // Delete confirmation (PRF-007): a native modal dialog; Escape or Cancel keeps the profile.
  let dialog: HTMLDialogElement | undefined = $state();
  $effect(() => {
    if (dialog && !dialog.open) dialog.showModal();
  });
  // The submit event is synchronous (the close event can lag in a background tab), so the deletion starts here.
  async function onDialogSubmit(e: SubmitEvent): Promise<void> {
    const p = deleting;
    if (!p || (e.submitter as HTMLButtonElement | null)?.value !== 'ok') return;
    if (await run('profiles.delete', { id: p.id }, `Could not delete ${p.name}`)) {
      say(`${p.name} deleted`);
      document.getElementById('new-profile-name')?.focus();
    }
  }
  function onDialogClose(): void {
    deleting = null;
  }

  const details = (p: Profile) =>
    [p.isDefault ? 'Default profile' : '', p.id === list?.currentId ? 'This window' : p.open ? 'Open' : ''].filter(Boolean).join(' · ');
</script>

<div class="card">
  {#if !list}
    <div class="row">
      {#if unavailable}
        <StatePanel compact kind="error" title="Profiles are not available in this build." />
      {:else}
        <StatePanel compact kind="loading" title="Loading profiles…" />
      {/if}
    </div>
  {:else}
    <ul class="profiles rows" id="profile-list" aria-label="Profiles">
      {#each list.profiles as p, i (p.id)}
        <li>
          <div class="row">
            <span class="big"><Avatar name={p.name} color={p.color} avatar={p.avatar} picture={p.picture} /></span>
            <div class="text">
              <span class="label">{p.name}</span>
              {#if details(p)}<span class="hint">{details(p)}</span>{/if}
            </div>
            <div class="row-actions">
              <button id="move-up-{p.id}" class="icon-btn" type="button" aria-label="Move {p.name} up" title="Move up" disabled={i === 0} onclick={() => move(i, -1)}>
                <svg class="icon" width="16" height="16" viewBox="0 0 24 24" aria-hidden="true"><path d="M6 14l6-6l6 6" /></svg>
              </button>
              <button id="move-down-{p.id}" class="icon-btn" type="button" aria-label="Move {p.name} down" title="Move down" disabled={i === list.profiles.length - 1} onclick={() => move(i, 1)}>
                <svg class="icon" width="16" height="16" viewBox="0 0 24 24" aria-hidden="true"><path d="M6 10l6 6l6-6" /></svg>
              </button>
              <button
                class="button"
                type="button"
                aria-expanded={editing === p.id}
                aria-controls="profile-edit-{p.id}"
                aria-label="Customize {p.name}"
                onclick={() => toggle(p)}>Customize</button
              >
              {#if p.id !== list.currentId}
                <button class="button" type="button" aria-label="Open {p.name}" onclick={() => run('profiles.open', { id: p.id }, `Could not open ${p.name}`)}>Open</button>
              {/if}
              {#if !p.isDefault}
                <button class="button" type="button" aria-label="Delete {p.name}" onclick={() => (deleting = p)}>Delete…</button>
              {/if}
            </div>
          </div>

          {#if editing === p.id}
            <div class="editor" id="profile-edit-{p.id}">
              <div class="field-row">
                <span class="label" id="picture-label-{p.id}">Picture</span>
                <div class="picture-choice" role="group" aria-labelledby="picture-label-{p.id}">
                  <span class="picture-face"><Avatar name={p.name} color={p.color} avatar={p.avatar} picture={p.picture} /></span>
                  <button id="picture-choose-{p.id}" class="button" type="button" aria-label="{p.picture ? 'Change' : 'Add'} picture of {p.name}" onclick={() => (picturing = p)}
                    >{p.picture ? 'Change…' : 'Add picture…'}</button
                  >
                  {#if p.picture}
                    <button id="picture-remove-{p.id}" class="button ghost" type="button" aria-label="Remove picture of {p.name}" onclick={() => removePicture(p)}>Remove</button>
                  {/if}
                </div>
              </div>

              <label class="field-row">
                <span class="label">Name</span>
                <input class="field" type="text" maxlength="40" value={p.name} autocomplete="off" spellcheck="false" onchange={(e) => rename(p, e.currentTarget)} />
              </label>

              <div class="field-row">
                <span class="label" id="color-label-{p.id}">Color</span>
                <div class="swatches" role="radiogroup" aria-labelledby="color-label-{p.id}">
                  {#each COLORS as c (c)}
                    <label class="swatch" data-color={c} title={COLOR_NAMES[c]}>
                      <input type="radio" name="color-{p.id}" checked={p.color === c} onchange={() => update(p, { color: c })} />
                      <span class="sr-only">{COLOR_NAMES[c]}</span>
                    </label>
                  {/each}
                </div>
              </div>

              <div class="field-row top">
                <span class="label" id="avatar-label-{p.id}">Avatar</span>
                <div class="avatar-choice">
                  <div class="emoji" role="radiogroup" aria-labelledby="avatar-label-{p.id}">
                    <label class="pick" title="Initials">
                      <input type="radio" name="avatar-{p.id}" checked={p.avatar === ''} onchange={() => update(p, { avatar: '' })} />
                      <span class="pick-face" aria-hidden="true">{avatarText(p.name, '')}</span>
                      <span class="sr-only">Initials</span>
                    </label>
                    {#each EMOJI as em (em)}
                      <label class="pick">
                        <input type="radio" name="avatar-{p.id}" checked={p.avatar === em} onchange={() => update(p, { avatar: em })} />
                        <span class="pick-face">{em}</span>
                      </label>
                    {/each}
                  </div>
                  <label class="custom">
                    <span class="hint">Other emoji</span>
                    <input
                      class="field small"
                      type="text"
                      value={p.avatar && !EMOJI.includes(p.avatar) ? p.avatar : ''}
                      autocomplete="off"
                      spellcheck="false"
                      aria-invalid={customError !== ''}
                      aria-describedby={customError ? `avatar-error-${p.id}` : undefined}
                      oninput={(e) => (customError = avatarError(e.currentTarget.value.trim()) ?? '')}
                      onchange={(e) => setCustom(p, e.currentTarget.value)}
                    />
                  </label>
                  {#if customError}<span class="error" id="avatar-error-{p.id}">{customError}</span>{/if}
                  {#if p.picture}<span class="hint">Shown in private windows, and if the picture is removed.</span>{/if}
                </div>
              </div>
            </div>
          {/if}
        </li>
      {/each}
    </ul>

    <form class="row add" onsubmit={add}>
      <input
        id="new-profile-name"
        class="field grow"
        type="text"
        maxlength="40"
        value={newName}
        oninput={(e) => (newName = e.currentTarget.value)}
        placeholder="Name (optional)"
        aria-label="Name of the new profile"
        autocomplete="off"
        spellcheck="false"
      />
      <button class="button" type="submit">Add profile</button>
    </form>
  {/if}
</div>

{#if list}
  <h3>Startup</h3>
  <div class="card">
    <div class="row">
      <div class="text">
        <label class="label" for="profile-picker">Show profile picker at startup</label>
        <span class="hint">Choose which profile to open each time Veyra starts.</span>
      </div>
      <Switch
        id="profile-picker"
        checked={list.pickerAtStartup}
        onchange={(e) => run('profiles.setPickerAtStartup', { enabled: e.currentTarget.checked }, 'Could not change the setting')}
      />
    </div>
  </div>
{/if}

{#if picturing}
  {@const p = picturing}
  <PictureEditor name={p.name} color={p.color} avatar={p.avatar} onSave={(picture) => savePicture(p, picture)} onClose={closePicture} />
{/if}

{#if deleting}
  <!-- Native modal: traps focus, Escape cancels; styles: dialog.css. -->
  <dialog class="st-dialog" bind:this={dialog} aria-labelledby="delete-title" aria-describedby="delete-text" onclose={onDialogClose}>
    <form method="dialog" onsubmit={onDialogSubmit}>
      <!-- svelte-ignore a11y_autofocus -->
      <h2 id="delete-title" tabindex="-1" autofocus>Delete “{deleting.name}”?</h2>
      <p class="hint" id="delete-text">
        All of this profile’s data is removed from this device: browsing history, bookmarks, cookies and site data,
        extensions and settings. Its windows{deleting.id === list?.currentId ? ', including this one,' : ''} close. This
        cannot be undone.
      </p>
      <div class="actions">
        <button class="button" value="">Cancel</button>
        <button class="button danger" value="ok">Delete profile</button>
      </div>
    </form>
  </dialog>
{/if}

<style>
  /* Cards, rows, fields and switches: settings.css. */
  .profiles {
    margin: 0;
    padding: 0;
    list-style: none;
  }
  .row {
    gap: var(--space-3);
  }
  .big {
    display: contents;
    --avatar-size: 36px;
  }
  .label {
    overflow-wrap: anywhere;
  }
  .icon-btn {
    display: inline-grid;
    place-items: center;
    width: var(--control-h);
    height: var(--control-h);
    border: 0;
    border-radius: var(--radius-md);
    background: none;
    color: var(--text-secondary);
    cursor: pointer;
    transition:
      background-color var(--motion-micro) var(--ease-standard),
      color var(--motion-micro) var(--ease-standard),
      scale var(--motion-standard) var(--ease-spring);
  }
  .icon-btn:hover:not(:disabled) {
    background: var(--surface-hover);
    color: var(--text-primary);
    transition-duration: var(--motion-instant), var(--motion-instant), var(--motion-standard);
  }
  .icon-btn:active:not(:disabled) {
    background: var(--surface-pressed);
    scale: 0.94;
  }
  .icon-btn:disabled {
    color: var(--text-disabled);
    cursor: default;
  }
  .row-actions {
    display: flex;
    flex-wrap: wrap;
    justify-content: flex-end;
    gap: var(--space-1);
  }

  .editor {
    display: grid;
    gap: var(--space-3);
    margin: 0 var(--space-4) var(--space-4) calc(var(--space-4) + 36px + var(--space-3));
    padding: var(--space-4);
    border-radius: var(--st-radius-inner);
    background: var(--st-inset);
  }
  .field-row {
    display: flex;
    align-items: center;
    gap: var(--space-3);
  }
  .field-row.top {
    align-items: flex-start;
  }
  .field-row > .label {
    width: 64px;
    flex: none;
  }
  .field-row.top > .label {
    padding-top: 6px;
  }
  .field-row .field {
    width: 240px;
    max-width: 100%;
  }
  .field.small {
    width: 72px;
    text-align: center;
  }
  .grow {
    flex: 1;
    min-width: 0;
  }
  .error {
    color: var(--warning);
    font-size: var(--text-sm);
  }

  /* Color swatches and avatar picks: radio inputs, visually hidden, the label is the target. */
  .swatches,
  .emoji {
    display: flex;
    flex-wrap: wrap;
    gap: var(--space-2);
  }
  .swatch,
  .pick {
    position: relative;
    display: grid;
    place-items: center;
    width: 28px;
    height: 28px;
    border-radius: 50%;
    cursor: pointer;
  }
  .swatch {
    background: light-dark(var(--pc-l), var(--pc-d));
  }
  .pick {
    background: var(--surface-hover);
    font-size: var(--text-xl);
  }
  .pick:hover {
    background: var(--surface-pressed);
  }
  .swatch input,
  .pick input {
    position: absolute;
    margin: 0;
    opacity: 0;
    pointer-events: none;
  }
  .swatch:has(:checked),
  .pick:has(:checked) {
    box-shadow:
      0 0 0 2px var(--surface),
      0 0 0 4px var(--accent);
  }
  .swatch:has(:focus-visible),
  .pick:has(:focus-visible) {
    outline: var(--focus-w) solid var(--focus-ring);
    outline-offset: 4px;
  }
  .pick-face {
    line-height: 1;
  }
  .pick:first-child .pick-face {
    font-size: var(--text-sm);
    font-weight: var(--weight-semibold);
  }
  .avatar-choice {
    display: grid;
    gap: var(--space-2);
  }
  .picture-choice {
    display: flex;
    flex-wrap: wrap;
    align-items: center;
    gap: var(--space-2);
  }
  .picture-face {
    display: contents;
    --avatar-size: 32px;
  }
  .picture-face + .button {
    margin-left: var(--space-1);
  }
  .custom {
    display: flex;
    align-items: center;
    gap: var(--space-2);
  }

  @media (max-width: 600px) {
    .editor {
      margin-left: var(--space-4);
    }
  }
  @media (forced-colors: active) {
    .swatch {
      forced-color-adjust: none;
      border: 1px solid CanvasText;
    }
    .swatch:has(:checked),
    .pick:has(:checked) {
      outline: 2px solid Highlight;
    }
  }
</style>
