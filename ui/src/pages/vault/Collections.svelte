<script lang="ts">
  // Collections (VAULT_SPEC §12.1, a lazy chunk): every pinned folder and tag, and all tags by how often they are
  // used, each with Pin / Unpin. Pins follow the account to every device.
  import VIcon from '../../components/stash/VIcon.svelte';
  import Pinned from './Pinned.svelte';
  import { ops as api } from './api2';
  import { fail, go, load, searchSoon, vault } from './store.svelte';

  let { onrows }: { onrows: (x: number, y: number, rows: { id: string; label: string; danger?: boolean }[], pick: (id: string) => void) => void } = $props();

  const pinnedTags = $derived(new Set(vault.pinned.filter((p) => p.kind === 'tag').map((p) => p.tag!.toLowerCase())));

  async function toggle(tag: string): Promise<void> {
    const on = !pinnedTags.has(tag.toLowerCase());
    try {
      await api.pin({ kind: 'tag', tag }, on);
      vault.live = on ? `#${tag} pinned to Home` : `#${tag} unpinned`;
      void load(true);
    } catch (e) {
      fail(e);
    }
  }
  function show(tag: string): void {
    vault.tagFilters = [tag];
    vault.query = '';
    go({ view: 'home', folderId: '' });
    searchSoon();
  }
</script>

<div class="col">
  <section aria-labelledby="c-pins">
    <h2 id="c-pins">Pinned to Home</h2>
    <Pinned pins={vault.pinned} onmenu={onrows} />
  </section>
  <section aria-labelledby="c-tags">
    <h2 id="c-tags">All tags</h2>
    {#if vault.tags.length}
      <ul class="tags card">
        {#each vault.tags as t (t.tag)}
          <li>
            <button class="name" type="button" onclick={() => show(t.tag)}><VIcon name="tag" />#{t.tag}</button>
            <span class="n">{t.count.toLocaleString()} item{t.count === 1 ? '' : 's'}</span>
            <button class="button small" type="button" aria-pressed={pinnedTags.has(t.tag.toLowerCase())} onclick={() => toggle(t.tag)}>
              <VIcon name="pin" size={14} />{pinnedTags.has(t.tag.toLowerCase()) ? 'Pinned' : 'Pin'}
            </button>
          </li>
        {/each}
      </ul>
    {:else if !vault.loading}
      <p class="none">No tags yet. Right-click items and choose Tags… to add some.</p>
    {/if}
  </section>
</div>

<style>
  .col {
    display: flex;
    flex-direction: column;
    gap: var(--space-6);
    max-width: 1100px;
    padding: var(--space-2) var(--space-6) var(--space-6);
  }
  h2 {
    margin: 0 0 var(--space-3);
    font-size: var(--text-lg);
    font-weight: var(--weight-semibold);
  }
  /* A card of rows that behave like the sidebar's tab rows. */
  .tags {
    display: grid;
    gap: 2px;
    margin: 0;
    padding: var(--space-1);
    list-style: none;
  }
  li {
    display: flex;
    align-items: center;
    gap: var(--space-3);
    height: 40px;
    padding: 0 6px 0 var(--space-3);
    border-radius: var(--radius-md);
    transition: background-color var(--motion-micro) var(--ease-out);
  }
  li:hover {
    background: var(--surface-hover);
    transition-duration: var(--motion-instant);
  }
  .name {
    display: inline-flex;
    flex: 1;
    align-items: center;
    gap: var(--space-2);
    padding: 0;
    border: 0;
    background: none;
    color: var(--text-primary);
    font-weight: var(--weight-medium);
    text-align: left;
    cursor: pointer;
  }
  .name :global(.vi) {
    color: var(--text-secondary);
  }
  .n {
    color: var(--text-secondary);
    font-size: var(--text-sm);
    font-variant-numeric: tabular-nums;
  }
  [aria-pressed='true'] :global(.vi) {
    color: var(--accent);
  }
  .none {
    color: var(--text-secondary);
  }
</style>
