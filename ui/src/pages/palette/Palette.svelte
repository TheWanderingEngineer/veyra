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
    shortcutGroups,
    specsOf,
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
  // Settings rows and intent search (UI-023), a lazy chunk loaded when the palette opens.
  let intent = $state.raw<typeof import('./intent') | null>(null);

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
        out = rankRows(intent?.settings ?? [], q);
        break;
      case '?':
        return [info('ai', 'Ask AI is not available yet', 'The AI assistant is not part of Veyra yet')];
      default:
        out = q ? rankRows([...commands, ...sends, ...tabRows(listing.tabs), ...(intent?.settings ?? []), ...profiles, ...remote], q) : rankRows(commands, '');
    }
    if (intent && q) out = intent.withIntents(out, [...commands, ...intent.settings], listing, prefix, q);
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
    void import('./intent').then((m) => (intent = m));
    loadListing().then(
      (l) => (listing = l),
      (e: unknown) => (status = `Could not load commands: ${e instanceof Error ? e.message : String(e)}`),
    );
    void closedRows().then((r) => (closed = r));
    void profileRows().then((r) => (profiles = r));
    if (!isPrivate) void sendRows().then((r) => (sends = r));
    // The window follows the content's height (the browser clamps it). The layout height, not the drawn one: the
    // entry animation scales the sheet.
    let last = 0;
    const observer = new ResizeObserver(() => {
      const h = root?.offsetHeight ?? 0;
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

  // KEY-002: the palette's own keys follow the user's keys for "Command palette" and "Search tabs" (lib/keys.ts, a
  // small lazy chunk; the defaults until it and the listing are in).
  let keys: typeof import('../../lib/keys') | null = null;
  void import('../../lib/keys').then((m) => (keys = m));
  const own = (e: KeyboardEvent, id: string, key: string): boolean =>
    keys && listing ? keys.matchesAny(e, specsOf(listing, id)) : (e.ctrlKey || e.metaKey) && e.shiftKey && e.key.toLowerCase() === key;

  function onKeydown(e: KeyboardEvent): void {
    const n = rows.length;
    if (own(e, 'palette.open', 'p')) {
      e.preventDefault();
      void bridge.call('palette.close');
    } else if (own(e, 'tab.search', 'a')) {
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

  // Glyphs on Veyra's 24 grid: one per kind of row, and per category for commands (the category is also the row's hint).
  const KIND: Record<Kind, [label: string, path: string]> = {
    cmd: ['', 'M9 6l6 6-6 6'],
    tab: ['Tab', 'M3 5h18v14H3zM3 9h18'],
    closed: ['Closed', 'M4 12a8 8 0 1 0 2.4-5.7M4 4v4h4'],
    bookmark: ['Bookmark', 'M7 4h10v16l-5-4-5 4z'],
    history: ['History', 'M12 8v4l3 2M12 20a8 8 0 1 1 0-16 8 8 0 0 1 0 16z'],
    setting: ['Setting', 'M4 7h9M17 7h3M4 17h3M11 17h9M15 5v4M9 15v4'],
    profile: ['Profile', 'M12 12a4 4 0 1 0 0-8 4 4 0 0 0 0 8zM5 20a7 7 0 0 1 14 0'],
    info: ['', 'M12 8h.01M12 11v5'],
  };
  const CATEGORY: Record<string, string> = {
    Tabs: 'M8 4h12v12M4 8h12v12H4z',
    Window: KIND.tab[1],
    Navigation: 'M5 12h14M13 6l6 6-6 6',
    Page: 'M6 3h8l4 4v14H6zM14 3v4h4',
    Pages: 'M4 6h16M4 12h16M4 18h10',
    Appearance: 'M12 21a9 9 0 1 1 0-18 9 9 0 0 1 0 18zM12 3v18M12 8l5-3M12 13l8-4M12 18l7-3',
    Bookmarks: KIND.bookmark[1],
    History: KIND.history[1],
    Tools: KIND.setting[1],
    Help: 'M12 21a9 9 0 1 1 0-18 9 9 0 0 1 0 18zM9.5 9.5a2.5 2.5 0 1 1 3.5 2.3c-.6.3-1 .9-1 1.6v.6M12 17h.01',
  };
  const SEARCH = 'M11 18a7 7 0 1 1 0-14 7 7 0 0 1 0 14zM20 20l-4-4';
  const glyph = (row: Row) =>
    row.kind === 'cmd' ? (CATEGORY[row.detail] ?? KIND.cmd[1]) : row.key === 'info:none' || row.key === 'info:hint' ? SEARCH : KIND[row.kind][1];
  /** "Ctrl+Shift+T" as one key cap per key ("Ctrl++" keeps its plus). */
  const caps = (k: string) => k.split(/\+(?=.)/);
</script>

<div class="palette" bind:this={root}>
  <div class="field">
    <svg class="glass" width="18" height="18" viewBox="0 0 24 24" aria-hidden="true"><path d={SEARCH} /></svg>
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
            <span class="kbds">{#each c.keys as k (k)}<span class="combo">{#each caps(k) as p, j (j)}<kbd>{p}</kbd>{/each}</span>{/each}</span>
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
          <svg class="icon" width="16" height="16" viewBox="0 0 24 24" aria-hidden="true"><path d={glyph(row)} /></svg>
          <span class="text">
            <span class="title">{row.title}</span>
            {#if row.detail}<span class="detail">{row.detail}</span>{/if}
          </span>
          {#each row.keys as k (k)}<span class="combo">{#each caps(k) as p, j (j)}<kbd>{p}</kbd>{/each}</span>{/each}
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
    {#if status}<span class="status" role="status">{status}</span>{:else}<span class="hint" aria-hidden="true"><kbd>↑</kbd><kbd>↓</kbd><kbd>↵</kbd><kbd>Esc</kbd></span>{/if}
  </footer>
</div>

<style>
  /* The palette is its own small window (app/core/palette_window.cc): the window is the sheet, so the page fills it.
     A raised surface; the finishes give it their surface light (public/finish.css `.palette`, which replaces its
     box-shadow: the edge is a border). */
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
    box-shadow: var(--rim), var(--shadow-3);
    font-size: var(--text-md);
    user-select: none;
    transform-origin: 50% 0;
    animation: arrive var(--motion-standard) var(--ease-spring) both;
  }
  @keyframes arrive {
    from {
      opacity: 0;
      scale: 0.97;
    }
  }

  /* The field: no box of its own, the sheet is the field. */
  .field {
    display: flex;
    align-items: center;
    gap: var(--space-3);
    height: 52px;
    padding: 0 var(--space-4) 0 18px;
    border-bottom: var(--border-w) solid var(--border);
  }
  svg {
    flex: none;
    fill: none;
    stroke: currentColor;
    stroke-width: 1.75;
    stroke-linecap: round;
    stroke-linejoin: round;
  }
  .glass {
    color: var(--text-secondary);
  }
  input {
    flex: 1;
    min-width: 0;
    height: 100%;
    padding: 0;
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

  /* Results: rows in the sidebar's language (36 px, 7 px corners). */
  ul,
  .keys {
    max-height: 392px;
    margin: 0;
    padding: 6px;
    overflow-y: auto;
    list-style: none;
    scrollbar-width: thin;
    scrollbar-color: var(--border-strong) transparent;
  }
  li {
    display: flex;
    align-items: center;
    gap: 10px;
    height: 36px;
    padding: 0 var(--space-2) 0 10px;
    border-radius: var(--radius-md);
    color: var(--text-primary);
    cursor: default;
    transition: background-color var(--motion-micro) var(--ease-out);
  }
  li .icon {
    color: var(--text-secondary);
    transition: color var(--motion-micro) var(--ease-out);
  }
  li[aria-selected='true'] {
    background: var(--surface-hover);
    transition-duration: var(--motion-instant);
  }
  li[aria-selected='true'] .icon {
    color: var(--accent);
    transition-duration: var(--motion-instant);
  }
  li:active:not(.info) {
    background: var(--surface-pressed);
  }
  .text {
    display: flex;
    flex: 1;
    align-items: baseline;
    gap: var(--space-2);
    min-width: 0;
  }
  .title,
  .detail {
    overflow: hidden;
    white-space: nowrap;
    text-overflow: ellipsis;
  }
  .detail {
    flex: 1 1 0;
    min-width: 40px;
    color: var(--text-secondary);
    font-size: var(--text-sm);
  }
  .combo,
  .kbds,
  .hint {
    display: flex;
    flex: none;
    gap: 3px;
  }
  kbd {
    min-width: 20px;
    height: 20px;
    padding: 0 5px;
    border-radius: var(--radius-sm);
    background: color-mix(in oklab, var(--text-primary) 4%, transparent);
    box-shadow:
      inset 0 0 0 var(--border-w) var(--border),
      inset 0 -1px 0 var(--border);
    color: var(--text-secondary);
    font: var(--weight-medium) var(--text-xs) / 20px var(--font-ui);
    font-variant-numeric: tabular-nums;
    text-align: center;
  }
  .kind {
    flex: none;
    min-width: 64px;
    color: var(--text-tertiary);
    font-size: var(--text-sm);
    text-align: right;
  }

  /* One row that says why the list is empty (no match, loading, failed, a hint): a quiet empty state. */
  li.info {
    flex-direction: column;
    justify-content: center;
    gap: 6px;
    height: 132px;
    color: var(--text-secondary);
    text-align: center;
  }
  li.info[aria-selected='true'] {
    background: none;
  }
  li.info .icon {
    width: 36px;
    height: 36px;
    margin-bottom: 4px;
    padding: 9px;
    border-radius: var(--radius-full);
    background: var(--surface-hover);
    color: var(--text-secondary);
  }
  li.info .text {
    flex: none;
    flex-direction: column;
    align-items: center;
    gap: 2px;
  }
  li.info .title {
    color: var(--text-primary);
    font-size: var(--text-lg);
    font-weight: var(--weight-medium);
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

  /* The shortcut list: category labels 12 px medium, quiet; rows with key caps on the right. */
  h2,
  .empty {
    color: var(--text-secondary);
    font-size: var(--text-sm);
    font-weight: var(--weight-medium);
  }
  h2 {
    margin: 14px 10px 4px;
  }
  h2:first-child {
    margin-top: 6px;
  }
  .key-row {
    display: flex;
    align-items: center;
    justify-content: space-between;
    gap: var(--space-3);
    height: 32px;
    padding: 0 var(--space-2) 0 10px;
    border-radius: var(--radius-md);
  }
  .kbds {
    gap: var(--space-2);
  }
  .empty {
    margin: var(--space-6) var(--space-4);
    text-align: center;
  }

  footer {
    display: flex;
    align-items: center;
    justify-content: space-between;
    gap: var(--space-2);
    height: 38px;
    padding: 0 var(--space-3) 0 6px;
    border-top: var(--border-w) solid var(--border);
    background: color-mix(in oklab, var(--surface), var(--text-primary) 2.5%);
  }
  .chips {
    display: flex;
    gap: 2px;
    overflow: hidden;
  }
  footer button {
    height: 26px;
    padding: 0 var(--space-2);
    border: 0;
    border-radius: var(--radius-sm);
    background: transparent;
    color: var(--text-secondary);
    font-size: var(--text-xs);
    white-space: nowrap;
    transition:
      background-color var(--motion-micro) var(--ease-out),
      color var(--motion-micro) var(--ease-out),
      scale var(--motion-standard) var(--ease-spring);
  }
  footer button:hover {
    background: var(--surface-hover);
    color: var(--text-primary);
    transition-duration: var(--motion-instant);
  }
  footer button:active {
    scale: 0.96;
  }
  footer button.on {
    background: var(--surface);
    box-shadow: var(--rim), var(--shadow-1);
    color: var(--text-primary);
  }
  footer b {
    display: inline-block;
    min-width: 1ch;
    color: var(--text-tertiary);
    font-weight: var(--weight-semibold);
  }
  .on b {
    color: var(--accent);
  }
  .hint kbd {
    min-width: 18px;
    height: 18px;
    line-height: 18px;
    font-size: var(--text-2xs);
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
