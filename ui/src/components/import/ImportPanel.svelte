<script lang="ts">
  // Import from another browser (IMP-001..003), shared by Settings → Import and the welcome page: the Chrome, Edge
  // and Brave profiles on this computer, what to bring over, where the bookmarks go, then a plain report and Undo
  // for the bookmarks. Nothing in Veyra is changed or removed by an import; duplicates are skipped. Passwords are
  // never read from those browsers: |onpasswords| shows how to export them as a file for Veyra's CSV import.
  // Contract: docs/bridge/import.md. Needs styles/kit.css (.button, .card) and the shared controls' CSS.
  import { onMount } from 'svelte';
  import Checkbox from '../../lib/controls/Checkbox.svelte';
  import Radio from '../../lib/controls/Radio.svelte';
  import { parseProfiles, parseReport, profileLabel, reportText, type ImportReport, type SourceProfile } from './importModel';

  interface Props {
    call: (cmd: string, args?: Record<string, unknown>) => Promise<unknown>;
    onpasswords: () => void;
    /** Tighter spacing (the welcome page). */
    compact?: boolean;
  }
  let { call, onpasswords, compact = false }: Props = $props();

  let profiles = $state.raw<SourceProfile[] | null>(null);
  let failed = $state(false);
  let chosen = $state('');
  let want = $state({ bookmarks: true, history: true, engines: true });
  let mode = $state<'folder' | 'merge'>('folder');
  let running = $state(false);
  let report = $state.raw<ImportReport | null>(null);
  let runError = $state('');
  let undone = $state(-1);

  const current = $derived(profiles?.find((p) => p.id === chosen) ?? null);
  const can = $derived({
    bookmarks: !!current?.bookmarks,
    history: !!current?.history,
    engines: !!current?.engines,
  });
  const anything = $derived((can.bookmarks && want.bookmarks) || (can.history && want.history) || (can.engines && want.engines));
  const text = $derived(report ? reportText(report) : null);

  async function detect(): Promise<void> {
    failed = false;
    try {
      profiles = parseProfiles(await call('import.detect'));
      if (!profiles.some((p) => p.id === chosen)) chosen = profiles[0]?.id ?? '';
    } catch {
      failed = true;
    }
  }

  async function run(): Promise<void> {
    if (!current || running || !anything) return;
    running = true;
    runError = '';
    report = null;
    undone = -1;
    try {
      report = parseReport(
        await call('import.run', {
          id: current.id,
          bookmarks: can.bookmarks && want.bookmarks,
          history: can.history && want.history,
          engines: can.engines && want.engines,
          mode,
        }),
      );
      if (!report) runError = 'The import did not finish.';
    } catch (e) {
      runError = String(e).includes('(409)') ? 'An import is already running.' : 'The import did not finish. Nothing was changed.';
    } finally {
      running = false;
    }
  }

  async function undo(): Promise<void> {
    if (!report?.undo) return;
    try {
      const r = (await call('import.undo', { undo: report.undo })) as { removed?: number };
      undone = typeof r.removed === 'number' ? r.removed : 0;
    } catch {
      undone = 0;
    }
  }

  onMount(() => void detect());
</script>

