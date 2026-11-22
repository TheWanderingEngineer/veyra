<script lang="ts">
  // The Shields section of veyra://settings/ (SHLD-001..SHLD-005, PRIV-012, PRIV-013): global level, tracking
  // parameters, GPC, filter lists, site lists and import/export. Lazily loaded by Settings.svelte, which owns the
  // <section> and its heading; events arrive through onPageEvent. Data layer: ./shieldsApi.ts.
  import { onMount } from 'svelte';
  import { onPageEvent } from './api';
  import { parseSettings, shields, type Level, type ShieldsSettings, type Toggle } from './shieldsApi';

  const LEVELS: { id: Level; label: string; hint: string }[] = [
    { id: 'off', label: 'Off', hint: 'Nothing is blocked.' },
    {
      id: 'standard',
      label: 'Standard',
      hint: 'Blocks ads, trackers and cookie banners; avoids rules that often break sites (third-party requests only).',
    },
    { id: 'aggressive', label: 'Aggressive', hint: 'Also blocks first-party trackers and annoyances (may break some sites).' },
  ];
  const TOGGLES: { key: Toggle; label: string; hint: string }[] = [
    { key: 'stripTrackingParams', label: 'Remove tracking parameters from links', hint: 'For example utm_source and fbclid.' },
    { key: 'gpc', label: 'Send Global Privacy Control signal', hint: 'Tells websites not to sell or share your data.' },
    { key: 'autoUpdate', label: 'Update filter lists automatically', hint: 'Applies to every profile.' },
  ];
  const SITE_LISTS = [
    { id: 'allow', title: 'Sites with Shields off', hint: 'Nothing is blocked on these sites.', add: 'Turn off for site' },
    { id: 'block', title: 'Always blocked', hint: 'Requests to these hosts and their subdomains are always blocked.', add: 'Block host' },
  ] as const;

  let s: ShieldsSettings | null = $state.raw(null);
  let failed = $state(false);
  let status = $state('');
  let statusIsError = $state(false);
  let drafts = $state({ allow: '', block: '' });
  let rejected = $state({ allow: [] as string[], block: [] as string[] });
  let exported = $state('');
  let importText = $state('');
  let exportField: HTMLTextAreaElement | undefined = $state();

  const message = (e: unknown) => (e instanceof Error ? e.message : String(e));
  let statusTimer: ReturnType<typeof setTimeout> | undefined;
  function say(text: string, error = false): void {
    status = text;
    statusIsError = error;
    clearTimeout(statusTimer);
    statusTimer = setTimeout(() => (status = ''), error ? 8000 : 4000);
  }

  async function load(): Promise<void> {
    try {
      s = await shields.get();
      failed = false;
    } catch {
      failed = s === null;
    }
  }

  /**
   * Runs a change that replies with the new settings; shows `error` on failure. `revert` puts a control the user
   * changed back (its value did not change in the state, so Svelte would not touch it).
   */
  async function apply(change: () => Promise<ShieldsSettings>, error: string, revert?: () => void): Promise<void> {
    try {
      s = await change();
    } catch (e) {
      revert?.();
      say(`${error}: ${message(e)}`, true);
      void load();
    }
  }

  function toggle(input: HTMLInputElement, change: (on: boolean) => Promise<ShieldsSettings>, error: string): void {
    void apply(() => change(input.checked), error, () => (input.checked = !input.checked));
  }

  function setLevel(level: Level): void {
    void apply(() => shields.setLevel(level), 'Could not change the level', () => {
      for (const r of document.querySelectorAll<HTMLInputElement>('input[name="shields-level"]')) r.checked = r.value === s?.level;
    });
  }

  onMount(() => {
    void load();
    return onPageEvent((e) => {
      if (e.event !== 'shields.settingsChanged') return;
      try {
        s = parseSettings(e.data);
      } catch {
        /* Malformed event: keep the current state. */
      }
    });
  });

  // Progress normally arrives as shields.settingsChanged; poll as a fallback while an update runs.
  $effect(() => {
    if (!s?.updating) return;
    const t = setInterval(() => void load(), 3000);
    return () => clearInterval(t);
  });

  async function updateNow(): Promise<void> {
    try {
      await shields.updateLists();
      if (s) s = { ...s, updating: true };
    } catch (e) {
      say(`Could not start the update: ${message(e)}`, true);
    }
  }

  const listOf = (id: 'allow' | 'block') => (s ? (id === 'allow' ? s.allowlist : s.blocklist) : []);

  async function saveSiteList(id: 'allow' | 'block', entries: string[]): Promise<boolean> {
    try {
      const r = await shields.setSiteList(id, entries);
      s = r.settings;
      rejected[id] = r.rejected;
      return true;
    } catch (e) {
      say(`Could not save the list: ${message(e)}`, true);
      return false;
    }
  }

  async function addHost(e: SubmitEvent, id: 'allow' | 'block'): Promise<void> {
    e.preventDefault();
    const entries = drafts[id]
      .split(/[\s,]+/)
      .map((h) => h.trim().toLowerCase())
      .filter(Boolean);
    const current = listOf(id);
    const added = entries.filter((h) => !current.includes(h));
    if (added.length === 0) {
      drafts[id] = '';
      return;
    }
    // Keep only the rejected entries in the field, so they can be corrected.
    if (await saveSiteList(id, [...current, ...added])) drafts[id] = rejected[id].join(' ');
  }

  async function doExport(): Promise<void> {
    try {
      exported = await shields.exportText();
    } catch (e) {
      say(`Could not export: ${message(e)}`, true);
    }
  }

  async function copy(): Promise<void> {
    try {
      await navigator.clipboard.writeText(exported);
      say('Copied to the clipboard');
    } catch {
      exportField?.focus();
      exportField?.select();
      say('Press Ctrl+C to copy the selected text');
    }
  }

  async function doImport(e: SubmitEvent): Promise<void> {
    e.preventDefault();
    try {
      const r = await shields.importText(importText);
      s = r.settings;
      importText = '';
      const { allow, block, sites } = r.imported;
      say(`Imported ${allow} sites with Shields off, ${block} blocked hosts and ${sites} site levels`);
    } catch (err) {
      say(`Could not import: ${message(err)}`, true);
    }
  }

  function when(ms: number): string {
    if (!ms) return 'never';
    const d = Date.now() - ms;
    if (d < 0) return new Date(ms).toLocaleDateString();
    if (d < 60_000) return 'just now';
    if (d < 3_600_000) return `${Math.floor(d / 60_000)} min ago`;
    if (d < 86_400_000) return `${Math.floor(d / 3_600_000)} h ago`;
    return new Date(ms).toLocaleDateString();
  }
