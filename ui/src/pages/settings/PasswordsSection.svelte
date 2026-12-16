<script lang="ts">
  // The Passwords section of veyra://settings/#passwords (PWD-002..PWD-006), lazily loaded (sections.ts): offer to
  // save, the generator's defaults, password health (weak / reused, a click filters the list), the saved passwords
  // grouped by site with search (a row opens PasswordDetail in place of the list), add, the sites never saved, CSV
  // import (with a guide for exporting from Chrome, Edge or Firefox: PasswordImportGuide) and export.
  // passwords.changed (another window, the sidebar, sync, clear browsing data) reloads it.
  // A locked or unavailable vault shows why instead of the list. Data layer: ./passwordsApi.ts.
  import { onMount, tick } from 'svelte';
  import Slider from '../../lib/controls/Slider.svelte';
  import Switch from '../../lib/controls/Switch.svelte';
  import Segmented from '../../lib/controls/Segmented.svelte';
  import StatePanel from '../../components/feedback/StatePanel.svelte';
  import { hueBucket, monogram } from '../../lib/url';
  import type { SectionProps } from './sections';
  import { onPageEvent } from './api';
  import {
    codeOf,
    failure,
    filterEntries,
    GEN_MAX,
    GEN_MIN,
    GRACE_OPTIONS,
    groupBySite,
    healthOf,
    importSummary,
    passwords,
    type Entry,
    type HealthFilter,
    type SettingsPatch,
    type Status,
  } from './passwordsApi';

  let { say, show }: SectionProps = $props();

  const KEY = 'M8 13a4 4 0 1 0 0 8a4 4 0 0 0 0-8zM10.8 14.2L20 5M17 8l2.5 2.5M14.5 10.5l2 2';

  let status = $state.raw<Status | null>(null);
  /** Why the section cannot load at all ('' while it can). */
  let failed = $state('');
  let entries = $state.raw<Entry[]>([]);
  let listState = $state<'loading' | 'ok' | 'failed'>('loading');
  let never = $state.raw<string[]>([]);
  let query = $state('');
  let filter = $state<HealthFilter>('all');
  let liveLength = $state<number | null>(null);
  let importNote = $state('');
  let listCard: HTMLElement | undefined = $state();

  const health = $derived(healthOf(entries));
  const groups = $derived(groupBySite(filterEntries(entries, query, filter)));
  const length = $derived(liveLength ?? status?.generatorLength ?? 20);

  // ------------------------------------------------------------------ loading

  async function loadStatus(): Promise<Status | null> {
    try {
      status = await passwords.status();
      failed = '';
    } catch (e) {
      status = null;
      failed =
        codeOf(e) === 403
          ? 'Saved passwords are not available in a private window.'
          : codeOf(e) === 404
            ? 'The password manager is not available in this version of Veyra.'
            : 'Passwords could not be loaded.';
    }
    return status;
  }

  async function loadList(): Promise<void> {
    try {
      entries = await passwords.list();
      listState = 'ok';
    } catch {
      listState = 'failed';
    }
  }

  async function loadNever(): Promise<void> {
    try {
      never = await passwords.never();
    } catch {
      never = [];
    }
  }

  async function loadAll(): Promise<void> {
    const s = await loadStatus();
    if (s?.state === 'ok') await Promise.all([loadList(), loadNever()]);
  }

  let timer: ReturnType<typeof setTimeout> | undefined;
  onMount(() => {
    void loadAll();
    const off = onPageEvent((e) => {
      if (e.event !== 'passwords.changed') return;
      clearTimeout(timer);
      timer = setTimeout(() => void loadAll(), 100);
    });
    return () => {
      off();
      clearTimeout(timer);
    };
  });

  // ------------------------------------------------------------------ settings

  async function setSettings(patch: SettingsPatch): Promise<void> {
    try {
      status = await passwords.setSettings(patch);
    } catch (e) {
      say(failure('Could not change the setting', e), true);
      void loadStatus();
    } finally {
      liveLength = null;
    }
  }

  // ------------------------------------------------------------------ detail (in place of the list)

  let Detail = $state.raw<typeof import('./PasswordDetail.svelte').default | null>(null);
  let detailId = $state<string | null>(null);
  const detail = $derived(detailId ? entries.find((e) => e.id === detailId) ?? null : null);

  async function openDetail(id: string): Promise<void> {
    try {
      Detail ??= (await import('./PasswordDetail.svelte')).default;
      detailId = id;
      await tick();
      listCard?.closest('section')?.scrollIntoView({ block: 'start' });
    } catch (e) {
      say(failure('Could not open the password', e), true);
    }
  }

  async function closeDetail(): Promise<void> {
    const id = detailId;
    detailId = null;
    await tick();
    const row = id ? listCard?.querySelector<HTMLElement>(`[data-id="${id}"]`) : null;
    row?.scrollIntoView({ block: 'center' });
    row?.focus();
  }

  // An entry that went away meanwhile (deleted in another window, synced): back to the list.
  $effect(() => {
    if (detailId && listState === 'ok' && !detail) detailId = null;
  });

  function onChanged(saved: Entry): void {
    entries = [...entries.filter((e) => e.id !== detailId && e.id !== saved.id), saved];
    detailId = saved.id;
    void loadList();
  }

  async function remove(entry: Entry): Promise<void> {
    try {
      await passwords.remove(entry.id);
    } catch (e) {
      say(failure('Could not delete the password', e), true);
      return;
    }
    entries = entries.filter((e) => e.id !== entry.id);
    detailId = null;
    void tick().then(() => listCard?.querySelector<HTMLElement>('input')?.focus());
    const what = entry.username ? `${entry.username} on ${entry.host}` : entry.host;
    const { toast } = await import('../../lib/toast');
    toast(`Password deleted for ${what}`, {
      action: {
        label: 'Undo',
        run: async () => {
          try {
            await passwords.undoDelete(entry.id);
            await loadList();
          } catch (e) {
            say(codeOf(e) === 410 ? 'Too late to undo: the password stays deleted.' : failure('Could not restore the password', e), true);
          }
        },
      },
    });
  }

  // ------------------------------------------------------------------ dialogs: add, export

  let Add = $state.raw<typeof import('./PasswordAdd.svelte').default | null>(null);
  let adding = $state(false);
  async function add(): Promise<void> {
    try {
      Add ??= (await import('./PasswordAdd.svelte')).default;
      adding = true;
    } catch (e) {
      say(failure('Could not open the dialog', e), true);
    }
  }
  function onAdded(saved: Entry | null): void {
    adding = false;
    if (!saved) return;
    say(`Password saved for ${saved.host}`);
    void loadList();
  }

  let Export = $state.raw<typeof import('./PasswordExport.svelte').default | null>(null);
  let exporting = $state(false);
  async function askExport(): Promise<void> {
    try {
      Export ??= (await import('./PasswordExport.svelte')).default;
      exporting = true;
    } catch (e) {
      say(failure('Could not open the dialog', e), true);
    }
  }
  async function onExportClose(confirmed: boolean): Promise<void> {
    exporting = false;
    if (!confirmed) return;
    try {
      const n = await passwords.export();
      if (n !== null) say(`${n === 1 ? '1 password' : `${n} passwords`} exported. Delete the file when you no longer need it.`);
    } catch (e) {
      const code = codeOf(e);
      if (code === 401) say('The export was cancelled: your computer did not confirm it is you.');
      else if (code === 409) say('A confirmation prompt is already open. Finish it first.');
      else say(failure('Could not export the passwords', e), true);
    }
  }

  let Guide = $state.raw<typeof import('./PasswordImportGuide.svelte').default | null>(null);
  let guiding = $state(false);
  async function openGuide(): Promise<void> {
    try {
      Guide ??= (await import('./PasswordImportGuide.svelte')).default;
      guiding = true;
    } catch (e) {
      say(failure('Could not open the dialog', e), true);
    }
  }
  function onGuideClose(choose: boolean): void {
    guiding = false;
    if (choose) void runImport();
  }

  let importing = $state(false);
  async function runImport(): Promise<void> {
    importing = true;
    importNote = '';
    try {
      const r = await passwords.import();
      if (r) {
        importNote = importSummary(r);
        say(importNote, r.failed > 0 && !r.added && !r.updated);
        void loadAll();
      }
    } catch (e) {
      say(codeOf(e) === 413 ? 'The file is too large to import (over 8 MB).' : failure('Could not import the passwords', e), true);
    } finally {
      importing = false;
    }
  }

  async function removeNever(origin: string): Promise<void> {
    try {
      never = await passwords.removeNever(origin);
      say(`Veyra will offer to save passwords on ${origin.replace(/^https?:\/\//, '')} again`);
    } catch (e) {
      say(failure('Could not remove the site', e), true);
    }
  }

  async function setFilter(f: HealthFilter): Promise<void> {
    filter = filter === f ? 'all' : f;
    await tick();
    listCard?.scrollIntoView({ block: 'nearest' });
  }
