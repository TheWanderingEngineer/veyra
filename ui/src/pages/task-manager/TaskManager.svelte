<script lang="ts">
  // veyra://task-manager/ (MEM-007): Veyra's processes with what runs in them, their memory, CPU and process id;
  // sortable columns; "End process" for a page's process (the tab then shows its crashed page with Reload). Asks for
  // a snapshot every 2 s while the tab is visible, nothing while it is hidden. Keyboard: Up/Down/Home/End move the
  // selection, Enter shows the selected tab, Delete ends its process. Data and contract: ./api.ts,
  // docs/bridge/taskmanager.md.
  import { onMount, tick } from 'svelte';
  import { api } from './api';
  import StatePanel from '../../components/feedback/StatePanel.svelte';
  import {
    formatBytes,
    formatCpu,
    kindLabel,
    nextSort,
    rowSummary,
    sortRows,
    type Row,
    type Snapshot,
    type Sort,
    type SortKey,
  } from './model';

  const REFRESH_MS = 2000;

  let snap = $state.raw<Snapshot | null>(null);
  let error = $state('');
  let sort = $state<Sort>({ key: 'none', desc: false });
  let selected = $state(0); // pid
  let notice = $state('');
  let ending = $state(false);
  let body: HTMLTableSectionElement | undefined = $state();

  const rows = $derived(snap ? sortRows(snap.rows, sort) : []);
  const current = $derived(rows.find((r) => r.pid === selected) ?? null);
  const firstTab = (r: Row | null) => r?.tasks.find((t) => t.kind === 'tab' && t.tabId > 0) ?? null;

  let timer: ReturnType<typeof setTimeout> | undefined;
  let inflight = false;
  async function refresh(): Promise<void> {
    if (inflight) return;
    inflight = true;
    clearTimeout(timer);
    try {
      snap = await api.snapshot();
      error = '';
    } catch (e) {
      error = e instanceof Error ? e.message : String(e);
    } finally {
      inflight = false;
      schedule();
    }
  }
  /** The next snapshot, only while the page is visible (zero work when hidden or closed). */
  function schedule(): void {
    clearTimeout(timer);
    if (document.visibilityState === 'visible') timer = setTimeout(refresh, REFRESH_MS);
  }

  onMount(() => {
    void refresh();
    const onVisible = () => {
      if (document.visibilityState === 'visible') void refresh();
      else clearTimeout(timer);
    };
    document.addEventListener('visibilitychange', onVisible);
    return () => {
      clearTimeout(timer);
      document.removeEventListener('visibilitychange', onVisible);
    };
  });

  function sortBy(key: SortKey): void {
    sort = nextSort(sort, key);
  }
  const ariaSort = (key: SortKey) => (sort.key !== key ? 'none' : sort.desc ? 'descending' : 'ascending');

  async function endSelected(): Promise<void> {
    const r = current;
    if (!r || !r.canEnd || ending) return;
    ending = true;
    try {
      await api.endProcess(r.pid, r.startId);
      notice = `Ended ${r.label}.`;
      const i = rows.indexOf(r);
      const next = rows[i + 1] ?? rows[i - 1];
      selected = next ? next.pid : 0;
    } catch (e) {
      notice = `Could not end ${r.label}: ${e instanceof Error ? e.message : String(e)}`;
    } finally {
      ending = false;
      void refresh();
    }
  }

  async function show(r: Row): Promise<void> {
    const t = firstTab(r);
    if (!t) return;
    try {
      await api.activate(t.tabId);
    } catch {
      notice = 'That tab is gone.';
    }
  }

  async function select(pid: number, focus = false): Promise<void> {
    selected = pid;
    if (!focus) return;
    await tick();
    body?.querySelector<HTMLElement>(`tr[data-pid="${pid}"]`)?.focus();
  }

  function onKey(e: KeyboardEvent): void {
    if (!rows.length) return;
    const i = Math.max(0, rows.findIndex((r) => r.pid === selected));
    let to = -1;
    if (e.key === 'ArrowDown') to = Math.min(rows.length - 1, i + 1);
    else if (e.key === 'ArrowUp') to = Math.max(0, i - 1);
    else if (e.key === 'Home') to = 0;
    else if (e.key === 'End') to = rows.length - 1;
    else if (e.key === 'Enter' && current) void show(current);
    else if ((e.key === 'Delete' || (e.key === 'Backspace' && e.metaKey)) && current) void endSelected();
    else return;
    e.preventDefault();
    if (to >= 0) void select(rows[to].pid, true);
  }

  // The row that holds the keyboard focus (roving tabindex): the selected one, else the first.
  const focusPid = $derived(current ? current.pid : (rows[0]?.pid ?? 0));
  const cpuNote = $derived(
    snap?.cpuScale === 'core'
      ? 'CPU is a share of one core, as in Activity Monitor (several busy cores can go above 100 %).'
      : 'CPU is a share of the whole computer, as in Windows Task Manager.',
  );
  const memNote = $derived(
    snap?.platform === 'mac'
      ? 'Memory is each process’s footprint, the number Activity Monitor shows.'
      : 'Memory is each process’s private memory (commit size), the footprint Chromium’s task manager shows.',
  );
