<script lang="ts">
  // veyra://sync-internals/ (SYNC-010, SYNC-044): what the sync engine knows, for troubleshooting. Account and server,
  // event stream, network (metered, deferred collections), devices, every collection with its counters and a Reset,
  // the sync log with a kind filter (Conflicts), Sync now and Export diagnostics. Refreshes on sync.changed /
  // sync.devicesChanged and every 3 s while the tab is visible. Data and contract: ./api.ts, docs/bridge/sync.md.
  import { onMount } from 'svelte';
  import { api } from './api';
  import StatePanel from '../../components/feedback/StatePanel.svelte';
  import { ago, platformName, reason, type Device, type DiagnosticsExport, type Internals, type LogKind } from '../../lib/syncModel';

  let data = $state.raw<Internals | null>(null);
  let error = $state('');
  let devices = $state.raw<Device[] | null>(null);
  let devicesError = $state('');
  let busy = $state(false);
  let notice = $state('');
  let noticeError = $state(false);
  let confirmReset: string | null = $state(null);
  let filter: LogKind | '' = $state('');
  let exported = $state.raw<DiagnosticsExport | null>(null);
  let copied = $state(false);
  let exportBox: HTMLTextAreaElement | undefined = $state();

  const signedIn = $derived(!!data?.account.deviceId);

  let inflight = false;
  let again = false;
  /** sync.internals; calls that arrive while one runs are folded into one more. */
  async function refresh(): Promise<void> {
    if (inflight) {
      again = true;
      return;
    }
    inflight = true;
    try {
      do {
        again = false;
        try {
          data = await api.internals();
          error = '';
        } catch (e) {
          error = reason(e);
        }
      } while (again);
    } finally {
      inflight = false;
    }
  }

  async function loadDevices(): Promise<void> {
    if (!signedIn) {
      devices = null;
      return;
    }
    try {
      devices = await api.devices();
      devicesError = '';
    } catch (e) {
      devicesError = reason(e);
    }
  }

  onMount(() => {
    void refresh().then(loadDevices);
    api.onEvent((what) => {
      if (what === 'devices') void loadDevices();
      else {
        const before = signedIn;
        void refresh().then(() => {
          if (before !== signedIn) void loadDevices();
        });
      }
    });
    const poll = setInterval(() => {
      if (document.visibilityState === 'visible') void refresh();
    }, 3000);
    const onVisible = () => {
      if (document.visibilityState === 'visible') void refresh();
    };
    document.addEventListener('visibilitychange', onVisible);
    return () => {
      clearInterval(poll);
      document.removeEventListener('visibilitychange', onVisible);
    };
  });

  function say(text: string, isError = false): void {
    notice = text;
    noticeError = isError;
  }

  async function run(f: () => Promise<unknown>, failure: string): Promise<boolean> {
    busy = true;
    try {
      await f();
      return true;
    } catch (e) {
      say(`${failure}: ${reason(e)}`, true);
      return false;
    } finally {
      busy = false;
    }
  }

  async function syncNow(): Promise<void> {
    if (await run(api.syncNow, 'Could not sync')) say('Sync started');
    void refresh();
  }

  async function reset(name: string): Promise<void> {
    confirmReset = null;
    if (await run(() => api.resetCollection(name), `Could not reset ${name}`)) say(`${name} reset: uploading this device's copy`);
    void refresh();
  }

  async function exportDiagnostics(): Promise<void> {
    busy = true;
    try {
      exported = await api.exportDiagnostics();
      copied = false;
    } catch (e) {
      say(`Could not export the diagnostics: ${reason(e)}`, true);
    } finally {
      busy = false;
    }
  }

  async function copyExport(): Promise<void> {
    if (!exported) return;
    try {
      await navigator.clipboard.writeText(exported.json);
      copied = true;
    } catch {
      // Fallback: select the text and copy it with the old command.
      exportBox?.focus();
      exportBox?.select();
      copied = document.execCommand('copy');
      if (!copied) say('Could not copy. The text is selected: copy it yourself.', true);
    }
  }

  function saveExport(): void {
    if (!exported) return;
    const url = URL.createObjectURL(new Blob([exported.json], { type: 'application/json' }));
    const a = document.createElement('a');
    a.href = url;
    a.download = exported.filename;
    document.body.append(a);
    a.click();
    a.remove();
    setTimeout(() => URL.revokeObjectURL(url), 10_000);
  }

  const FILTERS: [LogKind | '', string][] = [
    ['', 'All'],
    ['conflict', 'Conflicts'],
    ['integrity', 'Integrity'],
    ['error', 'Errors'],
    ['rollback', 'Rollbacks'],
    ['info', 'Info'],
  ];
  const MODE: Record<string, string> = { all: 'Everything', except_history: 'Everything except history', none: 'Nothing' };

  const log = $derived(data ? (filter ? data.log.filter((l) => l.kind === filter) : data.log) : []);
  const count = (k: LogKind | '') => (data ? (k ? data.log.filter((l) => l.kind === k).length : data.log.length) : 0);
  const deferred = $derived(data ? data.collections.filter((c) => c.deferred).map((c) => c.name) : []);

  const time = (ms: number) => (ms ? new Date(ms).toLocaleString() : 'never');
  const dur = (ms: number) =>
    !ms ? '–' : ms < 1000 ? `${Math.round(ms)} ms` : ms < 60_000 ? `${Math.round(ms / 1000)} s` : `${Math.round(ms / 60_000)} min`;
  const yes = (b: boolean) => (b ? 'yes' : 'no');