</script>

{#if !s}
  <div class="card">
    <div class="row"><p class="hint">{failed ? 'Shields are not available in this build.' : 'Loading…'}</p></div>
  </div>
{:else}
  {@const st = s}
  <div class="card">
    <div class="row column" id="shields-level">
      <fieldset>
        <legend>Blocking level</legend>
        {#each LEVELS as l (l.id)}
          <label class="choice">
            <input type="radio" name="shields-level" value={l.id} checked={st.level === l.id} onchange={() => setLevel(l.id)} />
            <span class="text">
              <span class="label">{l.label}</span>
              <span class="hint">{l.hint}</span>
            </span>
          </label>
        {/each}
      </fieldset>
      <p class="hint">Private windows always use at least Standard.</p>
    </div>
    {#each TOGGLES as t (t.key)}
      <div class="row">
        <div class="text">
          <label class="label" for="sh-{t.key}">{t.label}</label>
          <span class="hint">{t.hint}</span>
        </div>
        <input
          id="sh-{t.key}"
          class="switch"
          type="checkbox"
          role="switch"
          checked={st[t.key]}
          onchange={(e) => toggle(e.currentTarget, (on) => shields.setToggle(t.key, on), 'Could not change the setting')}
        />
      </div>
    {/each}
  </div>

  <h3 id="shields-lists">Filter lists</h3>
  <div class="card">
    {#each st.lists as l (l.id)}
      <div class="row">
        <div class="text">
          <span class="label">
            <label for="sh-list-{l.id}">{l.name}</label>
            {#if l.level === 'aggressive'}<span class="badge">Aggressive</span>{/if}
          </span>
          <span class="hint">
            {#if l.status === 'updating'}
              Updating…
            {:else if l.source === 'bundled'}
              Bundled snapshot{l.updated ? ` from ${new Date(l.updated).toLocaleDateString()}` : ''}
            {:else}
              Updated {when(l.updated)}
            {/if}
            {#if l.license}· {l.license}{/if}
          </span>
          {#if l.status === 'error' && l.error}<span class="hint error">Last update failed: {l.error}</span>{/if}
        </div>
        <input
          id="sh-list-{l.id}"
          class="switch"
          type="checkbox"
          role="switch"
          checked={l.enabled}
          onchange={(e) => toggle(e.currentTarget, (on) => shields.setList(l.id, on), `Could not change ${l.name}`)}
        />
      </div>
    {:else}
      <div class="row"><p class="hint">No filter lists.</p></div>
    {/each}
    <div class="row">
      <div class="text">
        <span class="hint">{st.updating ? 'Checking for updates…' : `Last checked: ${when(st.lastCheck)}`}</span>
      </div>
      <button class="button" type="button" disabled={st.updating} onclick={updateNow}>Update now</button>
    </div>
  </div>

  <h3 id="shields-sites">Sites</h3>
  <div class="card">
    {#each SITE_LISTS as sl (sl.id)}
      {@const hosts = sl.id === 'allow' ? st.allowlist : st.blocklist}
      <div class="row column">
        <div class="text">
          <span class="label">{sl.title}</span>
          <span class="hint">{sl.hint}</span>
        </div>
        {#if hosts.length > 0}
          <ul class="list">
            {#each hosts as host (host)}
              <li>
                <span class="mono">{host}</span>
                <button class="link-button" type="button" aria-label="Remove {host} from {sl.title}" onclick={() => saveSiteList(sl.id, hosts.filter((h) => h !== host))}>Remove</button>
              </li>
            {/each}
          </ul>
        {/if}
        <form class="add" onsubmit={(e) => addHost(e, sl.id)}>
          <input type="text" bind:value={drafts[sl.id]} placeholder="example.com" aria-label="{sl.title}: host to add" spellcheck="false" autocomplete="off" />
          <button class="button" type="submit" disabled={!drafts[sl.id].trim()}>{sl.add}</button>
        </form>
        {#if rejected[sl.id].length > 0}
          <p class="hint error" role="alert">Not a host name: {rejected[sl.id].join(', ')}</p>
        {/if}
      </div>
    {/each}
    <div class="row column">
      <div class="text">
        <span class="label">Sites with their own level</span>
        <span class="hint">Set from the Shields button in the sidebar.</span>
      </div>
      {#if st.siteLevels.length > 0}
        <ul class="list">
          {#each st.siteLevels as sl (sl.host)}
            <li>
              <span class="mono">{sl.host} <span class="badge">{sl.level === 'aggressive' ? 'Aggressive' : 'Standard'}</span></span>
              <button
                class="link-button"
                type="button"
                aria-label="Use the default level for {sl.host}"
                onclick={() => apply(() => shields.setSite(sl.host, { level: 'default' }), 'Could not reset the site level')}>Use default</button
              >
            </li>
          {/each}
        </ul>
      {:else}
        <p class="hint">None.</p>
      {/if}
    </div>
  </div>

  <h3 id="shields-backup">Import and export</h3>
  <div class="card">
    <div class="row column">
      <div class="text">
        <span class="label">Export site lists</span>
        <span class="hint">Sites with Shields off, blocked hosts and site levels as text.</span>
      </div>
      {#if exported}
        <textarea readonly rows="5" aria-label="Exported Shields settings" value={exported} bind:this={exportField}></textarea>
      {/if}
      <div class="add">
        <button class="button" type="button" onclick={doExport}>{exported ? 'Export again' : 'Export'}</button>
        {#if exported}<button class="button" type="button" onclick={copy}>Copy</button>{/if}
      </div>
    </div>
    <form class="row column" onsubmit={doImport}>
      <div class="text">
        <label class="label" for="sh-import">Import site lists</label>
        <span class="hint">Paste an export. Entries are added to the current lists.</span>
      </div>
      <textarea id="sh-import" rows="4" maxlength="1048576" spellcheck="false" bind:value={importText}></textarea>
      <div class="add">
        <button class="button" type="submit" disabled={!importText.trim()}>Import</button>
      </div>
    </form>
  </div>
{/if}
{#if status}<p class="hint status" class:error={statusIsError} role="status">{status}</p>{/if}

<style>
  /* Mirrors the card/row/switch styles of Settings.svelte (scoped there). */
  h3 {
    margin: var(--space-4) 0 var(--space-2);
    font-size: var(--text-sm);
    font-weight: var(--weight-semibold);
    color: var(--text-secondary);
    scroll-margin-top: 76px;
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
  .hint.error,
  .status.error {
    color: var(--warning);
  }
  .status {
    margin-top: var(--space-2);
  }
  .choice {
    display: flex;
    align-items: flex-start;
    gap: var(--space-2);
    padding: var(--space-1) 0;
  }
  .choice input {
    margin-top: 3px;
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
  .mono {
    overflow-wrap: anywhere;
  }
  .list {
    margin: 0;
    padding: 0;
    list-style: none;
  }
  .list li {
    display: flex;
    align-items: center;
    justify-content: space-between;
    gap: var(--space-3);
    min-height: 32px;
    border-bottom: var(--border-w) solid var(--border);
  }
  .add {
    display: flex;
    gap: var(--space-2);
  }
  .add input,
  textarea {
    flex: 1;
    min-width: 0;
    padding: 0 var(--space-3);
    border: var(--border-w) solid var(--border-strong);
    border-radius: var(--radius-md);
    background: var(--surface);
  }
  .add input {
    height: var(--control-h);
  }
  textarea {
    padding: var(--space-2) var(--space-3);
    font-family: ui-monospace, monospace;
    font-size: var(--text-sm);
    resize: vertical;
  }
  .link-button {
    padding: 2px var(--space-1);
    border: 0;
    border-radius: var(--radius-sm);
    background: none;
    color: var(--accent);
    font-size: var(--text-sm);
    white-space: nowrap;
  }
  .link-button:hover {
    text-decoration: underline;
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
  @media (max-width: 760px) {
    .row:not(.column) {
      flex-wrap: wrap;
    }
  }
</style>
