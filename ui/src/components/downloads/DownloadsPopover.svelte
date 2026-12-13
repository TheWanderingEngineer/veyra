<script lang="ts">
  // The downloads indicator's popover (lazily loaded by DownloadsButton): the latest downloads with open / show in
  // folder, and "All downloads" (veyra://downloads/ in a new tab). Risky file types need a confirmation (DL-004);
  // a held download (DL-010) says why and offers Keep / Discard.
  import { onMount } from 'svelte';
  import { dismissible } from '../../lib/dismiss';
  import { call, onFeatureEvent, send } from '../../lib/store.svelte';
  import { fraction, heldMessage, merge, parseChanged, parseList, statusText, type Download } from './model';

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

  async function act(cmd: string, d: Download, extra: Record<string, unknown> = {}, close = true): Promise<void> {
    try {
      await call(cmd, { id: d.id, ...extra });
      if (close) onclose();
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
  <div class="head" aria-hidden="true">Downloads</div>
  <ul>
    {#each items as d (d.id)}
      {@const f = fraction(d)}
      {@const running = d.state === 'in_progress' || d.state === 'paused'}
      <li class:running class:held={!!d.held}>
        <span class="file" aria-hidden="true">
          <svg class="icon" width="16" height="16" viewBox="0 0 24 24"><path d="M7 3.5h6.5L18 8v11.5a1 1 0 0 1-1 1H7a1 1 0 0 1-1-1v-15a1 1 0 0 1 1-1z" /><path d="M13.5 3.5V8H18" /></svg>
          <span class="ext">{(d.fileName.match(/\.([a-z0-9]{1,4})$/i)?.[1] ?? '').toUpperCase()}</span>
        </span>
        <span class="body">
          <span class="name" title={d.fileName}>{d.fileName}</span>
          {#if running}
            <span class="bar"><span style:width={f === null ? '100%' : `${f * 100}%`} class:unknown={f === null}></span></span>
          {/if}
          <span class="status">{statusText(d)}</span>
          {#if d.held}
            <span class="warn">{heldMessage(d)}</span>
            <span class="row">
              <button type="button" class="primary" onclick={() => act('downloads.discard', d, {}, false)}>Discard</button>
              <button type="button" onclick={() => act('downloads.keep', d, {}, false)}>Keep</button>
            </span>
          {:else if confirming === d.id}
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
        </span>
      </li>
    {:else}
      <!-- UI-009: the last recent download was removed meanwhile; the panel says so instead of being blank. -->
      {#if loaded && !message}<li class="none">No recent downloads</li>{/if}
    {/each}
  </ul>
  {#if message}<p class="msg" role="alert">{message}</p>{/if}
  <button type="button" class="all" onclick={all}>
    <span>All downloads</span>
    <svg class="icon" width="14" height="14" viewBox="0 0 24 24" aria-hidden="true"><path d="M9 6l6 6-6 6" /></svg>
  </button>
</div>

<style>
  /* A raised sheet under the navigation row, growing from the downloads button: rows like tab rows (a file tile,
     the name, a progress line, the status), Open / Show in folder as small keys, a quiet link to the full list. */
  .pop {
    position: absolute;
    z-index: 10;
    top: calc(100% + var(--space-1));
    right: var(--space-2);
    left: var(--space-2);
    max-width: 320px;
    margin-left: auto;
    padding: var(--space-1);
    border: var(--border-w) solid var(--border);
    border-radius: var(--radius-lg);
    background: var(--surface-raised);
    box-shadow: var(--rim), var(--shadow-popover);
    transform-origin: calc(100% - 92px) 0;
    container-type: inline-size;
  }
  .pop:focus-visible {
    outline: none; /* The panel itself takes focus on open; its buttons show the ring. */
  }
  .head {
    margin: 0;
    padding: 8px 10px 4px;
    font-size: var(--text-base);
    font-weight: var(--weight-semibold);
    letter-spacing: -0.005em;
  }
  ul {
    display: grid;
    grid-template-columns: minmax(0, 1fr); /* Long file names ellipsize instead of widening the panel. */
    gap: 2px;
    margin: 0;
    padding: 0;
    list-style: none;
  }
  .none {
    padding: var(--space-3) 10px;
    color: var(--text-secondary);
    font-size: var(--text-sm);
  }
  li:not(.none) {
    display: flex;
    align-items: flex-start;
    gap: 10px;
    min-width: 0;
    padding: 6px var(--space-2);
    border-radius: var(--radius-md);
    transition: background-color var(--motion-micro) var(--ease-standard);
  }
  li:not(.none):hover {
    background: var(--surface-hover);
    transition-duration: var(--motion-instant);
  }
  .file {
    position: relative;
    display: grid;
    flex: none;
    place-items: center;
    width: 32px;
    height: 32px;
    border-radius: var(--radius-md);
    background: light-dark(rgb(19 18 26 / 0.05), rgb(247 247 250 / 0.07));
    box-shadow: inset 0 0 0 var(--border-w) var(--border);
    color: var(--text-secondary);
  }
  .running .file {
    color: var(--accent);
  }
  .held .file {
    color: var(--warning);
  }
  .ext {
    position: absolute;
    bottom: 3px;
    max-width: 28px;
    overflow: hidden;
    font-size: 7px;
    font-weight: var(--weight-semibold);
    letter-spacing: 0.02em;
    line-height: 1;
  }
  .ext:empty {
    display: none;
  }
  .file:has(.ext:not(:empty)) .icon {
    translate: 0 -3px;
  }
  .body {
    display: grid;
    grid-template-columns: minmax(0, 1fr);
    flex: 1;
    gap: 2px;
    min-width: 0;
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
    font-variant-numeric: tabular-nums;
  }
  .warn {
    color: var(--warning);
    font-size: var(--text-xs);
  }
  .bar {
    height: 4px;
    margin: 3px 0 2px;
    border-radius: var(--radius-full);
    background: light-dark(rgb(19 18 26 / 0.08), rgb(247 247 250 / 0.1));
    overflow: hidden;
  }
  .bar span {
    display: block;
    height: 100%;
    border-radius: inherit;
    background: var(--accent);
  }
  .bar .unknown {
    opacity: 0.4;
  }
  .row {
    display: flex;
    flex-wrap: wrap;
    gap: var(--space-1);
    margin-top: 4px;
  }
  button {
    height: 24px;
    padding: 0 var(--space-2);
    border: var(--border-w) solid var(--border-strong);
    border-radius: var(--radius-sm);
    background: var(--surface-raised);
    font-size: var(--text-xs);
    font-weight: var(--weight-medium);
    transition:
      background-color var(--motion-micro) var(--ease-standard),
      scale var(--motion-standard) var(--ease-spring);
  }
  button:hover {
    background: color-mix(in oklab, var(--surface-raised), var(--text-primary) 6%);
    transition-duration: var(--motion-instant), var(--motion-standard);
  }
  button:active {
    scale: 0.96;
  }
  .primary {
    border-color: transparent;
    background: var(--accent);
    color: var(--accent-text);
  }
  .primary:hover {
    background: var(--accent);
    filter: brightness(1.08);
  }
  .all {
    display: flex;
    align-items: center;
    width: 100%;
    height: 30px;
    margin-top: 2px;
    padding: 0 10px;
    border: 0;
    border-radius: var(--radius-md);
    background: none;
    color: var(--text-secondary);
    font-size: var(--text-sm);
    font-weight: var(--weight-regular);
  }
  .all span {
    flex: 1;
    text-align: left;
  }
  .all .icon {
    color: var(--text-tertiary);
  }
  .all:hover {
    background: var(--surface-hover);
    color: var(--text-primary);
  }
  .msg {
    margin: var(--space-1) 10px;
  }
  /* The narrowest sidebar: the names get the room of the file tiles. */
  @container (max-width: 200px) {
    .file {
      display: none;
    }
  }
  /* The button that opened this, while it is open (in this lazy chunk, so it costs the startup CSS nothing). */
  :global(.dl > .icon-button[aria-expanded='true']) {
    background: var(--surface-pressed);
    color: var(--text-primary);
  }
</style>