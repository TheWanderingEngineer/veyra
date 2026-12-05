<script lang="ts">
  // Favorites star for the active page (BMK-001, BMK-007). Favorites are the bookmarks (docs/bridge/bookmarks.md).
  // Click: adds the page and opens its editor (name, folder), or opens the editor of a favorite; Ctrl+D arrives as
  // bookmarks.editRequested and does the same. Right-click, the context-menu key or Shift+F10 (and a click where
  // the page cannot be a favorite, e.g. the new tab page) opens the favorites list. Only the button and the
  // bookmarks.lookup state are in the sidebar's startup bundle; the editor and the list are lazy chunks. Both
  // position themselves on the navigation row.
  import { call, onFeatureEvent, ui } from '../../lib/store.svelte';
  import { parseLookup, type Starred } from './lookup';

  const url = $derived(ui.nav.url);
  let item: Starred | null = $state.raw(null);
  let allIds: number[] = $state.raw([]); // Every bookmark of the URL (it may be bookmarked in several folders).
  let bookmarkable = $state(false);
  let open = $state<'' | 'edit' | 'list'>('');
  let created = $state(false); // The editor follows an add ("Added to favorites").
  let Editor = $state.raw<typeof import('./BookmarkEditor.svelte').default | null>(null);
  let List = $state.raw<typeof import('./FavoritesPopover.svelte').default | null>(null);
  let root: HTMLElement;

  /** Looks up the current URL; resolves with the first bookmark for it (or null). */
  async function lookup(): Promise<Starred | null> {
    const target = url;
    if (!target) {
      bookmarkable = false;
      return (item = null);
    }
    try {
      const reply = await call('bookmarks.lookup', { url: target });
      if (target !== url) return item; // Navigated meanwhile; a newer lookup is running.
      const parsed = parseLookup(reply);
      bookmarkable = parsed.bookmarkable;
      const items = parsed.items;
      allIds = items.map((n) => n.id);
      item = items[0] ?? null;
    } catch {
      bookmarkable = false;
      item = null;
    }
    return item;
  }

  $effect(() => {
    void url;
    void ui.connected; // The bridge connects after the sidebar mounted.
    open = ''; // Another page: the editor (and the list) close. Written only, so not a dependency.
    void lookup();
  });

  $effect(() => onFeatureEvent('bookmarks.changed', () => void lookup()));
  // Ctrl+D (the browser already added the bookmark if needed): show the editor for it.
  $effect(() =>
    onFeatureEvent('bookmarks.editRequested', (data) => {
      void lookup().then((n) => {
        if (n && n.id === data.id) void showEditor(data.created === true);
      });
    }),
  );

  async function showEditor(added: boolean) {
    Editor ??= (await import('./BookmarkEditor.svelte')).default;
    created = added;
    open = 'edit';
  }

  async function showList() {
    List ??= (await import('./FavoritesPopover.svelte')).default;
    root.querySelector('button')?.focus(); // Focus stays in here while the editor (if open) goes away.
    open = 'list';
  }

  async function toggle() {
    if (open) return void (open = ''); // The editor saves its edits when it closes.
    if (!bookmarkable) return void showList();
    let added = false;
    if (!item) {
      // The page's own title, not a tab name the user gave it (TAB-014).
      const tab = ui.tabs.find((t) => t.id === ui.activeId);
      const title = tab?.pageTitle ?? tab?.title ?? '';
      // No parentId: the browser picks the default folder (the favorites bar while it is shown, TB-004).
      if (!(await call('bookmarks.add', { url, title }).then(() => true, () => false))) return;
      added = true;
      await lookup();
    }
    if (item) void showEditor(added);
  }

  function close(returnFocus: boolean) {
    open = '';
    if (returnFocus) root.querySelector('button')?.focus();
  }

  function onFocusOut(e: FocusEvent) {
    // Clicking outside closes the editor (and keeps the edits) or the list.
    if (open && !(e.relatedTarget instanceof Node && root.contains(e.relatedTarget))) open = '';
  }

  // Right-click; the context-menu key and Shift+F10 on the focused star fire the same event.
  function onContextMenu(e: MouseEvent) {
    e.preventDefault();
    if (open === 'list') open = '';
    else void showList();
  }

  const label = $derived(item ? 'Edit favorite' : bookmarkable ? 'Add to favorites' : 'Favorites');
</script>

<div class="bm-star" bind:this={root} onfocusout={onFocusOut}>
  <button
    class="icon-button"
    class:on={!!item}
    type="button"
    aria-label={label}
    aria-pressed={bookmarkable ? !!item : undefined}
    aria-expanded={!!open}
    aria-haspopup="dialog"
    aria-keyshortcuts="Control+D Shift+F10"
    title={bookmarkable ? `${label} (Ctrl+D)\nRight-click for all favorites` : 'All favorites'}
    onclick={toggle}
    oncontextmenu={onContextMenu}
  >
    <svg class="icon" width="16" height="16" viewBox="0 0 24 24" aria-hidden="true">
      <path d="M12 3.8l2.5 5.1 5.6.8-4.05 3.95.96 5.6L12 16.6l-5.01 2.65.96-5.6L3.9 9.7l5.6-.8z" />
    </svg>
  </button>
  {#if open === 'edit' && item && Editor}
    <Editor {item} ids={allIds} {created} onclose={close} onlist={showList} />
  {:else if open === 'list' && List}
    <List onclose={close} />
  {/if}
</div>

<style>
  /* Not positioned: the editor and the list span the navigation row (NavBar's .nav), so they stay inside a
     narrow sidebar. */
  .bm-star {
    flex: none;
  }
  .on,
  .on:hover {
    color: var(--accent) !important;
  }
  .on path {
    fill: currentColor;
  }
</style>
