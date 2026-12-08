<script lang="ts">
  // System section of veyra://settings/#system (REL-002, REL-003, REL-005, REL-007, REL-009, SES-005, SES-010): the
  // health of Veyra's databases, their daily local backups and restoring one (applied the next time Veyra starts),
  // crash reports kept on this computer only, the log folder, and hardware acceleration (app-wide, next start). A lazy chunk
  // (sections.ts). reliability.changed arrives through onPageEvent. Data layer: ./systemApi.ts.
  import Switch from '../../lib/controls/Switch.svelte';
  import { onMount } from 'svelte';
  import type { SectionProps } from './sections';
  import { onPageEvent } from './api';
  import { size, system, when, type CrashItem, type DbInfo, type SystemStatus } from './systemApi';
  import StatePanel from '../../components/feedback/StatePanel.svelte';

  let { say, show }: SectionProps = $props();

  let s = $state.raw<SystemStatus | null>(null);
  let failed = $state(false);
  let busy = $state(false);
  let open = $state(''); // File whose backups are listed.
  const message = (e: unknown) => (e instanceof Error ? e.message : String(e));

  // REL-011: recent crashes, each with Save report (a zip the user may send by hand).
  let crashes = $state.raw<CrashItem[]>([]);
  let saving = $state('');
  const load = () => {
    void system.crashes().then(
      (r) => (crashes = r),
      () => {},
    );
    return system.status().then(
      (r) => ((s = r), (failed = false)),
      () => (failed = s === null),
    );
  };

  async function saveReport(c: CrashItem): Promise<void> {
    saving = c.id;
    try {
      const r = await system.saveCrashReport(c.id);
      if (!r.cancelled) say('Crash report saved');
    } catch (e) {
      say(`Could not save the crash report: ${message(e)}`, true);
    } finally {
      saving = '';
    }
  }

  onMount(() => {
    void load();
    return onPageEvent((e) => {
      if (e.event === 'reliability.changed') void load();
    });
  });

  const STATE: Record<DbInfo['state'], string> = {
    ok: 'OK',
    closed: 'OK',
    unavailable: 'Could not be opened',
    damaged: 'Damaged',
    newer: 'Saved by a newer Veyra',
  };
  const stateText = (d: DbInfo) =>
    d.diskFull ? 'Disk full: changes wait for free space' : d.pendingRestore ? 'Restore pending: restart Veyra' : STATE[d.state];
  const bad = (d: DbInfo) => d.diskFull || (d.state !== 'ok' && d.state !== 'closed');

  async function runNow(): Promise<void> {
    busy = true;
    try {
      s = await system.runNow();
      say(s.lastCheckOk ? 'Checked and backed up' : 'Checked: a problem was found', !s.lastCheckOk);
    } catch (e) {
      say(`Could not run the check: ${message(e)}`, true);
    } finally {
      busy = false;
    }
  }

  // Restoring needs a second click on the same backup (no modal dialog).
  let confirming = $state('');
  async function restore(d: DbInfo, backup: string): Promise<void> {
    if (confirming !== backup) {
      confirming = backup;
      return;
    }
    confirming = '';
    try {
      await system.restore(d.file, backup);
      say(`Close and reopen Veyra to finish restoring your ${d.label}`);
      void load();
    } catch (e) {
      say(`Could not restore: ${message(e)}`, true);
    }
  }

  async function cancel(d: DbInfo): Promise<void> {
    try {
      await system.cancelRestore(d.file);
      void load();
    } catch (e) {
      say(`Could not cancel: ${message(e)}`, true);
    }
  }

  const folder = (f: 'backups' | 'crashes' | 'logs') =>
    system.openFolder(f).catch((e: unknown) => say(`Could not open the folder: ${message(e)}`, true));

  // SES-005: app-wide, applied at the next start (reliability.changed refreshes the status).
  let gpuBusy = $state(false);
  async function setGpu(input: HTMLInputElement): Promise<void> {
    gpuBusy = true;
    try {
      await system.setHardwareAcceleration(input.checked);
      say('Restart Veyra to apply this change');
    } catch (e) {
      input.checked = !input.checked;
      say(`Could not change the setting: ${message(e)}`, true);
    } finally {
      gpuBusy = false;
      void load();
    }
  }
