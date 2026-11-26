<script lang="ts">
  // veyra://palette/ (KEY-003, KEY-004, KEY-007, TAB-009): keyboard-first command palette in its own overlay window.
  // Type to filter, Up/Down to choose, Enter runs (Shift+Enter opens a page in the current tab), Esc or a click
  // elsewhere closes (handled by the browser). Prefixes: > commands, @ tabs, * bookmarks, # history, / settings.
  import { onMount, tick, untrack } from 'svelte';
  import {
    bookmarkRows,
    bridge,
    closedRows,
    commandRows,
    historyRows,
    info,
    loadListing,
    PREFIXES,
    profileRows,
    sendRows,
    rankRows,
    settingRows,
    shortcutGroups,
    splitQuery,
    tabRows,
    type Kind,
    type Listing,
    type Row,
  } from './model';

  let { mode, isPrivate }: { mode: 'all' | 'tabs' | 'keys'; isPrivate: boolean } = $props();

  // The start mode only seeds the field; the user changes it from there.
  const start = untrack(() => mode);
  let text = $state(start === 'tabs' ? '@' : '');
  let view = $state<'list' | 'keys'>(start === 'keys' ? 'keys' : 'list');
  let listing = $state.raw<Listing | null>(null);
  let closed = $state.raw<Row[]>([]);
  let profiles = $state.raw<Row[]>([]);
  /** "Send tab to <device>" (SYNC-012). */
  let sends = $state.raw<Row[]>([]);
  let remote = $state.raw<Row[]>([]);
  let status = $state('');
  let sel = $state(0);
  let input: HTMLInputElement | undefined = $state();
  let root: HTMLDivElement | undefined = $state();

  const parsed = $derived(splitQuery(text));

  const rows = $derived.by((): Row[] => {
    // UI-009: a failed listing says so instead of "Loading…" forever (the reason is in the footer).
    if (!listing) return [status ? info('failed', 'Commands could not be loaded', 'Press Esc and open the palette again') : info('loading', 'Loading…')];
    const { prefix, q } = parsed;
    const commands = commandRows(listing);
    let out: Row[];
    switch (prefix) {
      case '>':
        out = rankRows([...commands, ...sends], q);
        break;
      case '@':
        out = rankRows([...tabRows(listing.tabs), ...closed], q);
        break;
      case '*':
        if (!q) return [info('hint', 'Type to search bookmarks')];
        out = rankRows(remote, q);
        break;
      case '#':
        out = rankRows(remote, q);
        break;
      case '/':
        out = rankRows(settingRows(), q);
        break;
      case '?':
        return [info('ai', 'Ask AI is not available yet', 'The AI assistant is not part of Veyra yet')];
      default:
        out = q ? rankRows([...commands, ...sends, ...tabRows(listing.tabs), ...settingRows(), ...profiles, ...remote], q) : rankRows(commands, '');
    }
    return out.length ? out : [info('none', q ? 'No results' : 'Nothing here yet')];
  });

  const groups = $derived(listing && view === 'keys' ? shortcutGroups(listing, text.trim()) : []);

  // Bookmarks and history follow the query (debounced; stale replies are dropped).
  let seq = 0;
  $effect(() => {
    const { prefix, q } = parsed;
    const mine = ++seq;
    const fetch = (): Promise<Row[]> => {
      if (prefix === '*') return bookmarkRows(q);
      if (prefix === '#') return historyRows(q);
      if (prefix === '' && q.length >= 2) return Promise.all([bookmarkRows(q), historyRows(q)]).then(([b, h]) => [...b, ...h]);
      return Promise.resolve([]);
    };
    const timer = setTimeout(() => void fetch().then((r) => mine === seq && (remote = r)), prefix === '#' && !q ? 0 : 120);
    return () => clearTimeout(timer);
  });

  // A new query selects the best match again.
  $effect(() => {
    void text;
    sel = 0;
  });

  $effect(() => {
    document.getElementById(`opt-${sel}`)?.scrollIntoView({ block: 'nearest' });
  });

  onMount(() => {
    input?.focus();
    loadListing().then(
      (l) => (listing = l),
      (e: unknown) => (status = `Could not load commands: ${e instanceof Error ? e.message : String(e)}`),
    );
    void closedRows().then((r) => (closed = r));
    void profileRows().then((r) => (profiles = r));
    if (!isPrivate) void sendRows().then((r) => (sends = r));
    // The window follows the content's height (the browser clamps it).
    let last = 0;
    const observer = new ResizeObserver(() => {
      const h = Math.ceil(root?.getBoundingClientRect().height ?? 0);
      if (h && h !== last) {
        last = h;
        void bridge.call('palette.resize', { height: h }).catch(() => {});
      }
    });
    if (root) observer.observe(root);
    return () => observer.disconnect();
  });

  async function run(row: Row | undefined, current = false): Promise<void> {
    if (!row) return;
    // Commands that only change what the palette shows.
    if (row.key === 'cmd:tab.search') return setPrefix('@');
    if (row.key === 'cmd:palette.shortcuts') {
      view = 'keys';
      text = '';
      return;
    }
    if (!row.act) return;
    try {
      await row.act(current);
    } catch (e) {
      status = e instanceof Error ? e.message : String(e);
    }
  }

  async function setPrefix(p: string): Promise<void> {
    view = 'list';
    text = p + parsed.q;
    await tick();
    input?.focus();
  }

  function onKeydown(e: KeyboardEvent): void {
    const n = rows.length;
    const mod = e.ctrlKey || e.metaKey;
    if (mod && e.shiftKey && e.key.toLowerCase() === 'p') {
      e.preventDefault();
      void bridge.call('palette.close');
    } else if (mod && e.shiftKey && e.key.toLowerCase() === 'a') {
      e.preventDefault();
      void setPrefix('@');
    } else if (e.key === 'ArrowDown' || e.key === 'ArrowUp' || e.key === 'PageDown' || e.key === 'PageUp') {
      e.preventDefault();
      const step = e.key.startsWith('Page') ? 8 : 1;
      const dir = e.key === 'ArrowDown' || e.key === 'PageDown' ? step : -step;
      // The shortcut list has no selection: the keys scroll it.
      if (view === 'keys') document.getElementById('palette-list')?.scrollBy(0, dir * 31);
      else sel = step === 1 ? (sel + dir + n) % n : Math.max(0, Math.min(n - 1, sel + dir));
    } else if (e.key === 'Enter') {
      e.preventDefault();
      if (view === 'list') void run(rows[sel], e.shiftKey);
    } else if (e.key === 'Tab') {
      e.preventDefault(); // Focus stays in the field.
    } else if (e.key === 'Backspace' && !text && view === 'keys') {
      view = 'list';
    }
  }

  const KIND: Record<Kind, [label: string, path: string]> = {
    cmd: ['', 'M9 6l6 6-6 6'],
    tab: ['Tab', 'M4 6h16v12H4zM4 10h16'],
    closed: ['Closed', 'M4 12a8 8 0 1 0 2.4-5.7M4 4v4h4'],
    bookmark: ['Bookmark', 'M7 4h10v16l-5-4-5 4z'],
    history: ['History', 'M12 8v4l3 2M12 20a8 8 0 1 1 0-16 8 8 0 0 1 0 16z'],
    setting: ['Setting', 'M4 7h9M17 7h3M4 17h3M11 17h9M15 5v4M9 15v4'],
    profile: ['Profile', 'M12 12a4 4 0 1 0 0-8 4 4 0 0 0 0 8zM5 20a7 7 0 0 1 14 0'],
    info: ['', 'M12 8h.01M12 11v5'],
  };
