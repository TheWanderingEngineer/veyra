<script lang="ts">
  // The downloads indicator's popover (lazily loaded by DownloadsButton): the latest downloads with open / show in
  // folder, and "All downloads" (veyra://downloads/ in a new tab). Risky file types need a confirmation (DL-004).
  import { onMount } from 'svelte';
  import { dismissible } from '../../lib/dismiss';
  import { call, onFeatureEvent, send } from '../../lib/store.svelte';
  import { fraction, merge, parseChanged, parseList, statusText, type Download } from './model';

  let { onclose }: { onclose: () => void } = $props();

  const LIMIT = 5;
  let items: Download[] = $state.raw([]);
  let confirming: number | null = $state(null);
  let message = $state('');
  let loaded = $state(false);
  let panel: HTMLElement;

  async function load(): Promise<void> {
    try {
      items = parseList(await call('downloads.list', { limit: LIMIT }));
    } catch (e) {
      message = `Could not load downloads (${String(e)})`;
    }
    loaded = true;
  }

  $effect(() => {
    // Focus the panel itself (Escape closes it), not a button an Enter could press by accident.
    void load().then(() => panel.focus());
  });

  onMount(() => dismissible(() => onclose())); // Presses outside the sidebar (lib/dismiss.ts).

  $effect(() =>
    onFeatureEvent('downloads.changed', (data) => {
      const c = parseChanged(data);
      items = merge(items, c).slice(0, LIMIT);
      if (c.privateChanged) void load();
    }),
  );

  async function act(cmd: string, d: Download, extra: Record<string, unknown> = {}): Promise<void> {
    try {
      await call(cmd, { id: d.id, ...extra });
      onclose();
    } catch (e) {
      const code = typeof e === 'object' && e !== null && 'code' in e ? (e as { code: unknown }).code : 0;
      message = code === 410 ? `${d.fileName} was moved or deleted` : `Could not do that (${String(e)})`;
    }
  }

  function open(d: Download): void {
    if (d.danger !== 'safe' && confirming !== d.id) {
      confirming = d.id;
      return;
    }
    confirming = null;
    void act('downloads.open', d, { confirmDangerous: d.danger !== 'safe' });
  }

  function all(): void {
    void send('tabs.new', { url: 'veyra://downloads/' });
    onclose();
  }

  const done = (d: Download) => d.state === 'complete' && d.fileExists !== false && d.path !== '';
</script>

<div class="pop" role="dialog" aria-label="Recent downloads" tabindex="-1" bind:this={panel}>
  <ul>
    {#each items as d (d.id)}
      {@const f = fraction(d)}
      <li>
        <span class="name" title={d.fileName}>{d.fileName}</span>
        {#if d.state === 'in_progress' || d.state === 'paused'}
          <span class="bar"><span style:width={f === null ? '100%' : `${f * 100}%`} class:unknown={f === null}></span></span>
        {/if}
        <span class="status">{statusText(d)}</span>
        {#if confirming === d.id}
          <span class="warn">{d.danger === 'dangerous' ? 'This file can run programs.' : 'This archive may contain programs.'} Open only if you trust it.</span>
          <span class="row">
            <button type="button" onclick={() => (confirming = null)}>Cancel</button>
            <button type="button" class="primary" onclick={() => open(d)}>Open anyway</button>
          </span>
        {:else if done(d)}
          <span class="row">
            <button type="button" onclick={() => open(d)}>Open</button>
            <button type="button" onclick={() => act('downloads.showInFolder', d)}>Show in folder</button>
          </span>
        {/if}
      </li>
    {:else}
      <!-- UI-009: the last recent download was removed meanwhile; the panel says so instead of being blank. -->
      {#if loaded && !message}<li class="none">No recent downloads</li>{/if}
    {/each}
  </ul>
  {#if message}<p class="msg" role="alert">{message}</p>{/if}
  <button type="button" class="all" onclick={all}>All downloads</button>
</div>

<style>
  .pop {
    position: absolute;
    z-index: 10;
    top: calc(100% + var(--space-1));
    right: var(--space-2);
    left: var(--space-2);
    max-width: 320px;
    margin-left: auto;
    padding: var(--space-2);
    border: var(--border-w) solid var(--border-strong);
    border-radius: var(--radius-lg);
    background: var(--surface);
    box-shadow: var(--shadow-popover);
  }
  .pop:focus-visible {
    outline: none; /* The panel itself takes focus on open; its buttons show the ring. */
  }
  ul,
  li {
    grid-template-columns: minmax(0, 1fr); /* Long file names ellipsize instead of widening the panel. */
  }
  ul {
    display: grid;
    gap: var(--space-1);
    margin: 0;
    padding: 0;
    list-style: none;
  }
  .none {
    color: var(--text-secondary);
  }
  li {
    display: grid;
    gap: 2px;
    padding: var(--space-1) var(--space-2);
    border-radius: var(--radius-md);
  }
  li:hover {
    background: var(--surface-hover);
  }
  .name {
    overflow: hidden;
    text-overflow: ellipsis;
    white-space: nowrap;
    font-weight: var(--weight-medium);
  }
  .status,
  .msg {
    color: var(--text-secondary);
    font-size: var(--text-xs);
  }
  .warn {
    color: var(--warning);
    font-size: var(--text-xs);
  }
  .bar {
    height: 3px;
    border-radius: var(--radius-full);
    background: var(--skeleton);
    overflow: hidden;
  }
  .bar span {
    display: block;
    height: 100%;
    background: var(--accent);
  }
  .bar .unknown {
    opacity: 0.4;
  }
  .row {
    display: flex;
    gap: var(--space-1);
  }
  button {
    height: 24px;
    padding: 0 var(--space-2);
    border-radius: var(--radius-md);
    font-size: var(--text-sm);
  }
  button:hover {
    background: var(--surface-pressed);
  }
  .primary {
    background: var(--accent);
    color: var(--accent-text);
  }
  .all {
    width: 100%;
    margin-top: var(--space-1);
    color: var(--accent);
    text-align: left;
  }
  .msg {
    margin: var(--space-1) var(--space-2);
  }
</style>