</script>

{#if failed}
  <div class="card"><div class="row"><StatePanel compact kind="error" title="System information is not available." action={{ label: 'Try again', run: load }} /></div></div>
{:else if !s}
  <div class="card"><div class="row"><StatePanel compact kind="loading" /></div></div>
{:else}
  {@const st = s}
  {#if show('system-gpu')}
    <h3>Graphics</h3>
    <div class="card">
      <div class="row" id="system-gpu">
        <div class="text">
          <label class="label" for="system-gpu-switch">Use hardware acceleration when available</label>
          <span class="hint">
            Draws pages with your graphics card. Turn it off if pages flicker or go blank, or if Veyra's graphics process
            keeps crashing.
          </span>
          {#if st.gpu.crashesThisRun}
            <span class="hint warn">
              The graphics process stopped {st.gpu.crashesThisRun} time{st.gpu.crashesThisRun === 1 ? '' : 's'} since Veyra
              started.
            </span>
          {/if}
          {#if st.gpu.restartRequired}<span class="hint warn" role="status">Restart Veyra to apply this change.</span>{/if}
        </div>
        <Switch
          id="system-gpu-switch"
          checked={st.gpu.enabled}
          disabled={gpuBusy}
          onchange={(e) => setGpu(e.currentTarget)}
        />
      </div>
    </div>
  {/if}
  {#if show('system-backups')}
    <h3>Data and backups</h3>
    <div class="card">
      <div class="row" id="system-backups">
        <div class="text">
          <span class="label">Checks and backups</span>
          <span class="hint">
            Veyra checks its files and keeps a backup of each from the last {st.backupsKept} days, on this computer only.
            Last check: {when(st.lastCheckMs)}{st.lastCheckMs ? (st.lastCheckOk ? ', no problems' : ', problems found') : ''}.
          </span>
          {#if st.backupProblem}<span class="hint warn">{st.backupProblem}</span>{/if}
          {#if st.diskFull}<span class="hint warn" role="status">Your disk is full. Veyra can't save changes until you free up some space.</span>{/if}
        </div>
        <button class="button" type="button" disabled={busy} onclick={runNow}>{busy ? 'Checking…' : 'Check now'}</button>
      </div>
      <ul class="dbs rows">
        {#each st.databases as d (d.file)}
          <li>
            <div class="db">
              <span class="name">{d.label}</span>
              <span class="hint" class:warn={bad(d)}>{stateText(d)}{d.detail && bad(d) ? ` (${d.detail})` : ''} · {size(d.sizeBytes)}</span>
              {#if d.pendingRestore}
                <button class="link-button" type="button" onclick={() => cancel(d)}>Cancel restore</button>
              {:else if d.backups.length}
                <button class="link-button" type="button" aria-expanded={open === d.file} onclick={() => (open = open === d.file ? '' : d.file)}>
                  {d.backups.length} backup{d.backups.length === 1 ? '' : 's'}
                </button>
              {:else}
                <span class="hint">No backup yet</span>
              {/if}
            </div>
            {#if open === d.file && !d.pendingRestore}
              <ul class="backups" aria-label="Backups of your {d.label}">
                {#each d.backups as b (b.name)}
                  <li>
                    <span>{when(b.timeMs)} · {size(b.sizeBytes)}</span>
                    {#if confirming === b.name}<span class="hint warn">Changes made after this backup are lost.</span>{/if}
                    <button class="link-button" type="button" onclick={() => restore(d, b.name)}>
                      {confirming === b.name ? 'Restore at next start' : 'Restore'}
                    </button>
                  </li>
                {/each}
              </ul>
            {/if}
          </li>
        {/each}
      </ul>
      <div class="row">
        <div class="text"><span class="hint">Backups folder</span></div>
        <button class="link-button" type="button" onclick={() => folder('backups')}>Open</button>
      </div>
    </div>
  {/if}
  {#if show('system-crashes') || show('system-logs')}
    <h3>Diagnostics</h3>
    <div class="card">
      <div class="row" id="system-crashes">
        <div class="text">
          <span class="label">Crash reports</span>
          <span class="hint">
            {#if !st.crashes.enabled}
              Crash reports are off in this build.
            {:else}
              {st.crashes.count ? `${st.crashes.count} report${st.crashes.count === 1 ? '' : 's'}, newest ${when(st.crashes.newestMs)} · ${size(st.crashes.sizeBytes)}` : 'No crash reports'}.
              Kept on this computer and never sent anywhere.
            {/if}
          </span>
        </div>
        {#if st.crashes.enabled}<button class="link-button" type="button" onclick={() => folder('crashes')}>Open folder</button>{/if}
      </div>
      {#if st.crashes.enabled && crashes.length}
        <ul class="crashes rows" aria-label="Recent crashes">
          {#each crashes as c (c.id)}
            <li class:quiet={!c.browser}>
              <span class="what">
                {c.browser ? 'Veyra closed unexpectedly' : `${c.processLabel} stopped`}{#if c.isNew}<span class="tag">New</span>{/if}
              </span>
              <span class="hint">{when(c.timeMs)} · {size(c.sizeBytes)}</span>
              <button class="link-button" type="button" disabled={saving !== ''} onclick={() => saveReport(c)}>
                {saving === c.id ? 'Saving…' : 'Save report…'}
              </button>
            </li>
          {/each}
        </ul>
      {/if}
      <div class="row" id="system-logs">
        <div class="text">
          <span class="label">Diagnostic log</span>
          <span class="hint">Warnings and errors, without web addresses or page content · {size(st.logBytes)}</span>
        </div>
        <button class="link-button" type="button" onclick={() => folder('logs')}>Show file</button>
      </div>
    </div>
  {/if}
{/if}

<style>
  /* Cards, rows and controls: settings.css. The database list: */
  .dbs,
  .backups {
    margin: 0;
    padding: 0;
    list-style: none;
  }
  .db {
    display: grid;
    grid-template-columns: 13em minmax(0, 1fr) auto;
    align-items: center;
    gap: var(--space-4);
    min-height: 44px;
    padding: var(--space-2) var(--st-pad);
  }
  .db .name {
    font-weight: var(--weight-medium);
  }
  .backups {
    margin: 0 var(--st-pad) var(--space-3) calc(var(--st-pad) + var(--space-4) + 13em);
    padding: var(--space-1) var(--space-3);
    border-radius: var(--st-radius-inner);
    background: var(--st-inset);
  }
  .backups li {
    display: flex;
    align-items: center;
    gap: var(--space-3);
    min-height: 32px;
  }
  .backups li + li {
    border-top: var(--border-w) solid var(--border);
  }
  .backups li > span:first-child {
    flex: 1;
  }
  .crashes {
    margin: 0;
    padding: 0;
    list-style: none;
  }
  .crashes li {
    display: grid;
    grid-template-columns: minmax(0, 1fr) auto auto;
    align-items: center;
    gap: var(--space-4);
    min-height: 40px;
    padding: var(--space-1) var(--st-pad);
  }
  .crashes li.quiet .what {
    color: var(--text-secondary);
  }
  .tag {
    margin-left: var(--space-2);
    padding: 0 var(--space-2);
    border-radius: var(--st-radius-inner);
    background: var(--st-inset);
    font-size: 0.85em;
  }
  @media (max-width: 600px) {
    .db {
      grid-template-columns: minmax(0, 1fr) auto;
    }
    .db .hint {
      grid-row: 2;
    }
    .backups {
      margin-left: var(--space-4);
    }
  }
</style>
