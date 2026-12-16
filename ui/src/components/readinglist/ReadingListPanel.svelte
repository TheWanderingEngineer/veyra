<script lang="ts">
  // The reading list (RL-001..RL-003): a sheet over the sidebar, a lazy chunk mounted by host.ts (main menu, the
  // command readinglist.show and its shortcut, the address field's "In your reading list" button). Unread items
  // first, newest first; read items below, folded until opened. Click opens the page in a new tab (Ctrl/middle click
  // in the background), the book button opens it in the reader (from the offline copy when there is one). Per item:
  // mark read / unread and remove (with Undo). The search field filters titles, sites, addresses and excerpts.
  // Keys: Up/Down move, Enter opens, R reader, M read / unread, Delete removes, Esc clears the search or closes.
  // Data: readinglist.list + readinglist.changed (docs/bridge/readinglist.md).
  import { onMount, tick, untrack } from 'svelte';
  import StatePanel from '../feedback/StatePanel.svelte';
  import { dismissible } from '../../lib/dismiss';
  import { call, onFeatureEvent, ui } from '../../lib/store.svelte';
  import { toast } from '../../lib/toast';
  import { keysOf } from '../../lib/commandKeys.svelte';
  import { hueBucket } from '../../lib/url';
  import { ago, dispositionOf, hostOf, itemMetaParts, itemTitle, parseList, sections, type ReadingItem } from './model';

  let { onclose }: { onclose: (returnFocus: boolean) => void } = $props();

  let items = $state.raw<ReadingItem[] | null>(null);
  let failed = $state(false);
  let query = $state('');
  let showRead = $state(false);
  let now = $state(Date.now());
  let sheet: HTMLElement | undefined = $state();
  let searchEl: HTMLInputElement | undefined = $state();

  async function load(): Promise<void> {
    try {
      items = parseList(await call('readinglist.list'));
      failed = false;
    } catch {
      failed = true;
    }
    now = Date.now();
  }

  $effect(() => onFeatureEvent('readinglist.changed', () => void load()));
  $effect(() => {
    if (ui.connected) untrack(load);
  });
  $effect(() => {
    const t = setInterval(() => (now = Date.now()), 60_000);
    return () => clearInterval(t);
  });

  onMount(() => {
    void tick().then(() => searchEl?.focus());
    return dismissible(() => onclose(false));
  });

  const view = $derived(items ? sections(items, query) : { unread: [], read: [] });
  const searching = $derived(query.trim() !== '');
  const readOpen = $derived(showRead || searching);

  async function open(i: ReadingItem, e?: MouseEvent | KeyboardEvent, reader = false): Promise<void> {
    try {
      await call('readinglist.open', { id: i.id, reader, disposition: dispositionOf(e ?? {}) });
      if (!(e && (e.ctrlKey || e.metaKey || ('button' in e && e.button === 1)))) onclose(false);
    } catch {
      toast('Could not open the item', { kind: 'error' });
    }
  }

  async function setRead(i: ReadingItem, read: boolean): Promise<void> {
    items = items?.map((x) => (x.id === i.id ? { ...x, read, readMs: read ? Date.now() : 0 } : x)) ?? null;
    try {
      await call('readinglist.setRead', { id: i.id, read });
    } catch {
      void load();
    }
  }

  async function remove(i: ReadingItem): Promise<void> {
    items = items?.filter((x) => x.id !== i.id) ?? null;
    try {
      await call('readinglist.remove', { id: i.id });
      toast('Removed from reading list', {
        action: { label: 'Undo', run: () => call('readinglist.add', { url: i.url, title: i.title }).catch(() => {}) },
      });
    } catch {
      void load();
    }
  }

  async function addActive(): Promise<void> {
    if (ui.activeId === null) return;
    try {
      const r = (await call('readinglist.add', { tabId: ui.activeId })) as { created?: unknown };
      toast(r?.created === false ? 'Already in your reading list' : 'Added to reading list');
    } catch {
      toast('This page cannot be saved', { kind: 'error' });
    }
  }
  const activeUrl = $derived(ui.tabs.find((t) => t.id === ui.activeId)?.url ?? '');
  const canAdd = $derived(/^https?:\/\//i.test(activeUrl));

  const rows = () => [...(sheet?.querySelectorAll<HTMLElement>('.row, .fold') ?? [])];
  const itemOf = (el: Element | null): ReadingItem | undefined => {
    const id = el?.closest<HTMLElement>('[data-id]')?.dataset.id;
    return id ? items?.find((x) => x.id === id) : undefined;
  };

  function onKeydown(e: KeyboardEvent): void {
    const all = rows();
    const i = all.indexOf(document.activeElement as HTMLElement);
    const inSearch = e.target === searchEl;
    let next = -1;
    switch (e.key) {
      case 'Escape':
        e.preventDefault();
        if (query && inSearch) query = '';
        else onclose(true);
        return;
      case 'ArrowDown':
        next = Math.min(all.length - 1, i + 1);
        break;
      case 'ArrowUp':
        if (i <= 0) {
          e.preventDefault();
          searchEl?.focus();
          return;
        }
        next = i - 1;
        break;
      case 'Delete':
      case 'r':
      case 'm': {
        if (inSearch) return;
        const it = itemOf(document.activeElement);
        if (!it) return;
        e.preventDefault();
        if (e.key === 'Delete') {
          void remove(it);
          all[Math.min(i + 1, all.length - 1)]?.focus();
        } else if (e.key === 'r') void open(it, undefined, true);
        else void setRead(it, !it.read);
        return;
      }
      default:
        return;
    }
    e.preventDefault();
    all[next]?.focus();
  }

  const GLYPH = 'M7 4.5h10a1 1 0 0 1 1 1v14l-6-3.6-6 3.6v-14a1 1 0 0 1 1-1z';
  const mac = /mac/i.test(navigator.platform);
  // KEY-002: the user's own keys once known.
  const saveKey = $derived(keysOf('readinglist.add', { text: mac ? '⇧⌘D' : 'Ctrl+Shift+D', aria: '' })?.text);
</script>

{#snippet row(i: ReadingItem)}
  <li class="item" class:done={i.read} data-id={i.id}>
    <button
      type="button"
      class="row"
      title={`${itemTitle(i)}\n${i.url}`}
      onclick={(e) => open(i, e)}
      onauxclick={(e) => e.button === 1 && open(i, e)}
      onmousedown={(e) => e.button === 1 && e.preventDefault()}
    >
      <span class="mono mono-{hueBucket(hostOf(i.url) || i.title)}" aria-hidden="true">{(i.site || hostOf(i.url) || '?').slice(0, 1).toUpperCase()}</span>
      <span class="words">
        <span class="title" dir={i.dir || 'auto'}>{itemTitle(i)}</span>
        <span class="meta">{#each itemMetaParts(i) as part, k (k)}{#if k}&nbsp;·&nbsp;{/if}<bdi>{part}</bdi>{/each}{#if !searching && !i.read}<span class="when">&nbsp;·&nbsp;{ago(i.addedMs, now)}</span>{/if}</span>
        {#if !i.read && i.permille >= 20 && i.permille < 985}<span class="bar" aria-hidden="true"><span style:--w="{i.permille / 10}%"></span></span>{/if}
      </span>
    </button>
    <span class="acts">
      <button type="button" class="act" aria-label="Open in reader view" title={i.offline ? 'Open in reader view (works offline)' : 'Open in reader view'} onclick={(e) => open(i, e, true)}>
        <svg width="15" height="15" viewBox="0 0 24 24" aria-hidden="true"><path d="M12 6.5C10 5 7.5 4.5 4 4.8v12.7c3.5-.3 6 .2 8 1.7 2-1.5 4.5-2 8-1.7V4.8c-3.5-.3-6 .2-8 1.7zM12 6.5v12.7" /></svg>
      </button>
      <button type="button" class="act" aria-label={i.read ? 'Mark as unread' : 'Mark as read'} title={i.read ? 'Mark as unread' : 'Mark as read'} onclick={() => setRead(i, !i.read)}>
        {#if i.read}
          <svg width="15" height="15" viewBox="0 0 24 24" aria-hidden="true"><circle cx="12" cy="12" r="8" /></svg>
        {:else}
          <svg width="15" height="15" viewBox="0 0 24 24" aria-hidden="true"><circle cx="12" cy="12" r="8" /><path d="M8.6 12.2l2.3 2.3 4.5-4.9" /></svg>
        {/if}
      </button>
      <button type="button" class="act" aria-label="Remove" title="Remove from reading list" onclick={() => remove(i)}>
        <svg width="15" height="15" viewBox="0 0 24 24" aria-hidden="true"><path d="M7.5 7.5l9 9M16.5 7.5l-9 9" /></svg>
      </button>
    </span>
  </li>
{/snippet}

<!-- svelte-ignore a11y_no_noninteractive_element_interactions -->
<div class="sheet" role="dialog" aria-label="Reading list" tabindex="-1" bind:this={sheet} onkeydown={onKeydown}>
  <header class="head">
    <svg class="hglyph" width="18" height="18" viewBox="0 0 24 24" aria-hidden="true"><path d={GLYPH} /></svg>
    <h2>Reading list</h2>
    {#if canAdd}
      <button type="button" class="icon-btn" aria-label="Add this page" title={saveKey ? `Add this page (${saveKey})` : 'Add this page'} onclick={addActive}>
        <svg width="15" height="15" viewBox="0 0 24 24" aria-hidden="true"><path d="M12 6v12M6 12h12" /></svg>
      </button>
    {/if}
    <button type="button" class="icon-btn" aria-label="Close" title="Close (Esc)" onclick={() => onclose(true)}>
      <svg width="14" height="14" viewBox="0 0 24 24" aria-hidden="true"><path d="M7.5 7.5l9 9M16.5 7.5l-9 9" /></svg>
    </button>
  </header>
  {#if items?.length}
    <label class="search">
      <svg width="14" height="14" viewBox="0 0 24 24" aria-hidden="true"><path d="M11 5a6 6 0 1 0 0 12a6 6 0 1 0 0-12zM15.5 15.5L20 20" /></svg>
      <input bind:this={searchEl} bind:value={query} type="search" placeholder="Search reading list" aria-label="Search reading list" maxlength="256" />
    </label>
  {/if}
  <div class="list">
    {#if failed}
      <StatePanel kind="error" title="The reading list is unavailable" text="Veyra could not read it." action={{ label: 'Try again', run: load }} />
    {:else if !items}
      <StatePanel kind="loading" />
    {:else if !items.length}
      <StatePanel glyph={GLYPH} title="Nothing saved yet" text="Save pages to read later with {saveKey ?? 'the reading list button'} or the bookmark button in the address field. Each page is kept for reading offline too." />
    {:else if searching && !view.unread.length && !view.read.length}
      <p class="none">Nothing matches “{query.trim()}”.</p>
    {:else}
      {#if view.unread.length}
        <p class="caption">Unread · {view.unread.length}</p>
        <ul>
          {#each view.unread as i (i.id)}{@render row(i)}{/each}
        </ul>
      {:else if !searching}
        <p class="none small">All caught up.</p>
      {/if}
      {#if view.read.length}
        <button type="button" class="fold" aria-expanded={readOpen} onclick={() => (showRead = !showRead)}>
          <svg class="chev" class:open={readOpen} width="12" height="12" viewBox="0 0 24 24" aria-hidden="true"><path d="M9 6l6 6-6 6" /></svg>
          Read · {view.read.length}
        </button>
        {#if readOpen}
          <ul>
            {#each view.read as i (i.id)}{@render row(i)}{/each}
          </ul>
        {/if}
      {/if}
    {/if}
  </div>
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
    container-type: inline-size;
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
    padding-left: 6px;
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
    margin-right: var(--space-1);
    color: var(--accent);
  }
  h2 {
    flex: 1;
    min-width: 0;
    margin: 0;
    overflow: hidden;
    font-size: var(--text-base);
    font-weight: var(--weight-semibold);
    letter-spacing: -0.005em;
    text-overflow: ellipsis;
    white-space: nowrap;
  }
  .icon-btn {
    display: grid;
    place-items: center;
    flex: none;
    width: 28px;
    height: 28px;
    border-radius: var(--radius-md);
    color: var(--text-secondary);
    transition:
      background-color var(--motion-micro) var(--ease-standard),
      color var(--motion-micro) var(--ease-standard),
      scale var(--motion-standard) var(--ease-spring);
  }
  .icon-btn:hover {
    background: var(--surface-hover);
    color: var(--text-primary);
  }
  .icon-btn:active {
    background: var(--surface-pressed);
    scale: 0.92;
  }
  .search {
    display: flex;
    align-items: center;
    gap: var(--space-2);
    height: 30px;
    padding: 0 10px;
    border-radius: var(--radius-md);
    background: var(--surface-hover);
    box-shadow: inset 0 0 0 var(--border-w) var(--border);
    color: var(--text-secondary);
    transition:
      background-color var(--motion-micro) var(--ease-standard),
      box-shadow var(--motion-micro) var(--ease-standard);
  }
  .search:focus-within {
    background: var(--surface);
    box-shadow:
      inset 0 0 0 1.5px var(--focus-ring),
      0 0 0 3px color-mix(in oklab, var(--focus-ring) 24%, transparent);
  }
  input[type='search'] {
    flex: 1;
    min-width: 0;
    border: 0;
    outline: none;
    background: transparent;
    color: var(--text-primary);
    font: inherit;
    font-size: var(--text-md);
    user-select: text;
  }
  .list {
    flex: 1;
    min-height: 0;
    overflow-y: auto;
    margin: 0 calc(-1 * var(--space-2));
    padding: 0 var(--space-2) var(--space-4);
    scrollbar-width: thin;
    scrollbar-color: var(--border-strong) transparent;
  }
  .none {
    margin: var(--space-4) var(--space-2);
    color: var(--text-secondary);
    text-align: center;
  }
  .none.small {
    margin: var(--space-2);
    font-size: var(--text-sm);
  }
  .caption,
  .fold {
    margin: var(--space-2) var(--space-2) var(--space-1);
    color: var(--text-secondary);
    font-size: var(--text-xs);
    font-weight: var(--weight-medium);
    letter-spacing: 0.02em;
  }
  .fold {
    display: flex;
    align-items: center;
    gap: var(--space-1);
    width: calc(100% - 2 * var(--space-2));
    height: 24px;
    padding: 0 2px;
    border-radius: var(--radius-sm);
    text-align: left;
  }
  .fold:hover,
  .fold:focus-visible {
    color: var(--text-primary);
  }
  .chev {
    transition: transform var(--motion-standard) var(--ease-spring);
  }
  .chev.open {
    transform: rotate(90deg);
  }
  ul {
    margin: 0;
    padding: 0;
    list-style: none;
  }
  .item {
    position: relative;
  }
  .row {
    display: flex;
    align-items: flex-start;
    gap: 10px;
    width: 100%;
    padding: 7px var(--space-2);
    border-radius: var(--radius-md);
    color: var(--text-primary);
    text-align: left;
    transition:
      background-color var(--motion-micro) var(--ease-standard),
      scale var(--motion-standard) var(--ease-spring);
  }
  .item:hover .row,
  .row:focus-visible {
    background: var(--surface-hover);
    transition-duration: var(--motion-instant), var(--motion-standard);
  }
  .row:active {
    background: var(--surface-pressed);
    scale: 0.985;
  }
  .row:focus-visible {
    outline: none;
    box-shadow: inset 0 0 0 var(--focus-w) var(--focus-ring);
  }
  .mono {
    display: grid;
    place-items: center;
    flex: none;
    width: 28px;
    height: 28px;
    margin-top: 1px;
    border-radius: var(--radius-md);
    font-size: var(--text-sm);
    font-weight: var(--weight-semibold);
    line-height: 1;
  }
  .mono-0 { background: var(--mono-0-bg); color: var(--mono-0-fg); }
  .mono-1 { background: var(--mono-1-bg); color: var(--mono-1-fg); }
  .mono-2 { background: var(--mono-2-bg); color: var(--mono-2-fg); }
  .mono-3 { background: var(--mono-3-bg); color: var(--mono-3-fg); }
  .mono-4 { background: var(--mono-4-bg); color: var(--mono-4-fg); }
  .mono-5 { background: var(--mono-5-bg); color: var(--mono-5-fg); }
  .words {
    display: flex;
    flex: 1;
    min-width: 0;
    flex-direction: column;
    gap: 2px;
  }
  .title {
    display: -webkit-box;
    overflow: hidden;
    font-weight: var(--weight-medium);
    line-height: 1.3;
    text-align: start;
    -webkit-box-orient: vertical;
    -webkit-line-clamp: 2;
    line-clamp: 2;
  }
  .done .title {
    color: var(--text-secondary);
    font-weight: var(--weight-regular);
  }
  .meta {
    overflow: hidden;
    color: var(--text-secondary);
    font-size: var(--text-xs);
    text-overflow: ellipsis;
    white-space: nowrap;
  }
  .bar {
    display: block;
    height: 2px;
    margin-top: 3px;
    overflow: hidden;
    border-radius: 2px;
    background: var(--border);
  }
  .bar span {
    display: block;
    width: var(--w);
    height: 100%;
    background: var(--accent);
  }
  .acts {
    position: absolute;
    top: 5px;
    right: var(--space-1);
    display: flex;
    gap: 1px;
    padding: 2px;
    border-radius: var(--radius-md);
    background: var(--surface-raised);
    box-shadow:
      inset 0 0 0 var(--border-w) var(--border),
      var(--shadow-popover);
    opacity: 0;
    pointer-events: none;
    transition: opacity var(--motion-micro) var(--ease-standard);
  }
  .item:hover .acts,
  .item:focus-within .acts {
    opacity: 1;
    pointer-events: auto;
  }
  .act {
    display: grid;
    place-items: center;
    width: 24px;
    height: 24px;
    border-radius: var(--radius-sm);
    color: var(--text-secondary);
  }
  .act:hover {
    background: var(--surface-hover);
    color: var(--text-primary);
  }
</style>
