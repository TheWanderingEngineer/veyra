<script lang="ts">
  // Star toggle for the active page (BMK-001) with a small inline editor (name + folder). Mount it next to the
  // address field; it positions its editor below itself (the parent needs no extra styling). Data: bookmarks.lookup,
  // .add, .update, .move, .remove, .tree (docs/bridge/bookmarks.md); Ctrl+D arrives as bookmarks.editRequested.
  import BmIcon from './BmIcon.svelte';
  import { call, onFeatureEvent, ui } from '../../lib/store.svelte';
  import { OTHER_ID, displayTitle, field, flattenFolders, parseNodes, parseTree, type BookmarkNode, type TreeNode } from './model';

  const url = $derived(ui.nav.url);
  let item: BookmarkNode | null = $state.raw(null);
  let allIds: number[] = []; // Every bookmark of the URL (it may be bookmarked in several folders).
  let bookmarkable = $state(false);
  let open = $state(false);
  let folders: { node: TreeNode; depth: number }[] = $state.raw([]);
  let name = $state('');
  let root: HTMLElement;
  let nameInput: HTMLInputElement | undefined = $state();

  /** Looks up the current URL; resolves with the first bookmark for it (or null). */
  async function lookup(): Promise<BookmarkNode | null> {
    const target = url;
    if (!target) {
      bookmarkable = false;
      return (item = null);
    }
    try {
      const reply = await call('bookmarks.lookup', { url: target });
      if (target !== url) return item; // Navigated meanwhile; a newer lookup is running.
      bookmarkable = field(reply, 'bookmarkable') === true;
      const items = parseNodes(field(reply, 'items'));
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
    open = false;
    void lookup();
  });

  $effect(() => onFeatureEvent('bookmarks.changed', () => void lookup()));
  // Ctrl+D (the browser already added the bookmark if needed): show the editor for it.
  $effect(() =>
    onFeatureEvent('bookmarks.editRequested', (data) => {
      void lookup().then((n) => {
        if (n && n.id === data.id) void showEditor(n);
      });
    }),
  );

  async function showEditor(n: BookmarkNode) {
    name = n.title;
    open = true;
    try {
      folders = flattenFolders(parseTree(field(await call('bookmarks.tree', { foldersOnly: true }), 'roots')));
    } catch {
      folders = [];
    }
    queueMicrotask(() => nameInput?.select());
  }

  async function toggle() {
    if (open) return save();
    let n = item;
    if (!n) {
      const title = ui.tabs.find((t) => t.id === ui.activeId)?.title ?? '';
      try {
        await call('bookmarks.add', { url, title, parentId: OTHER_ID });
      } catch {
        return;
      }
      n = await lookup();
    }
    if (n) void showEditor(n);
  }

  async function save() {
    const n = item;
    open = false;
    if (n && name !== n.title) await call('bookmarks.update', { id: n.id, title: name }).catch(() => {});
  }

  async function moveTo(parentId: number) {
    if (item && parentId !== item.parentId) await call('bookmarks.move', { ids: [item.id], parentId }).catch(() => {});
  }

  async function removeBookmark() {
    const n = item;
    open = false;
    // Un-stars the page: every bookmark of this URL goes to Recently deleted (restorable for 30 days).
    if (n && allIds.length) await call('bookmarks.remove', { ids: allIds }).catch(() => {});
  }

  function onKeydown(e: KeyboardEvent) {
    if (e.key === 'Escape') {
      e.preventDefault();
      open = false;
    } else if (e.key === 'Enter' && e.target instanceof HTMLInputElement) {
      e.preventDefault();
      void save();
    }
  }

  function onFocusOut(e: FocusEvent) {
    // Clicking outside closes the editor (and keeps the edits).
    if (open && !(e.relatedTarget instanceof Node && root.contains(e.relatedTarget))) void save();
  }
</script>

<div class="bm-star" bind:this={root} onfocusout={onFocusOut}>
  <button
    class="icon-button"
    class:on={!!item}
    type="button"
    aria-label={item ? 'Edit bookmark' : 'Bookmark this page'}
    aria-pressed={!!item}
    aria-expanded={open}
    title={item ? 'Edit bookmark (Ctrl+D)' : 'Bookmark this page (Ctrl+D)'}
    disabled={!bookmarkable}
    onclick={toggle}
  >
    <BmIcon name="star" filled={!!item} />
  </button>
  {#if open && item}
    <!-- svelte-ignore a11y_no_noninteractive_element_interactions -->
    <div class="editor" role="dialog" aria-label="Edit bookmark" tabindex="-1" onkeydown={onKeydown}>
      <label>
        Name
        <input bind:this={nameInput} bind:value={name} maxlength="1024" />
      </label>
      <label>
        Folder
        <select onchange={(e) => moveTo(Number(e.currentTarget.value))}>
          {#each folders as f (f.node.id)}
            <option value={f.node.id} selected={f.node.id === item.parentId}>{'  '.repeat(f.depth)}{displayTitle(f.node)}</option>
          {/each}
        </select>
      </label>
      <div class="buttons">
        <button type="button" onclick={removeBookmark}>Remove</button>
        <button type="button" class="primary" onclick={save}>Done</button>
      </div>
    </div>
  {/if}
</div>

<style>
  .bm-star {
    position: relative;
    flex: none;
  }
  .on {
    color: var(--accent);
  }
  .editor {
    position: absolute;
    z-index: 10;
    top: calc(100% + var(--space-1));
    right: 0;
    display: grid;
    gap: var(--space-2);
    width: 232px;
    padding: var(--space-3);
    border: var(--border-w) solid var(--border-strong);
    border-radius: var(--radius-lg);
    background: var(--surface);
    box-shadow: 0 8px 24px rgb(0 0 0 / 0.18);
  }
  label {
    display: grid;
    gap: 2px;
    color: var(--text-secondary);
    font-size: var(--text-xs);
  }
  input,
  select {
    height: 28px;
    padding: 0 var(--space-2);
    border: var(--border-w) solid var(--border-strong);
    border-radius: var(--radius-md);
    background: var(--bg);
    color: var(--text-primary);
    font: inherit;
    font-size: var(--text-md);
    user-select: text;
  }
  .buttons {
    display: flex;
    justify-content: flex-end;
    gap: var(--space-2);
  }
  .buttons button {
    height: 28px;
    padding: 0 var(--space-3);
    border-radius: var(--radius-md);
    font-size: var(--text-sm);
  }
  .buttons button:hover {
    background: var(--surface-hover);
  }
  .primary {
    background: var(--accent);
    color: var(--accent-text);
  }
  .buttons .primary:hover {
    background: color-mix(in oklab, var(--accent) 88%, black);
  }
</style>