</script>

{#snippet icon(path: string, size = 16)}
  <svg class="icon" width={size} height={size} viewBox="0 0 24 24" aria-hidden="true" focusable="false"><path d={path} /></svg>
{/snippet}

{#if failed}
  <div class="card"><div class="row"><StatePanel compact kind="error" title={failed} action={{ label: 'Try again', run: loadAll }} /></div></div>
{:else if !status}
  <div class="card"><div class="row"><StatePanel compact kind="loading" /></div></div>
{:else if Detail && detail}
  <Detail entry={detail} reauth={status.reauth} {say} onback={closeDetail} ondelete={remove} onchanged={onChanged} />
{:else}
  {@const s = status}
  {#if s.state !== 'ok'}
    <div class="card">
      <div class="row locked" role="status">
        <span class="tile">{@render icon(s.state === 'locked' ? 'M7.5 10.5V8a4.5 4.5 0 0 1 9 0v2.5M6.5 10.5h11a1.5 1.5 0 0 1 1.5 1.5v6.5a1.5 1.5 0 0 1-1.5 1.5h-11A1.5 1.5 0 0 1 5 18.5V12a1.5 1.5 0 0 1 1.5-1.5z' : 'M12 8v5M12 16.5h.01M10.3 4.2L3.2 17a2 2 0 0 0 1.7 3h14.2a2 2 0 0 0 1.7-3L13.7 4.2a2 2 0 0 0-3.4 0z', 20)}</span>
        <div class="text">
          {#if s.state === 'locked'}
            <span class="label">Saved passwords are locked</span>
            <span class="hint">
              They were saved on another computer or by another user account. The key that unlocks them is kept by the
              operating system where they were saved, so Veyra cannot read them here. They stay untouched; passwords you
              save from now on are kept separately.
            </span>
          {:else if s.state === 'keystore'}
            <span class="label">Saved passwords can't be unlocked right now</span>
            <span class="hint">
              The operating system's keystore (the macOS Keychain or Windows' protected storage) didn't hand Veyra the
              key that unlocks them. Nothing was deleted. Restart Veyra to try again.
            </span>
          {:else}
            <span class="label">Saved passwords cannot be opened</span>
            <span class="hint">
              The password database could not be opened; it may be damaged or in use. Restarting Veyra often helps.
              System › Data checks and backups can check it and restore a backup.
            </span>
          {/if}
        </div>
      </div>
    </div>
  {/if}

  {#if show('passwords-offer') || show('passwords-reauth') || show('passwords-generator')}
    <div class="card">
      {#if show('passwords-offer')}
        <div class="row" id="passwords-offer">
          <div class="text">
            <label class="label" for="pw-offer">Offer to save passwords</label>
            <span class="hint">After you sign in to a site, Veyra asks whether to save the password. Never in private windows.</span>
          </div>
          <Switch id="pw-offer" checked={s.offerToSave} onchange={(e) => setSettings({ offerToSave: e.currentTarget.checked })} />
        </div>
      {/if}
      {#if show('passwords-reauth') && s.reauth !== 'none'}
        <div class="row" id="passwords-reauth">
          <div class="text">
            <span class="label" id="pw-grace-label">Ask again after</span>
            <span class="hint">
              {s.reauth === 'mac' ? 'Touch ID or your Mac password' : 'Windows Hello or your Windows password'} confirms it's you
              before a password is shown, copied, changed or exported. One confirmation counts this long{s.reauth === 'mac'
                ? ', until the screen locks or the Mac sleeps'
                : ''}.
            </span>
          </div>
          <Segmented
            name="pw-grace"
            labelledby="pw-grace-label"
            options={GRACE_OPTIONS}
            value={s.reauthGraceMinutes}
            onchange={(v) => setSettings({ reauthGraceMinutes: v })}
          />
        </div>
      {/if}
      {#if show('passwords-generator')}
        <div class="row" id="passwords-generator">
          <div class="text">
            <label class="label" for="pw-length">Length of suggested passwords</label>
            <span class="hint">Veyra suggests a strong password when a site asks you to choose one.</span>
          </div>
          <div class="range">
            <Slider
              id="pw-length"
              min={GEN_MIN}
              max={GEN_MAX}
              value={length}
              valuetext="{length} characters"
              oninput={(e) => (liveLength = e.currentTarget.valueAsNumber)}
              onchange={(e) => setSettings({ generatorLength: e.currentTarget.valueAsNumber })}
            />
            <output for="pw-length">{length}</output>
          </div>
        </div>
        <div class="row">
          <div class="text">
            <label class="label" for="pw-symbols">Include symbols</label>
            <span class="hint">Such as ! # % +. Turn off for sites that only accept letters and digits.</span>
          </div>
          <Switch id="pw-symbols" checked={s.generatorSymbols} onchange={(e) => setSettings({ generatorSymbols: e.currentTarget.checked })} />
        </div>
      {/if}
    </div>
  {/if}

  {#if s.state === 'ok'}
    {#if show('passwords-health') && listState === 'ok' && entries.length > 0}
      <h3 id="passwords-health">Password health</h3>
      <div class="card">
        {#if health.weak || health.reused}
          <div class="health">
            <button class="tile-button" type="button" aria-pressed={filter === 'weak'} disabled={!health.weak} onclick={() => setFilter('weak')}>
              <span class="count" class:warn={health.weak > 0}>{health.weak}</span>
              <span class="label">Weak</span>
              <span class="hint">Easy to guess</span>
            </button>
            <button class="tile-button" type="button" aria-pressed={filter === 'reused'} disabled={!health.reused} onclick={() => setFilter('reused')}>
              <span class="count" class:warn={health.reused > 0}>{health.reused}</span>
              <span class="label">Reused</span>
              <span class="hint">Used for more than one site or account</span>
            </button>
          </div>
        {:else}
          <div class="row">
            <span class="tile ok">{@render icon('M5 12.5l4.5 4.5L19 7.5', 18)}</span>
            <div class="text">
              <span class="label">No weak or reused passwords</span>
              <span class="hint">Checked on this device; nothing is sent anywhere.</span>
            </div>
          </div>
        {/if}
      </div>
    {/if}

    {#if show('passwords-list')}
      <h3 id="passwords-list">Saved passwords{entries.length ? ` (${entries.length})` : ''}</h3>
      <div class="card" bind:this={listCard}>
        <div class="row toolbar">
          <label class="search field">
            {@render icon('M11 4.5a6.5 6.5 0 1 0 0 13a6.5 6.5 0 0 0 0-13zM15.8 15.8L20 20', 15)}
            <input
              type="search"
              bind:value={query}
              placeholder="Search passwords"
              aria-label="Search saved passwords"
              maxlength="256"
              spellcheck="false"
              autocomplete="off"
              onkeydown={(e) => e.key === 'Escape' && query && (e.preventDefault(), (query = ''))}
            />
          </label>
          <button class="button" type="button" onclick={add}>Add password</button>
        </div>
        {#if filter !== 'all'}
          <div class="row filter" role="status">
            <span class="hint">Showing {filter === 'weak' ? 'weak' : 'reused'} passwords only</span>
            <button class="link-button" type="button" onclick={() => (filter = 'all')}>Show all</button>
          </div>
        {/if}
        {#if listState === 'loading'}
          <div class="row"><StatePanel compact kind="loading" /></div>
        {:else if listState === 'failed'}
          <div class="row"><StatePanel compact kind="error" title="Saved passwords could not be loaded." action={{ label: 'Try again', run: loadList }} /></div>
        {:else if entries.length === 0}
          <div class="row">
            <StatePanel
              glyph={KEY}
              title="No saved passwords yet"
              text="Veyra offers to save a password when you sign in to a site. You can also add one or import a file."
            />
          </div>
        {:else if groups.length === 0}
          <div class="row"><StatePanel compact title={query.trim() ? `No passwords match “${query.trim()}”` : 'No passwords to show'} /></div>
        {:else}
          <ul class="sites rows" aria-label="Saved passwords by site">
            {#each groups as g (g.host)}
              <li>
                {#each g.entries as e, i (e.id)}
                  <button class="entry" type="button" data-id={e.id} onclick={() => openDetail(e.id)}>
                    {#if i === 0}
                      <span class="avatar mono-{hueBucket(g.host)}" aria-hidden="true">{monogram(e.origin, g.host)}</span>
                    {:else}
                      <span class="avatar spacer" aria-hidden="true"></span>
                    {/if}
                    <span class="text">
                      {#if i === 0}<span class="host">{g.host}</span>{/if}
                      <span class="user" class:none={!e.username}>{e.username || 'No username'}</span>
                    </span>
                    {#if e.weak}<span class="badge warn">Weak</span>{/if}
                    {#if e.reused}<span class="badge warn">Reused</span>{/if}
                    <span class="sr-only">{i > 0 ? `on ${g.host}` : ''}</span>
                    {@render icon('M9 5l7 7l-7 7', 14)}
                  </button>
                {/each}
              </li>
            {/each}
          </ul>
        {/if}
      </div>
    {/if}

    {#if show('passwords-never')}
      <h3 id="passwords-never">Never saved</h3>
      <div class="card">
        <div class="row column">
          <div class="text">
            <span class="hint">Sites where you chose “Never” when Veyra offered to save a password. Remove one to be asked again.</span>
          </div>
          {#if never.length}
            <ul class="list">
              {#each never as origin (origin)}
                <li>
                  <span class="origin">{origin.replace(/^https:\/\//, '')}</span>
                  <button class="link-button" type="button" aria-label="Offer to save passwords on {origin} again" onclick={() => removeNever(origin)}>Remove</button>
                </li>
              {/each}
            </ul>
          {:else}
            <p class="hint">None.</p>
          {/if}
        </div>
      </div>
    {/if}

    {#if show('passwords-import') || show('passwords-export')}
      <h3>Import and export</h3>
      <div class="card">
        {#if show('passwords-import')}
          <div class="row" id="passwords-import-guide">
            <div class="text">
              <span class="label">Import from another browser</span>
              <span class="hint">Step by step for Chrome, Edge and Firefox: export a CSV file there, then choose it here.</span>
            </div>
            <button class="button" type="button" disabled={importing} onclick={openGuide}>Show how…</button>
          </div>
          <div class="row" id="passwords-import">
            <div class="text">
              <span class="label">Import passwords</span>
              <span class="hint">From a CSV file exported by Chrome, Edge, Firefox, Bitwarden, 1Password or Safari. Passwords you already saved are kept.</span>
              {#if importNote}<span class="hint" role="status">{importNote}</span>{/if}
            </div>
            <button class="button" type="button" disabled={importing} onclick={runImport}>Import…</button>
          </div>
        {/if}
        {#if show('passwords-export')}
          <div class="row" id="passwords-export">
            <div class="text">
              <span class="label">Export passwords</span>
              <span class="hint">Saves every password to a CSV file, in plain text.</span>
            </div>
            <button class="button" type="button" disabled={!entries.length} onclick={askExport}>Export…</button>
          </div>
        {/if}
      </div>
    {/if}
  {/if}
{/if}

{#if Add && adding}
  <Add onclose={onAdded} />
{/if}
{#if Export && exporting}
  <Export count={entries.length} onclose={onExportClose} />
{/if}
{#if Guide && guiding}
  <Guide onclose={onGuideClose} />
{/if}

<style>
  /* Only what settings.css has no shared style for: the generator slider, health tiles and the site list. */
  .range {
    display: flex;
    flex: none;
    align-items: center;
    gap: var(--space-3);
    width: 220px;
  }
  output {
    width: 28px;
    color: var(--text-secondary);
    font-size: var(--text-sm);
    font-variant-numeric: tabular-nums;
    text-align: right;
  }
  .tile {
    display: grid;
    flex: none;
    place-items: center;
    width: 36px;
    height: 36px;
    border-radius: var(--st-radius-inner);
    background: var(--st-inset);
    color: var(--text-secondary);
  }
  .tile.ok {
    color: var(--accent);
  }
  .locked {
    align-items: flex-start;
  }

  .health {
    display: grid;
    grid-template-columns: 1fr 1fr;
  }
  .tile-button {
    display: grid;
    justify-items: start;
    gap: 2px;
    padding: var(--space-4) var(--st-pad);
    border: 0;
    background: transparent;
    text-align: left;
    cursor: pointer;
    transition: background-color var(--motion-micro) var(--ease-standard);
  }
  .tile-button + .tile-button {
    box-shadow: inset var(--border-w) 0 0 var(--border);
  }
  .tile-button:hover:not(:disabled) {
    background: var(--surface-hover);
    transition-duration: var(--motion-instant);
  }
  .tile-button[aria-pressed='true'] {
    background: var(--accent-soft);
  }
  .tile-button:focus-visible {
    outline-offset: -2px;
  }
  .tile-button:disabled {
    cursor: default;
  }
  .count {
    font-size: var(--text-2xl);
    font-weight: var(--weight-semibold);
    font-variant-numeric: tabular-nums;
    line-height: 1.1;
  }

  .toolbar {
    gap: var(--space-3);
    min-height: 56px;
  }
  /* The kit's .field: a quiet well at rest, a sheet with the focus halo while typing. */
  .search {
    display: flex;
    flex: 1;
    align-items: center;
    gap: var(--space-2);
    background-color: var(--surface-hover);
    color: var(--text-secondary);
  }
  .search:focus-within {
    background-color: var(--surface);
  }
  .search input {
    flex: 1;
    min-width: 0;
    border: 0;
    outline: none;
    background: transparent;
    color: var(--text-primary);
  }
  .filter {
    justify-content: space-between;
    min-height: 40px;
    padding-block: var(--space-2);
  }

  .sites {
    margin: 0;
    padding: 0;
    list-style: none;
  }
  .entry {
    display: flex;
    align-items: center;
    gap: var(--space-3);
    width: 100%;
    min-height: 48px;
    padding: var(--space-2) var(--st-pad);
    border: 0;
    background: transparent;
    color: var(--text-primary);
    font: inherit;
    text-align: left;
    cursor: pointer;
    transition: background-color var(--motion-micro) var(--ease-standard);
  }
  .entry:hover {
    background: var(--surface-hover);
  }
  .entry:focus-visible {
    outline-offset: -2px;
  }
  .entry > .icon {
    color: var(--text-disabled);
  }
  .avatar {
    display: grid;
    flex: none;
    place-items: center;
    width: 28px;
    height: 28px;
    border-radius: var(--radius-md);
    font-size: var(--text-sm);
    font-weight: var(--weight-semibold);
  }
  .avatar.spacer {
    height: 0;
  }
  .host,
  .user {
    overflow: hidden;
    text-overflow: ellipsis;
    white-space: nowrap;
  }
  .host {
    font-weight: var(--weight-medium);
  }
  .user {
    color: var(--text-secondary);
    font-size: var(--text-sm);
  }
  .user.none {
    font-style: italic;
  }
  .badge.warn {
    background: color-mix(in oklab, var(--warning) 14%, transparent);
    color: var(--warning);
  }
  .origin {
    overflow: hidden;
    text-overflow: ellipsis;
    white-space: nowrap;
  }
  .mono-0 { background: var(--mono-0-bg); color: var(--mono-0-fg); }
  .mono-1 { background: var(--mono-1-bg); color: var(--mono-1-fg); }
  .mono-2 { background: var(--mono-2-bg); color: var(--mono-2-fg); }
  .mono-3 { background: var(--mono-3-bg); color: var(--mono-3-fg); }
  .mono-4 { background: var(--mono-4-bg); color: var(--mono-4-fg); }
  .mono-5 { background: var(--mono-5-bg); color: var(--mono-5-fg); }

  @media (max-width: 760px) {
    .health {
      grid-template-columns: 1fr;
    }
    .tile-button + .tile-button {
      border-top: var(--border-w) solid var(--border);
      border-left: 0;
    }
  }
</style>