<div class="imp" class:compact>
  {#if failed}
    <p class="msg">Other browsers could not be looked for. <button type="button" class="link-button" onclick={detect}>Try again</button></p>
  {:else if !profiles}
    <p class="msg muted" aria-busy="true">Looking for Chrome, Edge and Brave…</p>
  {:else if !profiles.length}
    <p class="msg muted">No Chrome, Edge or Brave profile was found on this computer.</p>
  {:else}
    <fieldset class="list">
      <legend class="sr">Import from</legend>
      {#each profiles as p (p.id)}
        <label class="src" class:on={chosen === p.id}>
          <Radio name="import-source" value={p.id} checked={chosen === p.id} onchange={() => (chosen = p.id)} />
          <span class="mono" aria-hidden="true">{p.browserName.charAt(0)}</span>
          <span class="name">{profileLabel(p, profiles)}</span>
        </label>
      {/each}
    </fieldset>

    <fieldset class="what">
      <legend class="sub">What to import</legend>
      <label class:off={!can.bookmarks}>
        <Checkbox checked={can.bookmarks && want.bookmarks} disabled={!can.bookmarks} onchange={(e) => (want.bookmarks = e.currentTarget.checked)} />
        Bookmarks
      </label>
      <label class:off={!can.history}>
        <Checkbox checked={can.history && want.history} disabled={!can.history} onchange={(e) => (want.history = e.currentTarget.checked)} />
        History
      </label>
      <label class:off={!can.engines}>
        <Checkbox checked={can.engines && want.engines} disabled={!can.engines} onchange={(e) => (want.engines = e.currentTarget.checked)} />
        Search engines you added
      </label>
    </fieldset>

    {#if can.bookmarks && want.bookmarks}
      <fieldset class="what">
        <legend class="sub">Bookmarks go</legend>
        <label>
          <Radio name="import-mode" value="folder" checked={mode === 'folder'} onchange={() => (mode = 'folder')} />
          Into a folder “Imported from {current?.browserName}”
        </label>
        <label>
          <Radio name="import-mode" value="merge" checked={mode === 'merge'} onchange={() => (mode = 'merge')} />
          Next to my bookmarks (bar to bar, folders to Other bookmarks)
        </label>
      </fieldset>
    {/if}

    <div class="go">
      <button type="button" class="button primary" disabled={running || !anything} onclick={run}>
        {running ? 'Importing…' : 'Import'}
      </button>
      <span class="muted small">Nothing you already have is changed. Duplicates are skipped.</span>
    </div>

    <div class="result" role="status" aria-live="polite">
      {#if runError}
        <p class="msg err">{runError}</p>
      {:else if text}
        {#if text.added}<p class="msg">{text.added}</p>{/if}
        {#if text.skipped}<p class="msg muted">{text.skipped}</p>{/if}
        {#each text.errors as e (e)}<p class="msg err">{e}</p>{/each}
        {#if report?.undo && (report.bookmarks?.added ?? 0) > 0}
          {#if undone < 0}
            <button type="button" class="button small" onclick={undo}>Undo bookmarks</button>
          {:else}
            <p class="msg muted">
              {undone > 0 ? 'The imported bookmarks are in Recently deleted.' : 'Nothing left to undo.'}
            </p>
          {/if}
        {/if}
      {/if}
    </div>
  {/if}

  <div class="pw">
    <div>
      <span class="sub">Passwords</span>
      <span class="muted small">Veyra never reads another browser’s saved passwords. Export them from that browser as a file, then import the file.</span>
    </div>
    <button type="button" class="button small" onclick={onpasswords}>Show me how</button>
  </div>
</div>

<style>
  .imp {
    display: flex;
    flex-direction: column;
    gap: var(--space-4);
  }
  fieldset {
    margin: 0;
    padding: 0;
    border: 0;
    min-width: 0;
  }
  .sr {
    position: absolute;
    width: 1px;
    height: 1px;
    overflow: hidden;
    clip-path: inset(50%);
  }
  .list {
    display: flex;
    flex-wrap: wrap;
    gap: var(--space-2);
  }
  .src {
    display: inline-flex;
    align-items: center;
    gap: var(--space-2);
    padding: 8px 12px;
    border: var(--border-w) solid var(--border);
    border-radius: var(--radius-md);
    background: var(--surface);
    cursor: pointer;
    transition: border-color var(--motion-micro) var(--ease-standard);
  }
  .src.on {
    border-color: var(--accent);
    background: var(--accent-soft);
  }
  .mono {
    display: grid;
    place-items: center;
    width: 22px;
    height: 22px;
    border-radius: var(--radius-full);
    background: var(--surface-raised);
    color: var(--text-secondary);
    font-size: var(--text-xs);
    font-weight: var(--weight-semibold);
  }
  .name {
    font-weight: var(--weight-medium);
  }
  .what {
    display: flex;
    flex-direction: column;
    gap: var(--space-2);
  }
  .what label {
    display: flex;
    align-items: center;
    gap: var(--space-2);
  }
  .what label.off {
    color: var(--text-disabled);
  }
  .sub {
    display: block;
    margin-block-end: var(--space-1);
    color: var(--text-primary);
    font-weight: var(--weight-semibold);
  }
  .go {
    display: flex;
    flex-wrap: wrap;
    align-items: center;
    gap: var(--space-3);
  }
  .result:empty {
    display: none;
  }
  .result {
    display: flex;
    flex-direction: column;
    align-items: flex-start;
    gap: var(--space-2);
  }
  .msg {
    margin: 0;
  }
  .muted {
    color: var(--text-secondary);
  }
  .small {
    font-size: var(--text-sm);
  }
  .err {
    color: var(--danger);
  }
  .pw {
    display: flex;
    align-items: center;
    justify-content: space-between;
    gap: var(--space-4);
    padding-block-start: var(--space-4);
    border-block-start: var(--border-w) solid var(--border);
  }
  .pw > div {
    display: flex;
    flex-direction: column;
  }
  .compact {
    gap: var(--space-3);
  }
</style>
