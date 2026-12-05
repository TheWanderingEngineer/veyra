<script lang="ts">
  // Move to… / Copy to… (VAULT_SPEC §12.1, §12.6): the folder tree (ARIA tree: Up/Down move, Right opens, Left
  // closes or goes to the parent, Enter picks), loaded a level at a time (vault.folders); a search over every folder
  // (vault.search type:folder); "New folder" in the chosen one. Moving a folder into itself is refused by the
  // browser (reported as "can't be moved into itself").
  import type { VaultItem } from '../../../lib/vault-types';
  import Modal from './Modal.svelte';
  import VIcon from '../../../components/stash/VIcon.svelte';
  import { api as reads } from '../api';
  import { ops as api } from '../api2';
  import { errorText, freeName } from '../model';
  import { vault } from '../store.svelte';
  import { move } from '../ops';

  let { items, copy = false, onclose }: { items: VaultItem[]; copy?: boolean; onclose: () => void } = $props();

  interface Node {
    id: string;
    name: string;
    depth: number;
    open: boolean;
    loaded: boolean;
    kids: Node[];
  }
  const root: Node = $state({ id: '', name: 'Vault', depth: 0, open: true, loaded: false, kids: [] });
  let chosen = $state(vault.target);
  let query = $state('');
  let found: { id: string; name: string }[] = $state([]);
  let error = $state('');
  let busy = $state(false);
  let treeEl: HTMLElement | undefined = $state();
  const moving = $derived(new Set(items.map((i) => i.id)));

  async function expand(n: Node): Promise<void> {
    n.open = true;
    if (n.loaded) return;
    try {
      const list = await api.folders(n.id);
      n.kids = list.filter((f) => !moving.has(f.id)).map((f) => ({ id: f.id, name: f.name, depth: n.depth + 1, open: false, loaded: false, kids: [] }));
      n.loaded = true;
    } catch (e) {
      error = errorText(e);
    }
  }
  void expand(root);

  const flat = $derived.by(() => {
    const out: Node[] = [];
    const walk = (n: Node) => {
      out.push(n);
      if (n.open) n.kids.forEach(walk);
    };
    walk(root);
    return out;
  });

  let searchTimer: ReturnType<typeof setTimeout> | undefined;
  function onSearch(): void {
    clearTimeout(searchTimer);
    const q = query.trim();
    if (!q) return void (found = []);
    searchTimer = setTimeout(async () => {
      try {
        const r = await reads.search({ query: `${q} type:folder`, limit: 50 });
        found = r.items.filter((f) => f.kind === 'folder' && !moving.has(f.id)).map((f) => ({ id: f.id, name: f.name }));
      } catch (e) {
        error = errorText(e);
      }
    }, 150);
  }

  function onTreeKey(e: KeyboardEvent): void {
    const i = flat.findIndex((n) => n.id === chosen);
    const n = flat[i];
    if (!n) return;
    if (e.key === 'ArrowDown') chosen = flat[Math.min(flat.length - 1, i + 1)]!.id;
    else if (e.key === 'ArrowUp') chosen = flat[Math.max(0, i - 1)]!.id;
    else if (e.key === 'ArrowRight') {
      if (!n.open) void expand(n);
      else if (n.kids[0]) chosen = n.kids[0].id;
    } else if (e.key === 'ArrowLeft') {
      if (n.open && n.id) n.open = false;
      else {
        const parent = flat.slice(0, i).reverse().find((p) => p.depth === n.depth - 1);
        if (parent) chosen = parent.id;
      }
    } else if (e.key === 'Enter') void save();
    else return;
    e.preventDefault();
    queueMicrotask(() => treeEl?.querySelector<HTMLElement>('[aria-selected="true"]')?.focus());
  }

  async function newFolder(): Promise<void> {
    const parent = flat.find((n) => n.id === chosen) ?? root;
    await expand(parent);
    try {
      const f = await api.createFolder(parent.id, freeName('New folder', parent.kids.map((k) => k.name)));
      parent.kids = [...parent.kids, { id: f.id, name: f.name, depth: parent.depth + 1, open: false, loaded: true, kids: [] }];
      chosen = f.id;
    } catch (e) {
      error = errorText(e);
    }
  }

  async function save(): Promise<void> {
    busy = true;
    onclose();
    await move(items.map((i) => i.id), chosen, copy);
    busy = false;
  }
  const verb = $derived(copy ? 'Copy' : 'Move');
  const what = $derived(items.length === 1 ? `“${items[0]!.name}”` : `${items.length} items`);
  const uid = $props.id();
</script>

