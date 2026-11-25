<script lang="ts">
  // The star's favorite editor (BMK-001): name and folder of the page's favorite (a bookmark), Remove and Done, and
  // a way to the favorites list. A lazy chunk (BookmarkStar.svelte loads it on first use; sidebar budget,
  // PERF-013). Data: bookmarks.tree, .update, .move, .remove (docs/bridge/bookmarks.md). Closing it any way but
  // Escape or Remove keeps the edited name.
  import { onMount } from 'svelte';
  import { dismissible } from '../../lib/dismiss';
  import Select from '../../lib/controls/Select.svelte';
  import { call } from '../../lib/store.svelte';
  import { field, flattenFolders, parseTree, type RootKey, type TreeNode } from './model';

  let {
    item,
    ids,
    created = false,
    onclose,
    onlist,
  }: {
    item: { id: number; parentId: number; title: string };
    ids: number[];
    /** Just added (the star or Ctrl+D): "Favorite added"; else "Edit favorite". */
    created?: boolean;
    onclose: (returnFocus: boolean) => void;
    onlist: () => void;
  } = $props();

  /** The sidebar says "Favorites" for the bookmark roots. */
  const ROOTS: Record<RootKey, string> = { bar: 'Favorites bar', other: 'Other favorites', mobile: 'Mobile favorites' };
  const folderName = (n: TreeNode) => (n.root ? ROOTS[n.root] : n.title.trim() || 'Untitled folder');

  let folders: { node: TreeNode; depth: number }[] = $state.raw([]);
  // svelte-ignore state_referenced_locally
  let name = $state(item.title);
  let nameInput: HTMLInputElement | undefined = $state();
  /** Escape and Remove close without saving the name; a save happens once. */
  let discard = false;

  function save(): void {
    if (discard || name === item.title) return;
    discard = true;
    void call('bookmarks.update', { id: item.id, title: name }).catch(() => {});
  }

  /** Done and Enter save right away: a teardown may still see the name from before the current update batch. */
  function done(): void {
    save();
    onclose(true);
  }

  onMount(() => {
    call('bookmarks.tree', { foldersOnly: true }).then(
      (reply) => (folders = flattenFolders(parseTree(field(reply, 'roots'))).filter((f) => f.node.root !== 'mobile' || f.node.id === item.parentId)),
      () => (folders = []),
    );
    nameInput?.select();
    // A press outside the sidebar closes it too (lib/dismiss.ts), keeping the name.
    const undismiss = dismissible(() => onclose(false));
    // Closed from outside (a click elsewhere, the star, navigating away): keep the edited name.
    return () => {
      undismiss();
      save();
    };
  });

  async function moveTo(parentId: number) {
    if (parentId !== item.parentId) await call('bookmarks.move', { ids: [item.id], parentId }).catch(() => {});
  }

  function removeFavorite() {
    discard = true;
    // Un-stars the page: every bookmark of this URL goes to Recently deleted (restorable for 30 days).
    if (ids.length) void call('bookmarks.remove', { ids }).catch(() => {});
    onclose(true);
  }

  function onKeydown(e: KeyboardEvent) {
    if (e.key === 'Escape') {
      e.preventDefault();
      discard = true;
      onclose(true);
    } else if (e.key === 'Enter' && e.target instanceof HTMLInputElement) {
      e.preventDefault();
      done();
    }
  }
</script>

