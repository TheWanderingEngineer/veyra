<script lang="ts">
  // The star's inline bookmark editor (BMK-001): name and folder of the page's bookmark, Remove and Done. A lazy
  // chunk (BookmarkStar.svelte loads it on first use; sidebar budget, PERF-013). Data: bookmarks.tree, .update,
  // .move, .remove (docs/bridge/bookmarks.md). Closing it any way but Escape or Remove keeps the edited name.
  import { onMount } from 'svelte';
  import { call } from '../../lib/store.svelte';
  import { displayTitle, field, flattenFolders, parseTree, type TreeNode } from './model';

  let { item, ids, onclose }: { item: { id: number; parentId: number; title: string }; ids: number[]; onclose: () => void } =
    $props();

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
    onclose();
  }

  onMount(() => {
    call('bookmarks.tree', { foldersOnly: true }).then(
      (reply) => (folders = flattenFolders(parseTree(field(reply, 'roots')))),
      () => (folders = []),
    );
    nameInput?.select();
    // Closed from outside (a click elsewhere, the star, navigating away): keep the edited name.
    return save;
  });

  async function moveTo(parentId: number) {
    if (parentId !== item.parentId) await call('bookmarks.move', { ids: [item.id], parentId }).catch(() => {});
  }

  function removeBookmark() {
    discard = true;
    // Un-stars the page: every bookmark of this URL goes to Recently deleted (restorable for 30 days).
    if (ids.length) void call('bookmarks.remove', { ids }).catch(() => {});
    onclose();
  }

  function onKeydown(e: KeyboardEvent) {
    if (e.key === 'Escape') {
      e.preventDefault();
      discard = true;
      onclose();
    } else if (e.key === 'Enter' && e.target instanceof HTMLInputElement) {
      e.preventDefault();
      done();
    }
  }
</script>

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
        <option value={f.node.id} selected={f.node.id === item.parentId}>{'  '.repeat(f.depth)}{displayTitle(f.node)}</option>
      {/each}
    </select>
  </label>
  <div class="buttons">
    <button type="button" onclick={removeBookmark}>Remove</button>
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
    gap: var(--space-2);
    max-width: 280px;
    margin-left: auto;
    padding: var(--space-3);
    border: var(--border-w) solid var(--border-strong);
    border-radius: var(--radius-lg);
    background: var(--surface);
    box-shadow: var(--shadow-popover);
  }
  label {
    display: grid;
    grid-template-columns: minmax(0, 1fr);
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
  .buttons button:active {
    background: var(--surface-pressed);
  }
  .primary {
    background: var(--accent);
    color: var(--accent-text);
  }
  .buttons .primary:hover {
    background: color-mix(in oklab, var(--accent) 88%, black);
  }
  .buttons .primary:active {
    background: color-mix(in oklab, var(--accent) 80%, black);
  }
  @media (forced-colors: active) {
    .buttons button {
      border: 1px solid ButtonText;
    }
  }
</style>
