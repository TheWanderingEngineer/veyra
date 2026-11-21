<script lang="ts">
  // Sidebar bookmarks panel (BMK-007): search plus folder drill-down. Click opens in the active tab, Ctrl/middle
  // click in a background tab, Shift+click in a new window. Arrow keys move between rows, Backspace goes up.
  // Data: bookmarks.tree / .children / .search / .open (docs/bridge/bookmarks.md).
  import { untrack } from 'svelte';
  import BmIcon from './BmIcon.svelte';
  import { call, onFeatureEvent, ui } from '../../lib/store.svelte';
  import { displayTitle, field, parseNode, parseNodes, parseTree, shortUrl, type BookmarkNode } from './model';

  let query = $state('');
  let folder: BookmarkNode | null = $state.raw(null); // null = the roots
  let items: BookmarkNode[] = $state.raw([]);
  let failed = $state(false);
  let listEl: HTMLElement | undefined = $state();

  async function load() {
    const q = query.trim();
    const f = folder;
    try {
      const reply = q
        ? await call('bookmarks.search', { query: q, limit: 100 })
        : f
          ? await call('bookmarks.children', { id: f.id })
          : await call('bookmarks.tree', { depth: 1 });
      if (q !== query.trim() || f !== folder) return; // Superseded.
      if (q) items = parseNodes(field(reply, 'items'));
      else if (f) {
        folder = parseNode(field(reply, 'folder')) ?? f;
        items = parseNodes(field(reply, 'items'));
      } else {
        // Roots; Mobile bookmarks only when sync filled it.
        items = parseTree(field(reply, 'roots')).filter((r) => r.root !== 'mobile' || r.childCount > 0);
      }
      failed = false;
    } catch {
      if (f && !q) {
        folder = null; // Folder deleted meanwhile.
        return load();
      }
      failed = true;
    }
  }

  $effect(() => onFeatureEvent('bookmarks.changed', () => void load()));
  // The bridge connects after the sidebar mounted.
  $effect(() => {
    if (ui.connected) untrack(load);
  });

  let timer: ReturnType<typeof setTimeout> | undefined;
  function onInput() {
    clearTimeout(timer);
    timer = setTimeout(load, 120);
  }

  function enter(f: BookmarkNode | null) {
    folder = f;
    void load().then(() => listEl?.querySelector<HTMLElement>('button')?.focus());
  }

  function activate(n: BookmarkNode, e: MouseEvent | KeyboardEvent) {
    if (n.type === 'folder') return enter(n);
    const where = e.shiftKey ? 'window' : e.ctrlKey || e.metaKey || ('button' in e && e.button === 1) ? 'background' : 'current';
    void call('bookmarks.open', { ids: [n.id], where }).catch(() => {});
  }

  function onKeydown(e: KeyboardEvent) {
    const rows = [...(listEl?.querySelectorAll<HTMLElement>('button') ?? [])];
    const i = rows.indexOf(document.activeElement as HTMLElement);
    if (e.key === 'ArrowDown' || e.key === 'ArrowUp') {
      rows[Math.max(0, Math.min(rows.length - 1, i + (e.key === 'ArrowDown' ? 1 : -1)))]?.focus();
    } else if (e.key === 'Backspace' && folder && !query) {
      enter(null);
    } else return;
    e.preventDefault();
  }
</script>

<section class="bm-panel" aria-label="Bookmarks">
  <div class="search">
    <BmIcon name="search" size={14} />
    <input type="search" placeholder="Search bookmarks" aria-label="Search bookmarks" bind:value={query} oninput={onInput} maxlength="512" />
  </div>
  <!-- svelte-ignore a11y_no_noninteractive_element_interactions -->
  <ul bind:this={listEl} onkeydown={onKeydown}>
    {#if folder && !query.trim()}
      <li>
        <button type="button" class="row up" onclick={() => enter(null)} title="All bookmarks">
          <BmIcon name="chevron" size={14} />
          <span class="title">{displayTitle(folder)}</span>
        </button>
      </li>
    {/if}
    {#each items as n (n.id)}
      <li>
        <button type="button" class="row" title={n.type === 'url' ? `${displayTitle(n)}\n${shortUrl(n.url)}` : displayTitle(n)} onclick={(e) => activate(n, e)} onauxclick={(e) => e.button === 1 && activate(n, e)}>
          <BmIcon name={n.type === 'folder' ? 'folder' : 'star'} size={14} />
          <span class="title">{displayTitle(n)}</span>
        </button>
      </li>
    {:else}
      <li class="empty">{failed ? 'Bookmarks are unavailable.' : query.trim() ? 'No bookmarks match.' : 'No bookmarks yet.'}</li>
    {/each}
  </ul>
</section>

<style>
  .bm-panel {
    display: flex;
    flex-direction: column;
    min-height: 0;
    gap: var(--space-1);
  }
  .search {
    display: flex;
    align-items: center;
    gap: var(--space-2);
    height: 28px;
    margin: 0 var(--space-2);
    padding: 0 var(--space-2);
    border-radius: var(--radius-md);
    background: var(--surface-hover);
    color: var(--text-secondary);
  }
  .search:focus-within {
    background: var(--surface);
    box-shadow: 0 0 0 var(--focus-w) var(--focus-ring);
  }
  input {
    flex: 1;
    min-width: 0;
    border: 0;
    outline: none;
    background: transparent;
    color: var(--text-primary);
    font-size: var(--text-md);
    user-select: text;
  }
  ul {
    overflow: auto;
    margin: 0;
    padding: 0 var(--space-2);
    list-style: none;
  }
  .row {
    display: flex;
    align-items: center;
    gap: var(--space-2);
    width: 100%;
    height: var(--row-h);
    padding: 0 var(--space-2);
    border-radius: var(--radius-md);
    color: var(--text-secondary);
    text-align: left;
  }
  .row:hover {
    background: var(--surface-hover);
    color: var(--text-primary);
  }
  .up {
    font-weight: var(--weight-semibold);
  }
  .up :global(svg) {
    transform: rotate(180deg);
  }
  .title {
    overflow: hidden;
    color: var(--text-primary);
    text-overflow: ellipsis;
    white-space: nowrap;
  }
  .empty {
    padding: var(--space-2);
    color: var(--text-secondary);
    font-size: var(--text-sm);
  }
</style>