</script>

<svelte:head><title>Task manager</title></svelte:head>

<header>
  <div class="bar">
    <h1>Task manager</h1>
    <span class="grow"></span>
    {#if snap}
      <span class="total" aria-live="off">
        <span><span class="muted">Memory</span> {formatBytes(snap.totalMem)}</span>
        <span><span class="muted">CPU</span> {formatCpu(snap.totalCpu)} %</span>
        <span><span class="muted">Processes</span> {snap.rows.length}</span>
      </span>
    {/if}
    <button
      class="button danger"
      type="button"
      disabled={!current || !current.canEnd || ending}
      title={current && !current.canEnd ? 'Veyra itself and its own pages cannot be ended here' : 'Delete'}
      onclick={endSelected}>End process</button
    >
  </div>
</header>

<main>
  <p class="notice" role="status" aria-live="polite">{notice}</p>
  {#if error && !snap}
    <StatePanel kind="error" title="The processes could not be read" text={error} action={{ label: 'Try again', run: refresh }} />
  {:else if !snap}
    <StatePanel kind="loading" />
  {:else}
    {#if error}<p class="notice error">Not refreshed: {error}</p>{/if}
    <table class="card" role="grid" aria-readonly="true" aria-multiselectable="false" onkeydown={onKey}>
      <caption class="sr">Veyra’s processes. {cpuNote}</caption>
      <colgroup><col /><col class="num" /><col class="num cpu" /><col class="num" /></colgroup>
      <thead>
        <tr>
          <th scope="col" aria-sort={ariaSort('task')}><button type="button" onclick={() => sortBy('task')}>Task</button></th>
          <th scope="col" class="num" aria-sort={ariaSort('memory')}><button type="button" onclick={() => sortBy('memory')}>Memory</button></th>
          <th scope="col" class="num" aria-sort={ariaSort('cpu')}><button type="button" onclick={() => sortBy('cpu')}>CPU %</button></th>
          <th scope="col" class="num" aria-sort={ariaSort('pid')}><button type="button" onclick={() => sortBy('pid')}>Process ID</button></th>
        </tr>
      </thead>
      <tbody bind:this={body}>
        {#each rows as r (r.pid)}
          <tr
            data-pid={r.pid}
            data-mem={r.memBytes}
            class:selected={r.pid === selected}
            tabindex={r.pid === focusPid ? 0 : -1}
            aria-selected={r.pid === selected}
            aria-label={rowSummary(r, snap.cpuScale)}
            onclick={() => select(r.pid)}
            ondblclick={() => show(r)}
            onfocus={() => (selected = r.pid)}
          >
            <td class="task">
              <span class="icon {r.kind}" aria-hidden="true">
                {#if r.tasks[0]?.favicon}<img src={r.tasks[0].favicon} alt="" width="16" height="16" />{:else}{kindLabel(r.kind).charAt(0)}{/if}
              </span>
              <span class="names">
                <span class="label">{r.label}{#if r.tasks[0]?.private}<span class="badge">Private</span>{/if}</span>
                <span class="kind">{kindLabel(r.kind)}{#if r.tasks.length > 1} · {r.tasks.length} {r.tasks.every((t) => t.kind === 'tab') ? 'tabs' : 'tasks'}{/if}</span>
                {#each r.tasks.slice(1, 6) as t, i (i)}
                  <span class="more">{t.title}</span>
                {/each}
              </span>
            </td>
            <td class="num">{formatBytes(r.memBytes)}</td>
            <td class="num">{formatCpu(r.cpu)}</td>
            <td class="num mono">{r.pid}</td>
          </tr>
        {/each}
      </tbody>
    </table>
    <p class="hint">{memNote} {cpuNote} Updated every 2 seconds while this tab is visible.</p>
  {/if}
</main>

<style>
  header {
    position: sticky;
    top: 0;
    z-index: 2;
    background: color-mix(in oklab, var(--bg) 78%, transparent);
    backdrop-filter: blur(20px);
    border-bottom: var(--border-w) solid var(--border);
  }
  .bar,
  main {
    max-width: 1000px;
    margin: 0 auto;
    padding: 0 var(--space-6);
  }
  .bar {
    display: flex;
    align-items: center;
    gap: var(--space-4);
    min-height: 64px;
  }
  h1 {
    margin: 0;
    font-size: var(--text-2xl);
    line-height: 1.2;
  }
  .grow {
    flex: 1;
  }
  .total {
    display: flex;
    gap: var(--space-4);
    font-size: var(--text-sm);
    font-variant-numeric: tabular-nums;
  }
  .muted,
  .kind,
  .more,
  .hint {
    color: var(--text-secondary);
  }
  main {
    padding-bottom: var(--space-6);
  }
  .notice {
    min-height: 1.2em;
    margin: var(--space-3) 0;
    font-size: var(--text-sm);
    color: var(--text-secondary);
  }
  .notice.error {
    color: var(--danger);
  }
  table {
    width: 100%;
    padding: 0;
    border-collapse: separate;
    border-spacing: 0;
    overflow: hidden;
    font-size: var(--text-sm);
    font-variant-numeric: tabular-nums;
  }
  col.num {
    width: 110px;
  }
  col.cpu {
    width: 80px;
  }
  th,
  td {
    padding: 7px var(--space-3);
    text-align: left;
    border-bottom: var(--border-w) solid var(--border);
  }
  tbody tr:last-child td {
    border-bottom: 0;
  }
  .num {
    text-align: right;
  }
  th {
    padding: 0;
    font-weight: var(--weight-medium);
    color: var(--text-secondary);
  }
  th button {
    width: 100%;
    padding: 8px var(--space-3);
    font: inherit;
    color: inherit;
    text-align: inherit;
    background: none;
    border: 0;
    cursor: pointer;
  }
  th button:hover {
    color: var(--text-primary);
  }
  th:is([aria-sort='ascending'], [aria-sort='descending']) button {
    color: var(--text-primary);
  }
  th[aria-sort='ascending'] button::after {
    content: ' ↑';
  }
  th[aria-sort='descending'] button::after {
    content: ' ↓';
  }
  th button:focus-visible,
  tr:focus-visible {
    outline: var(--focus-w) solid var(--focus-ring);
    outline-offset: calc(-1 * var(--focus-w));
  }
  tbody tr {
    cursor: default;
  }
  tbody tr:hover {
    background: var(--surface-hover);
  }
  tbody tr.selected {
    background: var(--accent-soft);
  }
  td.task {
    display: flex;
    gap: var(--space-3);
    align-items: flex-start;
  }
  .icon {
    display: inline-grid;
    flex: none;
    place-items: center;
    width: 20px;
    height: 20px;
    margin-top: 1px;
    font-size: var(--text-2xs);
    font-weight: var(--weight-semibold);
    color: var(--text-secondary);
    background: var(--surface);
    border-radius: var(--radius-sm);
  }
  .icon:has(img) {
    background: none;
  }
  .names {
    display: grid;
    min-width: 0;
  }
  .label,
  .more {
    overflow: hidden;
    text-overflow: ellipsis;
    white-space: nowrap;
  }
  .label {
    color: var(--text-primary);
  }
  .kind,
  .more {
    font-size: var(--text-xs);
  }
  .badge {
    margin-left: var(--space-2);
    padding: 0 6px;
    font-size: var(--text-2xs);
    color: var(--text-secondary);
    border: var(--border-w) solid var(--border-strong);
    border-radius: var(--radius-full);
  }
  .mono {
    font-family: var(--font-mono);
  }
  .hint {
    margin: var(--space-3) 0 0;
    font-size: var(--text-xs);
  }
  .sr {
    position: absolute;
    width: 1px;
    height: 1px;
    overflow: hidden;
    clip-path: inset(50%);
    white-space: nowrap;
  }
</style>
