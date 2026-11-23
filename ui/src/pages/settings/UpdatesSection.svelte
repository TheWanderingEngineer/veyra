<script lang="ts">
  // The Updates section of veyra://settings/ (UPD-001, UPD-006, UPD-008): status, staged or available release with
  // its notes, restart, check now, channel, automatic checks and the update server. Lazily loaded by Settings.svelte,
  // which owns the <section> and its heading; update.changed arrives through onPageEvent. Data layer: ./updateApi.ts.
  import { onMount } from 'svelte';
  import { onPageEvent } from './api';
  import { FEED_MAX, feedUrlProblem, parseStatus, reason, updates, type Channel, type OffReason, type UpdateStatus } from './updateApi';
  import StatePanel from '../../components/feedback/StatePanel.svelte';

  let { say }: { say: (message: string, error?: boolean) => void } = $props();

  // Why updates are off, in the page's words (the browser's `message` is the fallback for reasons added later).
  const OFF: Record<Exclude<OffReason, ''>, { title: string; hint: string }> = {
    'no-feed': {
      title: 'Update server not configured',
      hint: 'Enter the address of an update server below to turn updates on.',
    },
    'not-installed': {
      title: 'Updates are off in development builds',
      hint: 'This copy of Veyra runs from a build folder instead of an installed copy, so it does not update itself.',
    },
    'no-key': {
      title: 'This build has no update signing key, so updates are off',
      hint: 'Veyra only installs updates signed with its key, and this build was made without one.',
    },
    unsupported: {
      title: 'Automatic updates are not available on this platform yet',
      hint: 'Install new versions of Veyra manually for now.',
    },
  };
  const FALLBACK: Record<UpdateStatus['state'], string> = {
    off: 'Updates are off',
    idle: 'Veyra is up to date',
    checking: 'Checking for updates…',
    downloading: 'Downloading the update…',
    verifying: 'Verifying the update…',
    ready: 'An update is ready',
    error: 'The last check for updates failed',
  };
  /** Release notes longer than this start collapsed. */
  const LONG_NOTES = 400;

  let s = $state.raw<UpdateStatus | null>(null);
  let failed = $state(false);
  let draft: string | null = $state(null); // Update server field while edited; null shows the saved value.
  let feedError = $state('');
  let notesOpen = $state(false);
  let restarting = $state(false);

  async function load(): Promise<void> {
    try {
      s = await updates.get();
      failed = false;
    } catch {
      failed = s === null;
    }
  }

  onMount(() => {
    void load();
    return onPageEvent((e) => {
      if (e.event !== 'update.changed') return;
      try {
        s = parseStatus(e.data);
      } catch {
        /* Malformed event: keep the current state. */
      }
    });
  });

  const busy = $derived(s?.state === 'checking' || s?.state === 'downloading' || s?.state === 'verifying');
  // Progress normally arrives as update.changed; poll as a fallback while a check or download runs.
  $effect(() => {
    if (!busy) return;
    const t = setInterval(() => void load(), 2000);
    return () => clearInterval(t);
  });

  async function check(): Promise<void> {
    try {
      s = await updates.check();
    } catch (e) {
      say(reason(e), true);
      void load();
    }
  }

  async function restart(): Promise<void> {
    restarting = true;
    try {
      await updates.restart();
      say('Restarting Veyra…');
    } catch (e) {
      restarting = false;
      say(`Could not restart: ${reason(e)}`, true);
      void load();
    }
  }

  /** Runs a settings change; `revert` puts a control the user changed back (Svelte would not touch it). */
  async function change(run: () => Promise<UpdateStatus>, failure: string, revert: () => void): Promise<void> {
    try {
      s = await run();
    } catch (e) {
      revert();
      say(`${failure}: ${reason(e)}`, true);
      void load();
    }
  }

  function setChannel(select: HTMLSelectElement): void {
    void change(() => updates.setChannel(select.value as Channel), 'Could not change the channel', () => (select.value = s?.channel ?? 'stable'));
  }

  function setAutoCheck(input: HTMLInputElement): void {
    void change(() => updates.setAutoCheck(input.checked), 'Could not change the setting', () => (input.checked = !input.checked));
  }

  async function saveFeed(url: string): Promise<void> {
    feedError = feedUrlProblem(url);
    if (feedError) return;
    try {
      s = await updates.setFeedUrl(url);
      draft = null;
      say(url ? 'Update server saved' : 'Update server cleared');
    } catch (e) {
      feedError = reason(e);
    }
  }

  function onFeedSubmit(e: SubmitEvent): void {
    e.preventDefault();
    void saveFeed((draft ?? s?.feedUrl ?? '').trim());
  }

  function when(ms: number): string {
    if (!ms) return 'Never';
    const d = Date.now() - ms;
    if (d >= 0 && d < 60_000) return 'Just now';
    if (d >= 0 && d < 3_600_000) return `${Math.floor(d / 60_000)} min ago`;
    if (d >= 0 && d < 86_400_000) return `${Math.floor(d / 3_600_000)} h ago`;
    return new Date(ms).toLocaleString();
  }

  const published = (iso: string) => (iso ? ` · Published ${new Date(iso).toLocaleDateString()}` : '');