<!-- svelte-ignore a11y_no_noninteractive_element_interactions -->
<div class="editor" role="dialog" aria-labelledby="fav-editor-title" tabindex="-1" onkeydown={onKeydown}>
  <div class="head">
    <svg class="star" width="16" height="16" viewBox="0 0 24 24" aria-hidden="true">
      <path d="M12 3.8l2.5 5.1 5.6.8-4.05 3.95.96 5.6L12 16.6l-5.01 2.65.96-5.6L3.9 9.7l5.6-.8z" />
    </svg>
    <h2 id="fav-editor-title">{created ? 'Favorite added' : 'Edit favorite'}</h2>
    <button type="button" class="all" aria-label="All favorites" title="All favorites" onclick={() => (save(), onlist())}>
      <svg width="16" height="16" viewBox="0 0 24 24" aria-hidden="true">
        <path d="M9 6.5h10.5M9 12h10.5M9 17.5h10.5M4.5 6.5h.01M4.5 12h.01M4.5 17.5h.01" />
      </svg>
    </button>
  </div>
  <label>
    Name
    <input bind:this={nameInput} bind:value={name} maxlength="1024" />
  </label>
  <div class="field">
    <span id="fav-folder-label">Folder</span>
    <Select
      class="folder"
      labelledby="fav-folder-label"
      value={item.parentId}
      options={folders.map((f) => ({ value: f.node.id, label: folderName(f.node), depth: f.depth }))}
      onchange={moveTo}
    />
  </div>
  <div class="buttons">
    <button type="button" class="remove" onclick={removeFavorite}>Remove</button>
    <button type="button" class="primary" onclick={done}>Done</button>
  </div>
</div>

<style>
  .editor {
    position: absolute;
    z-index: 10;
    top: calc(100% + var(--space-1));
    right: var(--space-2);
    left: var(--space-2);
    display: grid;
    grid-template-columns: minmax(0, 1fr); /* A long folder name must not widen the panel. */
    gap: var(--space-3);
    max-width: 280px;
    margin-left: auto;
    padding: var(--space-3);
    border: var(--border-w) solid var(--border-strong);
    border-radius: var(--radius-lg);
    background: var(--surface);
    box-shadow: var(--shadow-popover);
  }
  .editor:focus-visible {
    outline: none;
  }
  .head {
    display: flex;
    align-items: center;
    gap: var(--space-2);
    margin: -2px -4px -2px 0;
  }
  .star {
    flex: none;
    fill: var(--accent);
    stroke: var(--accent);
    stroke-width: 1.75;
    stroke-linejoin: round;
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
  .all {
    display: grid;
    place-items: center;
    flex: none;
    width: 24px;
    height: 24px;
    border-radius: var(--radius-md);
    color: var(--text-secondary);
  }
  .all svg {
    fill: none;
    stroke: currentColor;
    stroke-width: 1.75;
    stroke-linecap: round;
  }
  .all:hover {
    background: var(--surface-hover);
    color: var(--text-primary);
  }
  label,
  .field {
    display: grid;
    grid-template-columns: minmax(0, 1fr);
    gap: var(--space-1);
    color: var(--text-secondary);
    font-size: var(--text-xs);
  }
  .field :global(.folder) {
    height: 28px;
    padding-left: var(--space-2);
    font-size: var(--text-md);
  }
  input {
    height: 28px;
    padding: 0 var(--space-2);
    border: var(--border-w) solid var(--border-strong);
    border-radius: var(--radius-md);
    background: var(--bg);
    color: var(--text-primary);
    font: inherit;
    font-size: var(--text-md);
    text-overflow: ellipsis;
    user-select: text;
  }
  input:focus-visible {
    border-color: var(--focus-ring);
    outline: var(--border-w) solid var(--focus-ring);
    outline-offset: 0;
  }
  .buttons {
    display: flex;
    justify-content: space-between;
    gap: var(--space-2);
  }
  .buttons button {
    height: 28px;
    padding: 0 var(--space-3);
    border-radius: var(--radius-md);
    font-size: var(--text-sm);
  }
  .remove {
    margin-left: calc(-1 * var(--space-2));
    color: var(--text-secondary);
  }
  .buttons .remove:hover {
    background: var(--surface-hover);
    color: var(--text-primary);
  }
  .remove:active {
    background: var(--surface-pressed);
  }
  .primary {
    min-width: 64px;
    background: var(--accent);
    color: var(--accent-text);
    font-weight: var(--weight-medium);
  }
  .primary:hover {
    background: color-mix(in oklab, var(--accent) 88%, black);
  }
  .primary:active {
    background: color-mix(in oklab, var(--accent) 80%, black);
  }
  @media (forced-colors: active) {
    .buttons button,
    .all {
      border: 1px solid ButtonText;
    }
    .star {
      fill: CanvasText;
      stroke: CanvasText;
    }
  }
</style>