<Modal title="{verb} {what} to…" {onclose} onsubmit={save} wide>
  <label class="search field">
    <VIcon name="search" />
    <input type="search" bind:value={query} oninput={onSearch} placeholder="Find a folder" aria-label="Find a folder" autocomplete="off" />
  </label>
  {#if query.trim()}
    <ul class="tree" role="listbox" aria-label="Folders found">
      {#each found as f (f.id)}
        <li role="option" aria-selected={chosen === f.id} tabindex="-1" class:sel={chosen === f.id} onclick={() => (chosen = f.id)} ondblclick={save} onkeydown={(e) => e.key === 'Enter' && save()}>
          <VIcon name="folder" />{f.name}
        </li>
      {:else}
        <li class="none">No folder matches.</li>
      {/each}
    </ul>
  {:else}
    <ul class="tree" role="tree" aria-label="Folders" bind:this={treeEl} onkeydown={onTreeKey}>
      {#each flat as n (n.id)}
        <!-- svelte-ignore a11y_click_events_have_key_events (the tree takes the keys: onTreeKey) -->
        <li
          role="treeitem"
          aria-selected={chosen === n.id}
          aria-expanded={n.loaded && !n.kids.length ? undefined : n.open}
          aria-level={n.depth + 1}
          tabindex={chosen === n.id ? 0 : -1}
          class:sel={chosen === n.id}
          style:padding-left="{8 + n.depth * 18}px"
          onclick={() => (chosen = n.id)}
          ondblclick={save}
        >
          <button
            class="tw"
            class:open={n.open}
            class:leaf={n.loaded && !n.kids.length}
            type="button"
            tabindex="-1"
            aria-hidden="true"
            onclick={(e) => {
              e.stopPropagation();
              if (n.open && n.id) n.open = false;
              else void expand(n);
            }}><VIcon name="chevron" size={12} /></button
          >
          <VIcon name={n.id ? 'folder' : 'vault'} />
          <span class="nm">{n.name}</span>
          {#if n.id === vault.target && !copy}<span class="here">current</span>{/if}
        </li>
      {/each}
    </ul>
  {/if}
  {#if error}<p class="err" role="alert" id="{uid}-e">{error}</p>{/if}
  {#snippet actions()}
    <button class="button new" type="button" onclick={newFolder}><VIcon name="plus" />New folder</button>
    <button class="button" type="button" onclick={onclose}>Cancel</button>
    <button class="button primary" type="submit" disabled={busy || (!copy && chosen === vault.target && items.every((i) => i.parentId === chosen))}>{verb} here</button>
  {/snippet}
</Modal>

<style>
  .search {
    display: flex;
    align-items: center;
    gap: var(--space-2);
    color: var(--text-secondary);
  }
  .search input {
    flex: 1;
    min-width: 0;
    border: 0;
    outline: none;
    background: transparent;
    color: var(--text-primary);
  }
  .search input::placeholder {
    color: var(--text-secondary);
  }
  .tree {
    height: min(320px, 50vh);
    margin: 0;
    padding: var(--space-1);
    border-radius: var(--radius-lg);
    background: var(--surface);
    box-shadow: inset 0 0 0 var(--border-w) var(--border);
    list-style: none;
    overflow-y: auto;
    scrollbar-width: thin;
  }
  li {
    display: flex;
    align-items: center;
    gap: var(--space-2);
    height: 32px;
    padding: 0 var(--space-2);
    border-radius: var(--radius-md);
    color: var(--text-primary);
    cursor: default;
    transition: background-color var(--motion-micro) var(--ease-out);
  }
  li:hover {
    background: var(--surface-hover);
    transition-duration: var(--motion-instant);
  }
  li > :global(.vi) {
    color: var(--text-secondary);
  }
  li.sel {
    background: var(--accent-soft);
    box-shadow: inset 0 0 0 1px color-mix(in oklab, var(--accent) 45%, transparent);
  }
  li.sel > :global(.vi) {
    color: var(--accent);
  }
  li:focus-visible {
    outline: var(--focus-w) solid var(--focus-ring);
    outline-offset: -2px;
  }
  .none {
    color: var(--text-secondary);
  }
  .tw {
    display: grid;
    place-items: center;
    width: 18px;
    height: 18px;
    padding: 0;
    border: 0;
    background: none;
    color: var(--text-secondary);
    cursor: pointer;
    transition: transform var(--motion-micro) var(--ease-standard);
  }
  .tw.open {
    transform: rotate(90deg);
  }
  .tw.leaf {
    visibility: hidden;
  }
  .nm {
    flex: 1;
    overflow: hidden;
    text-overflow: ellipsis;
    white-space: nowrap;
  }
  .here {
    color: var(--text-secondary);
    font-size: var(--text-xs);
  }
  .new {
    margin-right: auto;
  }
</style>