</script>

{#if !s}
  <div class="card">
    <div class="row">
      {#if failed}
        <StatePanel compact kind="error" title="Updates are not available in this build." />
      {:else}
        <StatePanel compact kind="loading" />
      {/if}
    </div>
  </div>
{:else}
  {@const st = s}
  {@const off = st.state === 'off' ? OFF[st.off as Exclude<OffReason, ''>] : undefined}
  {@const release = st.ready ?? st.available}
  {@const feedValue = draft ?? st.feedUrl}
  <div class="card">
    <div class="row" id="updates-status">
      <div class="text">
        <!-- Announced on every state change; the download percent stays outside so it is not read out repeatedly. -->
        <span class="label" class:warning={st.state === 'off' || st.state === 'error'} aria-live="polite">
          {st.state === 'off' ? (off?.title ?? (st.message || FALLBACK.off)) : st.message || FALLBACK[st.state]}
        </span>
        {#if st.state === 'off'}
          <span class="hint">{off ? off.hint : ''}</span>
        {:else if st.state === 'downloading'}
          <span class="hint">{Math.round(st.progress * 100)} %{release ? ` of version ${release.version}` : ''}</span>
          <progress max="1" value={st.progress} aria-label="Download progress"></progress>
        {:else if st.state === 'error' && st.error}
          <span class="hint error">{st.error}</span>
        {:else if st.state === 'ready' && st.ready}
          <span class="hint">Version {st.ready.version} is installed when Veyra restarts.</span>
        {/if}
      </div>
      {#if st.ready}
        <button class="button primary" class:critical={st.ready.critical} type="button" disabled={restarting} onclick={restart}>Restart to update</button>
      {/if}
    </div>

    {#if release}
      {@const long = release.notes.length > LONG_NOTES || release.notes.split('\n').length > 8}
      <div class="row column">
        <div class="text">
          <span class="label">
            Veyra {release.version}
            {#if release.critical}<span class="badge critical">Security update</span>{/if}
          </span>
          <span class="hint">{st.ready ? 'Ready to install' : 'Available'}{published(release.published)}</span>
          {#if release.critical}
            <span class="hint warning">This update fixes security issues. Restart Veyra soon to install it.</span>
          {/if}
        </div>
        {#if release.notes}
          <div id="update-notes" class="notes" class:collapsed={long && !notesOpen}>{release.notes}</div>
          {#if long}
            <button class="link-button" type="button" aria-expanded={notesOpen} aria-controls="update-notes" onclick={() => (notesOpen = !notesOpen)}>
              {notesOpen ? 'Show less' : 'Show all release notes'}
            </button>
          {/if}
        {/if}
      </div>
    {/if}

    <div class="row">
      <div class="text">
        <span class="label">Veyra {st.version}</span>
        <span class="hint">Last checked: {when(st.lastCheck)}</span>
      </div>
      <button class="button" type="button" disabled={busy || st.state === 'off'} onclick={check}>Check now</button>
    </div>
  </div>

  <h3>Update settings</h3>
  <div class="card">
    <div class="row">
      <div class="text">
        <label class="label" for="update-channel">Channel</label>
        <span class="hint">Dev gets new builds first and may be less stable. Switching back to Stable does not downgrade: you keep your version until Stable has a newer one.</span>
      </div>
      <select id="update-channel" onchange={(e) => setChannel(e.currentTarget)}>
        <option value="stable" selected={st.channel === 'stable'}>Stable</option>
        <option value="dev" selected={st.channel === 'dev'}>Dev</option>
      </select>
    </div>
    <div class="row">
      <div class="text">
        <label class="label" for="update-auto">Check for updates automatically</label>
        <span class="hint">About every 6 hours. A new version downloads in the background and is installed when Veyra restarts.</span>
      </div>
      <input id="update-auto" class="switch" type="checkbox" role="switch" checked={st.autoCheck} onchange={(e) => setAutoCheck(e.currentTarget)} />
    </div>
    <form class="row column" novalidate onsubmit={onFeedSubmit}>
      <div class="text">
        <label class="label" for="update-feed">Update server</label>
        <span class="hint" id="update-feed-hint">
          {#if st.feedLocked}
            Set on the command line (--veyra-update-feed), so it cannot be changed here.
          {:else}
            Veyra asks only this server for new versions, without cookies. Clear it to turn updates off.
          {/if}
        </span>
      </div>
      <div class="add">
        <input
          id="update-feed"
          type="url"
          value={feedValue}
          readonly={st.feedLocked}
          maxlength={FEED_MAX}
          placeholder="https://updates.example.org/veyra"
          spellcheck="false"
          autocomplete="off"
          aria-describedby={feedError ? 'update-feed-hint update-feed-error' : 'update-feed-hint'}
          aria-invalid={feedError ? 'true' : undefined}
          oninput={(e) => {
            draft = e.currentTarget.value;
            feedError = '';
          }}
        />
        {#if !st.feedLocked}
          <button class="button" type="submit" disabled={feedValue.trim() === st.feedUrl}>Save</button>
          <button class="button" type="button" disabled={!st.feedUrl && !feedValue} onclick={() => saveFeed('')}>Clear</button>
        {/if}
      </div>
      {#if feedError}<p class="hint error" id="update-feed-error" role="alert">{feedError}</p>{/if}
    </form>
  </div>
{/if}

<style>
  /* Mirrors the card/row/switch styles of Settings.svelte (scoped there). */
  h3 {
    margin: var(--space-4) 0 var(--space-2);
    font-size: var(--text-sm);
    font-weight: var(--weight-semibold);
    color: var(--text-secondary);
  }
  .card {
    border-radius: var(--radius-lg);
    background: var(--surface);
    box-shadow: inset 0 0 0 var(--border-w) var(--border);
    overflow: hidden;
  }
  .row {
    display: flex;
    align-items: center;
    gap: var(--space-4);
    min-height: 52px;
    margin: 0;
    padding: var(--space-3) var(--space-4);
    scroll-margin-top: 76px;
  }
  .row + .row {
    border-top: var(--border-w) solid var(--border);
  }
  .row.column {
    flex-direction: column;
    align-items: stretch;
    gap: var(--space-3);
  }
  .text {
    display: flex;
    flex: 1;
    flex-direction: column;
    gap: 2px;
    min-width: 0;
  }
  .label {
    font-weight: var(--weight-medium);
  }
  .warning,
  .hint.error {
    color: var(--warning);
  }
  .badge {
    display: inline-block;
    margin-left: var(--space-1);
    padding: 0 6px;
    border-radius: var(--radius-full);
    background: var(--surface-hover);
    color: var(--text-secondary);
    font-size: var(--text-xs);
    font-weight: var(--weight-medium);
    vertical-align: 1px;
  }
  .badge.critical {
    background: color-mix(in oklab, var(--warning) 16%, transparent);
    color: var(--warning);
    font-weight: var(--weight-semibold);
  }
  progress {
    width: 100%;
    height: 6px;
    margin-top: var(--space-1);
    accent-color: var(--accent);
  }
  .notes {
    margin: 0;
    padding: var(--space-2) var(--space-3);
    border-radius: var(--radius-md);
    background: var(--surface-hover);
    font-size: var(--text-sm);
    white-space: pre-wrap;
    overflow-wrap: anywhere;
  }
  .notes.collapsed {
    max-height: 9.5em;
    overflow: hidden;
    mask-image: linear-gradient(to bottom, #000 60%, transparent);
  }
  .link-button {
    align-self: flex-start;
    padding: 2px var(--space-1);
    border: 0;
    border-radius: var(--radius-sm);
    background: none;
    color: var(--accent);
    font-size: var(--text-sm);
  }
  .link-button:hover {
    text-decoration: underline;
  }
  .button.primary {
    border-color: transparent;
    background: var(--accent);
    color: var(--accent-text);
  }
  .button.primary.critical {
    background: var(--warning);
    color: var(--surface);
  }
  .button.primary:hover:not(:disabled) {
    background: color-mix(in oklab, var(--accent) 88%, var(--text-primary));
  }
  .button.primary.critical:hover:not(:disabled) {
    background: color-mix(in oklab, var(--warning) 88%, var(--text-primary));
  }
  .button.primary:disabled {
    opacity: 0.5;
  }
  select,
  .add input {
    height: var(--control-h);
    padding: 0 var(--space-3);
    border: var(--border-w) solid var(--border-strong);
    border-radius: var(--radius-md);
    background: var(--surface);
  }
  select {
    min-width: 180px;
  }
  .add {
    display: flex;
    gap: var(--space-2);
  }
  .add input {
    flex: 1;
    min-width: 0;
  }
  .add input[readonly] {
    background: var(--surface-hover);
    color: var(--text-secondary);
  }
  .add input[aria-invalid='true'] {
    border-color: var(--warning);
  }
  .switch {
    appearance: none;
    position: relative;
    flex: none;
    width: 36px;
    height: 20px;
    margin: 0;
    border-radius: var(--radius-full);
    background: var(--border-strong);
    transition: background-color var(--motion-micro) var(--ease-standard);
  }
  .switch::after {
    content: '';
    position: absolute;
    top: 2px;
    left: 2px;
    width: 16px;
    height: 16px;
    border-radius: 50%;
    background: var(--surface);
    box-shadow: 0 1px 2px rgb(0 0 0 / 0.25);
    transition: transform var(--motion-standard) var(--ease-standard);
  }
  .switch:checked {
    background: var(--accent);
  }
  .switch:checked::after {
    transform: translateX(16px);
  }
  @media (forced-colors: active) {
    .button.primary,
    .badge.critical {
      border: 1px solid ButtonText;
    }
  }
  @media (max-width: 760px) {
    .row:not(.column) {
      flex-wrap: wrap;
    }
  }
</style>
