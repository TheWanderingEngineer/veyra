<script lang="ts">
  // "Clean up tabs" (TAB-013), a lazy sheet over the tab list (host.ts opens it for the tab.cleanUp command): the
  // shown space's duplicate tabs and the tabs not used for N days, each with a checkbox (all ticked), and "Close
  // selected". The browser chooses what to offer (never pinned, playing, never-sleep or mirrored tabs, nor the active
  // one: docs/bridge/spaces.md); closing is one step of Undo (Ctrl+Z, the notice) and the tabs wait in Recently closed.
  import { onMount, tick } from 'svelte';
  import Favicon from '../Favicon.svelte';
  import { dismissible } from '../../lib/dismiss';
  import { call, ui } from '../../lib/store.svelte';
  import { hostOf } from '../../lib/url';
  import { CLEANUP_DAYS, cleanupSections, idleText, parseCleanup, type CleanupList, type CleanupTab } from './model';

  let { onclose }: { onclose: (returnFocus: boolean) => void } = $props();

  let days = $state(7);
  let list = $state.raw<CleanupList | null>(null);
  let failed = $state(false);
  let unticked = $state(new Set<number>());
  let sheet: HTMLElement | undefined = $state();

  const sections = $derived(list ? cleanupSections(list) : []);
  const offered = $derived(sections.flatMap((s) => s.tabs));
  const chosen = $derived(offered.filter((t) => !unticked.has(t.id)));

  // |fresh|: a new choice of days (every tab ticked again); otherwise the boxes the user unticked stay unticked.
  async function load(fresh = false): Promise<void> {
    failed = false;
    try {
      const r = parseCleanup(await call('spaces.cleanupList', { days }));
      if (!r) throw new Error('bad reply');
      list = r;
      loaded = true;
      if (fresh) unticked = new Set();
    } catch {
      failed = true;
    }
  }

  // Again when the tab list changes under the sheet (a tab closed, the space switched), at most once a frame. Only
  // ui.tabs is tracked (|loaded| and |queued| are plain variables): a reload must not start the next one.
  let queued = false;
  let loaded = false;
  $effect(() => {
    void ui.tabs;
    if (queued || !loaded) return;
    queued = true;
    requestAnimationFrame(() => {
      queued = false;
      void load();
    });
  });

  function toggle(t: CleanupTab): void {
    const next = new Set(unticked);
    if (!next.delete(t.id)) next.add(t.id);
    unticked = next;
  }
  function toggleSection(tabs: CleanupTab[], on: boolean): void {
    const next = new Set(unticked);
    for (const t of tabs) on ? next.delete(t.id) : next.add(t.id);
    unticked = next;
  }

  async function closeChosen(): Promise<void> {
    const ids = chosen.map((t) => t.id);
    if (!ids.length) return;
    try {
      await call('spaces.cleanupClose', { ids });
      onclose(true);
    } catch {
      await load();
    }
  }

  onMount(() => {
    void load().then(() => tick()).then(() => sheet?.focus());
    return dismissible(() => onclose(false));
  });

  const label = (t: CleanupTab) => t.title.trim() || hostOf(t.url) || t.url;
</script>