</script>

<div class="palette" bind:this={root}>
  <div class="field">
    <svg class="glass" width="16" height="16" viewBox="0 0 24 24" aria-hidden="true"><path d="M11 18a7 7 0 1 1 0-14 7 7 0 0 1 0 14zM20 20l-4-4" /></svg>
    <input
      id="palette-input"
      bind:this={input}
      bind:value={text}
      onkeydown={onKeydown}
      type="text"
      role="combobox"
      aria-label={view === 'keys' ? 'Filter keyboard shortcuts' : 'Command palette'}
      aria-expanded="true"
      aria-controls="palette-list"
      aria-autocomplete="list"
      aria-activedescendant={view === 'list' ? `opt-${sel}` : undefined}
      autocomplete="off"
      spellcheck="false"
      placeholder={view === 'keys' ? 'Filter keyboard shortcuts' : 'Search commands, tabs, bookmarks, history, settings'}
    />
    {#if isPrivate}<span class="badge">Private</span>{/if}
  </div>

  {#if view === 'keys'}
    <div id="palette-list" class="keys" role="list" aria-label="Keyboard shortcuts">
      {#each groups as g (g.category)}
        <h2>{g.category}</h2>
        {#each g.rows as c (c.id)}
          <div class="key-row" role="listitem">
            <span>{c.title}</span>
            <span class="kbds">{#each c.keys as k (k)}<kbd>{k}</kbd>{/each}</span>
          </div>
        {/each}
      {:else}
        <p class="empty">No shortcuts match</p>
      {/each}
    </div>
  {:else}
    <ul id="palette-list" role="listbox" aria-label="Results">
      {#each rows as row, i (row.key)}
        <!-- The keyboard drives the list from the field (combobox + aria-activedescendant); clicks are a shortcut. -->
        <!-- svelte-ignore a11y_click_events_have_key_events -->
        <li
          id="opt-{i}"
          role="option"
          aria-selected={i === sel}
          aria-disabled={!row.act}
          data-key={row.key}
          class:info={!row.act}
          onmousemove={() => (sel = i)}
          onclick={(e) => void run(row, e.shiftKey)}
        >
          <svg class="icon" width="16" height="16" viewBox="0 0 24 24" aria-hidden="true"><path d={KIND[row.kind][1]} /></svg>
          <span class="text" class:inline={row.kind === 'cmd'}>
            <span class="title">{row.title}</span>
            {#if row.detail}<span class="detail">{row.detail}</span>{/if}
          </span>
          {#each row.keys as k (k)}<kbd>{k}</kbd>{/each}
          {#if KIND[row.kind][0]}<span class="kind">{KIND[row.kind][0]}</span>{/if}
        </li>
      {/each}
    </ul>
  {/if}

  <footer>
    <span class="chips" role="group" aria-label="Search in">
      {#each PREFIXES as { p, label } (p)}
        <button type="button" tabindex="-1" class:on={view === 'list' && parsed.prefix === p} title={label} onclick={() => void setPrefix(p)}
          ><b>{p}</b> {label}</button
        >
      {/each}
    </span>
    {#if status}<span class="status" role="status">{status}</span>{:else}<span class="hint">↑↓ ↵ Esc</span>{/if}
  </footer>
</div>

<style>
  :global(html.palette-page),
  :global(html.palette-page body) {
    height: auto;
    min-height: 0;
    overflow: hidden;
    background: var(--surface);
  }
  .palette {
    display: flex;
    flex-direction: column;
    border: var(--border-w) solid var(--border-strong);
    background: var(--surface);
    font-size: var(--text-md);
    user-select: none;
  }
  .field {
    display: flex;
    align-items: center;
    gap: var(--space-2);
    height: 48px;
    padding: 0 var(--space-4);
    border-bottom: var(--border-w) solid var(--border);
  }
  .glass,
  .icon {
    flex: none;
    fill: none;
    stroke: var(--text-secondary);
    stroke-width: 1.8;
    stroke-linecap: round;
    stroke-linejoin: round;
  }
  input {
    flex: 1;
    min-width: 0;
    height: 100%;
    border: 0;
    background: transparent;
    font-size: var(--text-lg);
  }
  input::placeholder {
    color: var(--text-secondary);
  }
  input:focus-visible {
    outline: none;
  }
  .badge {
    padding: 2px var(--space-2);
    border-radius: var(--radius-full);
    background: var(--private-bg, var(--accent));
    color: var(--private-fg, var(--accent-text));
    font-size: var(--text-xs);
    font-weight: var(--weight-semibold);
  }
  ul,
  .keys {
    max-height: 392px;
    margin: 0;
    padding: var(--space-1);
    overflow-y: auto;
    list-style: none;
  }
  ul::-webkit-scrollbar,
  .keys::-webkit-scrollbar {
    width: 10px;
  }
  ul::-webkit-scrollbar-thumb,
  .keys::-webkit-scrollbar-thumb {
    border: 3px solid transparent;
    border-radius: var(--radius-full);
    background: var(--border-strong) padding-box;
  }
  li {
    display: flex;
    align-items: center;
    gap: var(--space-3);
    min-height: 36px;
    padding: var(--space-1) var(--space-3);
    border-radius: var(--radius-md);
    cursor: default;
  }
  li[aria-selected='true'] {
    background: var(--tab-active);
  }
  li[aria-selected='true'] .icon {
    stroke: var(--accent);
  }
  li.info {
    color: var(--text-secondary);
  }
  /* UI-009: "Loading…" only when the listing takes longer than 150 ms (no flash on a fast open). */
  li[data-key='info:loading'] {
    animation: appear 1ms 150ms backwards;
  }
  @keyframes appear {
    from {
      visibility: hidden;
    }
  }
  .text {
    display: flex;
    flex: 1;
    flex-direction: column;
    min-width: 0;
  }
  .inline {
    flex-direction: row;
    align-items: baseline;
    gap: var(--space-2);
  }
  .inline .detail {
    flex: none;
  }
  .title,
  .detail {
    overflow: hidden;
    white-space: nowrap;
    text-overflow: ellipsis;
  }
  .detail,
  .kind,
  .hint,
  h2,
  .empty {
    color: var(--text-secondary);
    font-size: var(--text-sm);
  }
  kbd {
    flex: none;
    padding: 1px 6px;
    border: var(--border-w) solid var(--border-strong);
    border-radius: var(--radius-sm);
    background: var(--bg);
    font: var(--weight-medium) var(--text-xs) var(--font-ui);
    color: var(--text-secondary);
  }
  .kind {
    flex: none;
    min-width: 56px;
    text-align: right;
  }
  h2 {
    margin: var(--space-3) var(--space-3) var(--space-1);
    font-weight: var(--weight-semibold);
  }
  .key-row {
    display: flex;
    justify-content: space-between;
    gap: var(--space-3);
    padding: 6px var(--space-3);
  }
  .kbds {
    display: flex;
    gap: var(--space-1);
  }
  .empty {
    margin: var(--space-4);
  }
  footer {
    display: flex;
    align-items: center;
    justify-content: space-between;
    gap: var(--space-2);
    height: 32px;
    padding: 0 var(--space-3);
    border-top: var(--border-w) solid var(--border);
    background: var(--bg);
  }
  .chips {
    display: flex;
    gap: 2px;
    overflow: hidden;
  }
  footer button {
    padding: 2px 6px;
    border: 0;
    border-radius: var(--radius-sm);
    background: transparent;
    color: var(--text-secondary);
    font-size: var(--text-xs);
    white-space: nowrap;
  }
  footer button:hover,
  footer button.on {
    background: var(--surface-hover);
    color: var(--text-primary);
  }
  footer b {
    color: var(--accent);
  }
  .status {
    overflow: hidden;
    color: var(--warning);
    font-size: var(--text-sm);
    white-space: nowrap;
    text-overflow: ellipsis;
  }
  @media (forced-colors: active) {
    li[aria-selected='true'] {
      outline: 2px solid Highlight;
    }
  }
</style>
