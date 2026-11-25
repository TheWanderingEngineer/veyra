<script lang="ts">
  // Favorites list (BMK-007), the star's popover: right-click the star (or the context-menu key / Shift+F10 on it),
  // its editor's "All favorites" button, or a click on the star where the page cannot be a favorite. A lazy chunk
  // (sidebar budget, PERF-013). Favorites are the bookmarks (docs/bridge/bookmarks.md): the start view lists the
  // Favorites bar and Other favorites flat under small captions, folders open in place, search covers everything.
  // Click opens in the active tab, Ctrl/middle click in a background tab, Shift+click in a new window; the x (or
  // Delete) moves a favorite to Recently deleted with an Undo toast. Up/Down/Home/End move between rows, Backspace
  // or Left goes back up, Esc closes. Footer: "Show favorites bar" (pref bookmarks.showBar, TB-004) and the manager.
  import { onMount, tick, untrack } from 'svelte';
  import BmIcon from './BmIcon.svelte';
  import { dismissible } from '../../lib/dismiss';
  import { call, onFeatureEvent, send, ui } from '../../lib/store.svelte';
  import { toast } from '../../lib/toast';
  import { isImageDataUrl } from '../../lib/url';
  import { field, monogram, parseNode, parseNodes, parseTree, shortUrl, type BookmarkNode, type RootKey } from './model';

  let { onclose }: { onclose: (returnFocus: boolean) => void } = $props();

  interface Section {
    key: string;
    caption: string;
    items: BookmarkNode[];
  }

  /** The sidebar says "Favorites" for the bookmark roots. */
  const ROOTS: Record<RootKey, string> = { bar: 'Favorites bar', other: 'Other favorites', mobile: 'Mobile favorites' };
  /** The favicon of an open tab showing the favorite's page, if any (favorites keep no icons of their own yet). */
  const iconOf = (url: string) => {
    const icon = ui.tabs.find((t) => t.url === url)?.favicon ?? null;
    return isImageDataUrl(icon) ? icon : null;
  };
  const title = (n: BookmarkNode) => (n.root ? ROOTS[n.root] : n.title.trim() || shortUrl(n.url) || 'Untitled');

  let query = $state('');
  let folder: BookmarkNode | null = $state.raw(null); // null = the start view
  let sections: Section[] = $state.raw([]);
  let loaded = $state(false);
  let failed = $state(false);
  let showBar: boolean | null = $state(null); // null: unknown or not editable
  let listEl: HTMLElement | undefined = $state();
  let searchEl: HTMLInputElement | undefined = $state();
  let panel: HTMLElement | undefined = $state();

  async function load(): Promise<void> {
    const q = query.trim();
    const f = folder;
    try {
      let next: Section[];
      let fresh: BookmarkNode | null = null;
      if (q) {
        next = [{ key: 'search', caption: '', items: parseNodes(field(await call('bookmarks.search', { query: q, limit: 100 }), 'items')) }];
      } else if (f) {
        const reply = await call('bookmarks.children', { id: f.id });
        fresh = parseNode(field(reply, 'folder'));
        next = [{ key: `f${f.id}`, caption: '', items: parseNodes(field(reply, 'items')) }];
      } else {
        const roots = parseTree(field(await call('bookmarks.tree', { depth: 1 }), 'roots'));
        next = roots.filter((r) => r.children.length).map((r) => ({ key: r.root || `r${r.id}`, caption: title(r), items: r.children }));
      }
      if (q !== query.trim() || f !== folder) return; // Superseded.
      if (fresh) folder = fresh; // Its current name.
      sections = next;
      failed = false;
    } catch {
      if (f && !q && f === folder) {
        folder = null; // The folder was deleted meanwhile.
        return load();
      }
      failed = true;
    }
    loaded = true;
  }

  $effect(() => onFeatureEvent('bookmarks.changed', () => void load()));
  $effect(() =>
    onFeatureEvent('settings.changed', (d) => {
      if (d.key === 'bookmarks.showBar' && typeof d.value === 'boolean' && showBar !== null) showBar = d.value;
    }),
  );
  $effect(() => {
    if (ui.connected) untrack(load);
  });

  onMount(() => {
    searchEl?.focus();
    call('settings.getAll').then(
      (reply) => {
        const items = field(reply, 'items');
        const pref = Array.isArray(items) ? (items as Record<string, unknown>[]).find((p) => p?.key === 'bookmarks.showBar') : undefined;
        showBar = pref && pref.editable === true && typeof pref.value === 'boolean' ? pref.value : null;
      },
      () => (showBar = null),
    );
    return dismissible(() => onclose(false)); // Presses outside the sidebar (lib/dismiss.ts).
  });

  let timer: ReturnType<typeof setTimeout> | undefined;
  function onInput(): void {
    clearTimeout(timer);
    timer = setTimeout(load, 120);
  }

  const rows = () => [...(listEl?.querySelectorAll<HTMLElement>('.row') ?? [])];

  function enter(f: BookmarkNode | null): void {
    panel?.focus(); // The focused row is replaced.
    folder = f;
    void load().then(() => tick()).then(() => rows()[0]?.focus());
  }

  function open(n: BookmarkNode, e: MouseEvent | KeyboardEvent): void {
    if (n.type === 'folder') return enter(n);
    const where = e.shiftKey ? 'window' : e.ctrlKey || e.metaKey || ('button' in e && e.button === 1) ? 'background' : 'current';
    void call('bookmarks.open', { ids: [n.id], where }).catch(() => {});
    if (where !== 'background') onclose(false);
  }

  async function remove(n: BookmarkNode): Promise<void> {
    const at = rows().indexOf(document.activeElement as HTMLElement);
    panel?.focus(); // Keeps the focus inside while the row goes away (focus leaving the star's area closes this).
    try {
      const removed = field(await call('bookmarks.remove', { ids: [n.id] }), 'removed');
      const ids = Array.isArray(removed) ? removed : [];
      toast(`Removed “${title(n)}” from favorites`, {
        action: ids.length ? { label: 'Undo', run: () => call('bookmarks.restore', { ids }).catch(() => {}) } : undefined,
      });
      await load();
      await tick();
      if (at >= 0) {
        const all = rows();
        all[Math.min(at, all.length - 1)]?.focus();
      }
    } catch (e) {
      toast(`Could not remove the favorite (${e instanceof Error ? e.message : String(e)})`, { kind: 'error' });
    }
  }

  function setShowBar(on: boolean): void {
    showBar = on;
    call('settings.set', { key: 'bookmarks.showBar', value: on }).catch(() => (showBar = !on));
  }

  function manage(): void {
    void send('tabs.new', { url: folder ? `veyra://bookmarks/#${folder.id}` : 'veyra://bookmarks/' });
    onclose(false);
  }

  function onKeydown(e: KeyboardEvent): void {
    const all = rows();
    const i = all.indexOf(document.activeElement as HTMLElement);
    const inSearch = e.target === searchEl;
    let next = -1;
    switch (e.key) {
      case 'Escape':
        e.preventDefault();
        if (query && inSearch) {
          query = '';
          void load();
        } else onclose(true);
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
      case 'Home':
      case 'End':
        if (inSearch) return;
        next = e.key === 'Home' ? 0 : all.length - 1;
        break;
      case 'Backspace':
      case 'ArrowLeft':
        if (inSearch || !folder) return;
        e.preventDefault();
        enter(null);
        return;
      default:
        return;
    }
    e.preventDefault();
    all[next]?.focus();
  }