</script>

<header>
  <div class="bar">
    <h1>Sync internals</h1>
    <span class="grow"></span>
    <button class="button" type="button" disabled={busy || !signedIn || data?.account.state === 'syncing'} onclick={syncNow}>Sync now</button>
    <button class="button" type="button" disabled={busy || !data} onclick={exportDiagnostics}>Export diagnostics</button>
  </div>
</header>

<main>
  <p class="notice" class:error={noticeError} role="status" aria-live="polite">{notice}</p>

  {#if exported}
    <section class="card" aria-labelledby="si-export">
      <h2 id="si-export">Diagnostics</h2>
      <p class="hint">
        IDs, counters and the log; no synced data, passwords or keys. File name: <span class="mono">{exported.filename}</span>
      </p>
      <textarea class="field mono export" readonly bind:this={exportBox} aria-labelledby="si-export" value={exported.json}></textarea>
      <div class="buttons">
        <button class="button" type="button" onclick={copyExport}>{copied ? 'Copied' : 'Copy'}</button>
        <button class="button" type="button" onclick={saveExport}>Save</button>
        <button class="button" type="button" onclick={() => (exported = null)}>Close</button>
      </div>
    </section>
  {/if}

  {#if !data}
    <section class="card">
      {#if error}
        <StatePanel kind="error" title="Sync details are not available." text={error} action={{ label: 'Try again', run: refresh }} />
      {:else}
        <StatePanel kind="loading" />
      {/if}
    </section>
  {:else}
    {@const a = data.account}
    {#if error}<p class="notice error">Not refreshed: {error}</p>{/if}
    {#if !signedIn}
      <section class="card">
        <StatePanel
          title={a.state === 'removed' ? 'This device was removed from sync' : 'Not signed in to sync'}
          text="Sync is off on this device: no account, collections or log. Sign in or create an account in Settings → Sync."
        />
        <dl class="facts">
          <dt>State</dt><dd class="mono">{a.state}</dd>
          <dt>Server</dt><dd class="mono">{a.server || '–'}</dd>
          {#if a.message}<dt>Message</dt><dd>{a.message}</dd>{/if}
        </dl>
      </section>
    {:else}
      <div class="grid">
        <section class="card" aria-labelledby="si-account">
          <h2 id="si-account">Account</h2>
          <dl class="facts">
            <dt>State</dt><dd><span class="mono">{a.state}</span>{a.message ? ` · ${a.message}` : ''}</dd>
            <dt>Username</dt><dd>{a.username || '(none)'}</dd>
            <dt>Server</dt><dd class="mono">{a.server}</dd>
            <dt>Server ID</dt><dd class="mono">{a.serverId || '–'}</dd>
            <dt>Account ID</dt><dd class="mono">{a.accountId}</dd>
            <dt>Device</dt><dd>{a.deviceName}</dd>
            <dt>Device ID</dt><dd class="mono">{a.deviceId}</dd>
            <dt>Key epoch</dt><dd class="mono">{a.epoch}{a.rotationPending ? ' (rotation not finished)' : ''}</dd>
            <dt>Last sync</dt><dd title={time(a.lastSync)}>{ago(a.lastSync)}</dd>
            <dt>Last error</dt><dd title={time(a.lastError)}>{ago(a.lastError)}</dd>
            {#if a.recoveryKitPending}<dt>Recovery kit</dt><dd class="warning">not confirmed yet</dd>{/if}
            {#if a.rollbackWarning}<dt>Rollback</dt><dd class="warning">the server presented older data than before</dd>{/if}
          </dl>
        </section>

        <section class="card" aria-labelledby="si-stream">
          <h2 id="si-stream">Event stream</h2>
          <dl class="facts">
            <dt>Connected</dt><dd class:warning={!data.stream.connected}>{yes(data.stream.connected)}</dd>
            <dt>Last event</dt><dd title={time(data.stream.lastEventMs)}>{ago(data.stream.lastEventMs)}</dd>
            <dt>Reconnect in</dt><dd class="mono">{dur(data.stream.reconnectDelayMs)}</dd>
            <dt>Poll every</dt><dd class="mono">{dur(data.stream.pollDelayMs)}</dd>
          </dl>
          <h2 id="si-network">Network</h2>
          <dl class="facts" aria-labelledby="si-network">
            <dt>Metered</dt><dd>{yes(data.network.metered)}</dd>
            <dt>On metered</dt><dd>{MODE[data.network.mode]}</dd>
            <dt>Waiting</dt><dd class="mono">{deferred.length ? deferred.join(', ') : 'nothing'}</dd>
          </dl>
        </section>
      </div>

      <section class="card" aria-labelledby="si-devices">
        <h2 id="si-devices">Devices</h2>
        {#if devicesError}
          <StatePanel compact kind="error" title="Could not load the devices." text={devicesError} action={{ label: 'Try again', run: loadDevices }} />
        {:else if !devices}
          <StatePanel compact kind="loading" />
        {:else}
          <div class="scroll">
            <table>
              <thead><tr><th>Name</th><th>Platform</th><th>ID</th><th>Status</th><th>Added</th><th>Last seen</th></tr></thead>
              <tbody>
                {#each devices as d (d.id)}
                  <tr class:revoked={d.revoked}>
                    <td>{d.name}{d.current ? ' (this device)' : ''}</td>
                    <td>{platformName(d.platform)}</td>
                    <td class="mono">{d.id}</td>
                    <td>
                      {#if d.revoked}revoked{:else if d.verified}verified{:else}<span class="warning">unverified</span>{/if}{d.enrolledVia ? ` · ${d.enrolledVia}` : ''}
                    </td>
                    <td title={time(d.created)}>{d.created ? new Date(d.created).toLocaleDateString() : '–'}</td>
                    <td title={time(d.lastSeen)}>{ago(d.lastSeen)}</td>
                  </tr>
                {:else}
                  <tr><td colspan="6">No devices.</td></tr>
                {/each}
              </tbody>
            </table>
          </div>
        {/if}
      </section>

      <section class="card" aria-labelledby="si-collections">
        <h2 id="si-collections">Collections</h2>
        <div class="scroll">
          <table class="num">
            <thead>
              <tr>
                <th>Collection</th><th>Type</th><th>Seq</th><th>Seen</th><th>Records</th><th>Pending</th><th>Stuck</th>
                <th>Oldest pending</th><th>Last sync</th><th>Flags</th><th>Last error</th><th><span class="sr-only">Actions</span></th>
              </tr>
            </thead>
            <tbody>
              {#each data.collections as c (c.name)}
                <tr>
                  <td class="mono">{c.name}</td>
                  <td>{c.type}</td>
                  <td class="mono">{c.lastSeq}</td>
                  <td class="mono" class:warning={c.maxSeenSeq > c.lastSeq}>{c.maxSeenSeq}</td>
                  <td class="mono">{c.records}</td>
                  <td class="mono">{c.pending}</td>
                  <td class="mono" class:warning={c.stuck > 0}>{c.stuck}</td>
                  <td title={time(c.oldestPendingMs)}>{c.oldestPendingMs ? ago(c.oldestPendingMs) : '–'}</td>
                  <td title={time(c.lastSync)}>{ago(c.lastSync)}</td>
                  <td>{[c.fullResync && 'full resync', c.deferred && 'deferred (metered)'].filter(Boolean).join(', ') || '–'}</td>
                  <td class="err">{#if c.lastError}<span class="warning">{c.lastError}</span> <span class="hint" title={time(c.lastErrorMs)}>{ago(c.lastErrorMs)}</span>{:else}–{/if}</td>
                  <td><button class="button small" type="button" disabled={busy} aria-expanded={confirmReset === c.name} onclick={() => (confirmReset = confirmReset === c.name ? null : c.name)}>Reset</button></td>
                </tr>
                {#if confirmReset === c.name}
                  <tr class="confirm">
                    <td colspan="12">
                      <div class="confirm-row" role="group" aria-label="Reset {c.name}">
                        <span>Deletes this collection on the server and uploads this device's copy again; other devices merge theirs back.</span>
                        <button class="button small" type="button" onclick={() => (confirmReset = null)}>Cancel</button>
                        <button class="button small danger" type="button" disabled={busy} onclick={() => reset(c.name)}>Reset {c.name}</button>
                      </div>
                    </td>
                  </tr>
                {/if}
              {:else}
                <tr><td colspan="12">No collections yet: turn on sync for a profile in Settings → Sync.</td></tr>
              {/each}
            </tbody>
          </table>
        </div>
      </section>

      <section class="card" aria-labelledby="si-log">
        <h2 id="si-log">Log</h2>
        <div class="filters" role="group" aria-label="Show log entries">
          {#each FILTERS as [k, label] (k)}
            <button class="chip" type="button" aria-pressed={filter === k} onclick={() => (filter = k)}>{label} <span class="mono">{count(k)}</span></button>
          {/each}
        </div>
        {#if log.length}
          <ol class="log">
            {#each log as l, i (i)}
              <li>
                <span class="mono when" title={time(l.time)}>{l.time ? new Date(l.time).toLocaleString() : '–'}</span>
                <span class="kind {l.kind}">{l.kind}</span>
                {#if l.collection}<span class="mono">{l.collection}</span>{/if}
                <span class="msg">{l.message}</span>
              </li>
            {/each}
          </ol>
        {:else}
          <StatePanel compact title={filter === 'conflict' ? 'No conflicts logged.' : 'Nothing logged.'} />
        {/if}
      </section>
    {/if}
  {/if}
</main>

<style>
  /* A diagnostics page: the shared page frame (translucent bar, hairline once content scrolls under it) and kit
     cards, buttons and fields; tables and the log stay dense. */
  header {
    position: sticky;
    top: 0;
    z-index: 2;
    background: color-mix(in oklab, var(--bg) 78%, transparent);
    backdrop-filter: blur(20px);
  }
  header::after {
    content: '';
    position: absolute;
    inset: auto 0 0;
    height: 1px;
    background: var(--border);
    opacity: 0;
    animation: edge linear both;
    animation-timeline: scroll();
    animation-range: 0 24px;
  }
  @keyframes -global-edge {
    to {
      opacity: 1;
    }
  }
  .bar,
  main {
    max-width: 1100px;
    margin: 0 auto;
    padding: 0 var(--space-6);
  }
  h1 {
    margin: 0;
    font-size: var(--text-4xl);
    line-height: 1.2;
  }
  h2 {
    margin: 0 0 var(--space-3);
    font-size: var(--text-md);
    font-weight: var(--weight-semibold);
  }
  main {
    padding-bottom: var(--space-6);
  }
  table {
    width: 100%;
    border-collapse: collapse;
    font-size: var(--text-sm);
    font-variant-numeric: tabular-nums;
  }
  th,
  td {
    padding: 6px var(--space-2);
    text-align: left;
    vertical-align: top;
    border-bottom: var(--border-w) solid var(--border);
  }
  tbody tr:last-child td {
    border-bottom: 0;
  }
  th {
    color: var(--text-secondary);
    font-weight: var(--weight-medium);
    white-space: nowrap;
  }
  td.mono {
    white-space: nowrap;
  }
  td.err {
    min-width: 14em;
  }
  tr.revoked td {
    color: var(--text-secondary);
    text-decoration: line-through;
  }
  tr.confirm td {
    background: var(--surface-hover);
  }
  main :global(.state .spinner) {
    animation-timing-function: steps(12);
  }
  @media (max-width: 600px) {
    .bar,
    main {
      padding: 0 var(--space-4);
    }
  }
  /* Page-only class names, written global to keep the page within its CSS budget (Svelte's scoping hash costs
     15-23 bytes per selector); none of them is used by a component on this page. */
  :global {
    .bar {
      display: flex;
      align-items: center;
      gap: var(--space-2);
      min-height: 64px;
      flex-wrap: wrap;
    }
    .card h2 + * {
      margin-top: 0;
    }
    .card dl + h2 {
      margin-top: var(--space-5);
    }
    .grow {
      flex: 1;
    }
    .grid {
      display: grid;
      grid-template-columns: repeat(auto-fit, minmax(320px, 1fr));
      gap: 0 var(--space-4);
    }
    .card {
      margin: var(--space-4) 0;
      padding: var(--space-4) var(--space-5);
      min-width: 0;
    }
    .mono {
      font-family: var(--font-mono);
      font-size: var(--text-sm);
      overflow-wrap: anywhere;
    }
    .hint {
      color: var(--text-secondary);
    }
    .warning {
      color: var(--warning);
    }
    .notice {
      min-height: 1.45em;
      margin: var(--space-3) 0 0;
      color: var(--text-secondary);
      font-size: var(--text-md);
    }
    .notice.error {
      color: var(--warning);
    }
    .facts {
      display: grid;
      grid-template-columns: max-content 1fr;
      gap: 6px var(--space-4);
      margin: 0;
      font-size: var(--text-md);
    }
    .facts dt {
      color: var(--text-secondary);
    }
    .facts dd {
      margin: 0;
      min-width: 0;
    }
    .scroll {
      overflow-x: auto;
    }
    .confirm-row {
      display: flex;
      flex-wrap: wrap;
      align-items: center;
      gap: var(--space-2);
    }
    .confirm-row span {
      flex: 1 1 20em;
    }
    /* Kit fix-up: page.css's `button { font: inherit; color: inherit }` outranks kit.css's :where() rules. */
    .button {
      font-weight: var(--weight-medium);
    }
    .button.small {
      font-size: var(--text-sm);
    }
    .button.danger {
      color: light-dark(#fff, #2a0a07);
    }
    .button:disabled {
      color: var(--text-disabled);
    }
    .buttons {
      display: flex;
      gap: var(--space-2);
      margin-top: var(--space-3);
    }
    .export {
      display: block;
      width: 100%;
      height: 18em;
      margin-top: var(--space-3);
      background: var(--bg);
      resize: vertical;
      white-space: pre;
    }
    .filters {
      display: flex;
      flex-wrap: wrap;
      gap: 6px;
      margin-bottom: var(--space-3);
    }
    .chip {
      height: 28px;
      padding: 0 var(--space-3);
      border: 0;
      border-radius: var(--radius-full);
      background: none;
      box-shadow: inset 0 0 0 var(--border-w) var(--border-strong);
      font-size: var(--text-sm);
      transition: background-color var(--motion-micro) var(--ease-out);
    }
    .chip:hover {
      background: var(--surface-hover);
      transition-duration: var(--motion-instant);
    }
    .chip .mono {
      color: var(--text-secondary);
    }
    .chip[aria-pressed='true'] {
      background: var(--accent-soft);
      box-shadow: none;
      color: var(--accent);
      font-weight: var(--weight-medium);
    }
    .chip[aria-pressed='true'] .mono {
      color: inherit;
    }
    .log {
      margin: 0;
      padding: 0;
      list-style: none;
      font-size: var(--text-sm);
      max-height: 32em;
      overflow: auto;
    }
    .log li {
      display: flex;
      flex-wrap: wrap;
      gap: 0 var(--space-2);
      padding: 6px 0;
      border-bottom: var(--border-w) solid var(--border);
    }
    .log li:last-child {
      border-bottom: 0;
    }
    .when {
      color: var(--text-secondary);
    }
    .kind {
      font-weight: var(--weight-semibold);
    }
    .kind.conflict,
    .kind.integrity,
    .kind.error,
    .kind.rollback {
      color: var(--warning);
    }
    .msg {
      flex: 1 1 16em;
      overflow-wrap: anywhere;
    }
    .sr-only {
      position: absolute;
      width: 1px;
      height: 1px;
      overflow: hidden;
      clip-path: inset(50%);
      white-space: nowrap;
    }
  }
</style>