<!-- svelte-ignore a11y_no_noninteractive_element_interactions -->
<div class="sheet" role="dialog" aria-label="Clean up tabs" tabindex="-1" bind:this={sheet} onkeydown={(e) => e.key === 'Escape' && (e.preventDefault(), e.stopPropagation(), onclose(true))}>
  <header class="head">
    <svg class="hglyph" width="18" height="18" viewBox="0 0 24 24" aria-hidden="true"><path d="M4 7h16M9 7V5h6v2M6 7l1 12h10l1-12M10 11v5M14 11v5" /></svg>
    <h2>Clean up tabs</h2>
    <button type="button" class="icon-btn" aria-label="Close" title="Close (Esc)" onclick={() => onclose(true)}>
      <svg width="14" height="14" viewBox="0 0 24 24" aria-hidden="true"><path d="M7.5 7.5l9 9M16.5 7.5l-9 9" /></svg>
    </button>
  </header>
  <label class="days">
    Not used for
    <!-- (No value={…} on the select: its runtime helper would land in the sidebar's eager chunk.) -->
    <select onchange={(e) => ((days = Number(e.currentTarget.value)), void load(true))}>
      {#each CLEANUP_DAYS as d (d)}<option value={String(d)} selected={d === days}>{d} {d === 1 ? 'day' : 'days'}</option>{/each}
    </select>
  </label>
  <div class="list">
    {#if failed}
      <p class="none">Veyra could not list the tabs. <button type="button" class="link" onclick={() => load(true)}>Try again</button></p>
    {:else if !list}
      <p class="none" aria-live="polite">Looking at your tabs…</p>
    {:else if !offered.length}
      <p class="none" aria-live="polite">Nothing to clean up. No duplicates, and every tab was used in the last {list.days} {list.days === 1 ? 'day' : 'days'}.</p>
    {:else}
      {#each sections as s (s.title)}
        {@const all = s.tabs.every((t) => !unticked.has(t.id))}
        <div class="caption">
          <span>{s.title} · {s.tabs.length}</span>
          <button type="button" class="link" onclick={() => toggleSection(s.tabs, !all)}>{all ? 'Select none' : 'Select all'}</button>
        </div>
        <ul>
          {#each s.tabs as t (t.id)}
            <li>
              <label class="item">
                <input type="checkbox" checked={!unticked.has(t.id)} onchange={() => toggle(t)} />
                <Favicon tab={{ id: t.id, title: t.title, url: t.url, loading: false, favicon: t.favicon }} />
                <span class="text">
                  <span class="title" dir="auto">{label(t)}</span>
                  <span class="meta">{hostOf(t.url)}{t.stale ? ` · ${idleText(t.idleDays)}` : ''}</span>
                </span>
              </label>
            </li>
          {/each}
        </ul>
      {/each}
    {/if}
  </div>
  <footer class="foot">
    <span class="hint">Closed tabs wait in Recently closed.</span>
    <button type="button" class="primary" disabled={!chosen.length} onclick={closeChosen}>
      Close {chosen.length ? (chosen.length === 1 ? '1 tab' : `${chosen.length} tabs`) : 'selected'}
    </button>
  </footer>
</div>

<style>
  .sheet {
    position: absolute;
    inset: 0;
    z-index: 9;
    display: flex;
    flex-direction: column;
    gap: var(--space-2);
    padding: var(--space-2) var(--space-2) 0;
    background: var(--bg);
    box-shadow: inset calc(-1 * var(--border-w)) 0 0 var(--border);
    animation: enter var(--motion-emphasis) var(--ease-glide) both;
  }
  .sheet:focus-visible {
    outline: none;
  }
  @keyframes enter {
    from {
      opacity: 0;
      transform: translateX(-10px);
    }
  }
  @media (prefers-reduced-motion: reduce) {
    .sheet {
      animation: none;
    }
  }
  .head {
    display: flex;
    align-items: center;
    gap: var(--space-1);
    min-height: 32px;
    padding-inline-start: 6px;
  }
  svg {
    fill: none;
    stroke: currentColor;
    stroke-width: 1.6;
    stroke-linecap: round;
    stroke-linejoin: round;
  }
  .hglyph {
    flex: none;
    margin-inline-end: var(--space-1);
    color: var(--accent);
  }
  h2 {
    flex: 1;
    margin: 0;
    font-size: var(--text-base);
    font-weight: var(--weight-semibold);
  }
  .icon-btn {
    display: grid;
    place-items: center;
    width: 28px;
    height: 28px;
    border-radius: var(--radius-md);
    color: var(--text-secondary);
  }
  .icon-btn:hover {
    background: var(--surface-hover);
    color: var(--text-primary);
  }
  .days {
    display: flex;
    align-items: center;
    gap: var(--space-2);
    padding-inline-start: 6px;
    color: var(--text-secondary);
    font-size: var(--text-sm);
  }
  select {
    height: 28px;
    padding: 0 6px;
    border: 0;
    border-radius: var(--radius-md);
    background: var(--surface-hover);
    box-shadow: inset 0 0 0 var(--border-w) var(--border);
    color: var(--text-primary);
    font: inherit;
  }
  .list {
    flex: 1;
    min-height: 0;
    overflow-y: auto;
    scrollbar-width: thin;
  }
  .caption {
    display: flex;
    align-items: baseline;
    justify-content: space-between;
    margin: var(--space-2) 6px var(--space-1);
    color: var(--text-secondary);
    font-size: var(--text-xs);
    font-weight: var(--weight-semibold);
  }
  ul {
    margin: 0;
    padding: 0;
    list-style: none;
  }
  .item {
    display: flex;
    align-items: center;
    gap: var(--space-2);
    min-height: 40px;
    padding: 4px 6px;
    border-radius: var(--radius-md);
    cursor: pointer;
  }
  .item:hover {
    background: var(--surface-hover);
  }
  input[type='checkbox'] {
    flex: none;
    margin: 0;
    accent-color: var(--accent);
  }
  .text {
    display: flex;
    flex-direction: column;
    min-width: 0;
  }
  .title,
  .meta {
    overflow: hidden;
    text-overflow: ellipsis;
    white-space: nowrap;
  }
  .title {
    font-size: var(--text-sm);
  }
  .meta {
    color: var(--text-tertiary);
    font-size: var(--text-xs);
  }
  .none {
    margin: var(--space-3) 6px;
    color: var(--text-secondary);
    font-size: var(--text-sm);
  }
  .link {
    padding: 0;
    border: 0;
    background: none;
    color: var(--accent);
    font: inherit;
    cursor: pointer;
  }
  .foot {
    display: flex;
    align-items: center;
    gap: var(--space-2);
    padding: var(--space-2) 6px;
    border-top: var(--border-w) solid var(--border);
  }
  .hint {
    flex: 1;
    color: var(--text-tertiary);
    font-size: var(--text-xs);
  }
  .primary {
    height: 30px;
    padding: 0 12px;
    border: 0;
    border-radius: var(--radius-md);
    background: var(--accent);
    color: var(--accent-text);
    font: inherit;
    font-size: var(--text-sm);
    font-weight: var(--weight-semibold);
    cursor: pointer;
  }
  .primary:disabled {
    opacity: 0.5;
    cursor: default;
  }
  .icon-btn:focus-visible,
  .primary:focus-visible,
  .link:focus-visible,
  select:focus-visible {
    outline: 2px solid var(--focus-ring);
    outline-offset: 1px;
  }
</style>