</script>

<!-- svelte-ignore a11y_no_noninteractive_element_interactions -->
<div class="pop" role="dialog" aria-label="Favorites" tabindex="-1" bind:this={panel} onkeydown={onKeydown}>
  <div class="head">
    {#if folder && !query.trim()}
      <button type="button" class="back" onclick={() => enter(null)} aria-label="Back to all favorites" title="All favorites">
        <BmIcon name="chevron" size={14} />
      </button>
      <h2 title={title(folder)}>{title(folder)}</h2>
    {:else}
      <h2>Favorites</h2>
    {/if}
    <button type="button" class="link" onclick={manage}>Manage</button>
  </div>
  <label class="search">
    <BmIcon name="search" size={14} />
    <input
      bind:this={searchEl}
      bind:value={query}
      type="search"
      placeholder="Search favorites"
      aria-label="Search favorites"
      maxlength="512"
      oninput={onInput}
    />
  </label>
  <div class="list" bind:this={listEl}>
    {#each sections as s (s.key)}
      {#if s.caption}<p class="caption">{s.caption}</p>{/if}
      <ul aria-label={s.caption || (query.trim() ? 'Search results' : 'Folder')}>
        {#each s.items as n (n.id)}
          {@const [letter, hue] = monogram(n.url, n.title)}
          <li>
            <button
              type="button"
              class="row"
              title={n.type === 'url' ? `${title(n)}\n${shortUrl(n.url)}` : title(n)}
              aria-keyshortcuts={n.type === 'url' ? 'Delete' : undefined}
              onclick={(e) => open(n, e)}
              onauxclick={(e) => e.button === 1 && open(n, e)}
              onmousedown={(e) => e.button === 1 && e.preventDefault()}
              onkeydown={(e) => {
                if (e.key === 'Delete' && n.type === 'url') {
                  e.preventDefault();
                  void remove(n);
                } else if (e.key === 'ArrowRight' && n.type === 'folder') {
                  e.preventDefault();
                  enter(n);
                }
              }}
            >
              {#if n.type === 'folder'}
                <span class="glyph folder"><BmIcon name="folder" size={16} /></span>
              {:else if iconOf(n.url)}
                <img class="glyph" src={iconOf(n.url)} alt="" width="16" height="16" draggable="false" />
              {:else}
                <span class="glyph mono mono-{hue}" aria-hidden="true">{letter}</span>
              {/if}
              <span class="name">{title(n)}</span>
              {#if n.type === 'folder'}<BmIcon name="chevron" size={12} />{/if}
            </button>
            {#if n.type === 'url'}
              <button type="button" class="remove" tabindex="-1" aria-label="Remove {title(n)} from favorites" title="Remove from favorites" onclick={() => remove(n)}>
                <BmIcon name="close" size={12} />
              </button>
            {/if}
          </li>
        {/each}
      </ul>
    {:else}
      {#if loaded}
        <p class="empty">
          {#if failed}Favorites are unavailable.
          {:else if query.trim()}No favorites match.
          {:else if folder}This folder is empty.
          {:else}No favorites yet. Use the star (Ctrl+D) to add the page you are on.{/if}
        </p>
      {/if}
    {/each}
  </div>
  {#if showBar !== null}
    <label class="foot">
      <span>Show favorites bar</span>
      <input class="switch" type="checkbox" role="switch" checked={showBar} aria-keyshortcuts="Control+Shift+B" onchange={(e) => setShowBar(e.currentTarget.checked)} />
    </label>
  {/if}
</div>

<style>
  /* Anchored on the navigation row like the other popovers, so it stays inside a narrow sidebar. */
  .pop {
    position: absolute;
    z-index: 10;
    top: calc(100% + var(--space-1));
    right: var(--space-2);
    left: var(--space-2);
    display: grid;
    grid-template-columns: minmax(0, 1fr);
    gap: var(--space-2);
    max-width: 320px;
    max-height: min(480px, calc(100vh - 56px));
    grid-template-rows: auto auto minmax(0, 1fr) auto;
    margin-left: auto;
    padding: var(--space-2);
    border: var(--border-w) solid var(--border-strong);
    border-radius: var(--radius-lg);
    background: var(--surface);
    box-shadow: var(--shadow-popover);
  }
  .pop:focus-visible {
    outline: none;
  }
  .head {
    display: flex;
    align-items: center;
    gap: var(--space-1);
    min-height: 24px;
    padding-left: var(--space-1);
  }
  h2 {
    flex: 1;
    min-width: 0;
    margin: 0;
    overflow: hidden;
    font-size: var(--text-md);
    font-weight: var(--weight-semibold);
    text-overflow: ellipsis;
    white-space: nowrap;
  }
  .back {
    display: grid;
    place-items: center;
    flex: none;
    width: 24px;
    height: 24px;
    margin-left: calc(-1 * var(--space-1));
    border-radius: var(--radius-md);
    color: var(--text-secondary);
  }
  .back :global(svg) {
    transform: rotate(180deg);
  }
  .link {
    flex: none;
    height: 24px;
    padding: 0 var(--space-2);
    border-radius: var(--radius-md);
    color: var(--accent);
    font-size: var(--text-sm);
  }
  .back:hover,
  .link:hover {
    background: var(--surface-hover);
  }
  .search {
    display: flex;
    align-items: center;
    gap: var(--space-2);
    height: 28px;
    padding: 0 var(--space-2);
    border-radius: var(--radius-md);
    background: var(--surface-hover);
    color: var(--text-secondary);
  }
  .search:focus-within {
    box-shadow: 0 0 0 var(--focus-w) var(--focus-ring);
  }
  input[type='search'] {
    flex: 1;
    min-width: 0;
    border: 0;
    outline: none;
    background: transparent;
    color: var(--text-primary);
    font-size: var(--text-md);
    user-select: text;
  }
  .list {
    overflow-y: auto;
    margin: 0 calc(-1 * var(--space-1));
    padding: 0 var(--space-1);
    scrollbar-width: thin;
  }
  ul {
    margin: 0;
    padding: 0;
    list-style: none;
  }
  li {
    position: relative;
  }
  .caption {
    margin: var(--space-2) var(--space-2) 2px;
    color: var(--text-secondary);
    font-size: var(--text-xs);
    font-weight: var(--weight-medium);
  }
  .caption:first-child {
    margin-top: 0;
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
  /* Room for the remove button. */
  li:has(.remove) .row {
    padding-right: 28px;
  }
  .row:hover,
  .row:focus-visible {
    background: var(--surface-hover);
  }
  .row:focus-visible {
    outline-offset: -2px;
  }
  .glyph {
    display: grid;
    place-items: center;
    flex: none;
    width: 16px;
    height: 16px;
    border-radius: var(--radius-sm);
  }
  .mono {
    font-size: var(--text-2xs);
    font-weight: var(--weight-semibold);
    line-height: 1;
  }
  .name {
    flex: 1;
    min-width: 0;
    overflow: hidden;
    color: var(--text-primary);
    text-overflow: ellipsis;
    white-space: nowrap;
  }
  .remove {
    position: absolute;
    top: 4px;
    right: 4px;
    display: grid;
    place-items: center;
    width: 24px;
    height: 24px;
    border-radius: var(--radius-sm);
    color: var(--text-secondary);
    opacity: 0;
    transition: opacity var(--motion-micro) var(--ease-standard);
  }
  li:hover .remove,
  .row:focus-visible + .remove {
    opacity: 1;
  }
  .remove:hover {
    background: var(--surface-pressed);
    color: var(--text-primary);
  }
  .empty {
    margin: var(--space-3) var(--space-2);
    color: var(--text-secondary);
    font-size: var(--text-sm);
  }
  .foot {
    display: flex;
    align-items: center;
    justify-content: space-between;
    gap: var(--space-2);
    margin: 0 calc(-1 * var(--space-2)) calc(-1 * var(--space-2));
    padding: var(--space-2) var(--space-3);
    border-top: var(--border-w) solid var(--border);
    font-size: var(--text-sm);
  }
  .switch {
    appearance: none;
    position: relative;
    flex: none;
    width: 32px;
    height: 18px;
    margin: 0;
    border-radius: var(--radius-full);
    background: var(--border-strong);
    transition: background-color var(--motion-micro) var(--ease-standard);
  }
  .switch::after {
    content: '';
    position: absolute;
    top: 2px;
    left: 2px;
    width: 14px;
    height: 14px;
    border-radius: 50%;
    background: var(--surface);
    box-shadow: 0 1px 2px rgb(0 0 0 / 0.25);
    transition: transform var(--motion-standard) var(--ease-standard);
  }
  .switch:checked {
    background: var(--accent);
  }
  .switch:checked::after {
    transform: translateX(14px);
  }
  .mono-0 { background: var(--mono-0-bg); color: var(--mono-0-fg); }
  .mono-1 { background: var(--mono-1-bg); color: var(--mono-1-fg); }
  .mono-2 { background: var(--mono-2-bg); color: var(--mono-2-fg); }
  .mono-3 { background: var(--mono-3-bg); color: var(--mono-3-fg); }
  .mono-4 { background: var(--mono-4-bg); color: var(--mono-4-fg); }
  .mono-5 { background: var(--mono-5-bg); color: var(--mono-5-fg); }
  @media (prefers-reduced-motion: reduce) {
    .remove,
    .switch,
    .switch::after {
      transition: none;
    }
  }
  @media (forced-colors: active) {
    .row:hover,
    .row:focus-visible {
      outline: 2px solid Highlight;
    }
    .switch {
      border: 1px solid CanvasText;
    }
  }
</style>
