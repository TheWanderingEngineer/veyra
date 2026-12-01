<script lang="ts">
  // Home of veyra://vault/ (VAULT_SPEC §12.1): Pinned collections, the 12 newest items from every device, the most
  // used tags, and the Stash column (≥ 1200 px wide; a section below that). An empty Vault shows the large drop card
  // with New folder / New note / Upload.
  import type { Component } from 'svelte';
  import VIcon from '../../components/stash/VIcon.svelte';
  import Items from './Items.svelte';
  import Pinned from './Pinned.svelte';
  import { stashCall } from './api';
  import { ops } from './api2';
  import { go, listen, openFolder, searchSoon, vault } from './store.svelte';

  interface Props {
    now: number;
    onmenu: (x: number, y: number, where: 'items' | 'empty') => void;
    onrows: (x: number, y: number, rows: { id: string; label: string; danger?: boolean }[], pick: (id: string) => void) => void;
    onnew: (what: 'newFolder' | 'newNote' | 'upload') => void;
  }
  let { now, onmenu, onrows, onnew }: Props = $props();

  // The Stash column is a lazy chunk shared with the sidebar popover.
  let Stash: Component<any> | null = $state.raw(null);
  void import('../../components/stash/StashPanel.svelte').then((m) => (Stash = m.default));
  const openVault = (folderId?: string) => (folderId === undefined ? go({ view: 'stash', folderId: '' }) : openFolder(folderId));

  const empty = $derived(!!vault.home && !vault.home.recent.length && !vault.home.pinned.length && !vault.loading);

  function filterTag(tag: string): void {
    vault.tagFilters = [tag];
    vault.query = '';
    searchSoon();
  }
  async function pinTag(e: MouseEvent, tag: string): Promise<void> {
    e.stopPropagation();
    try {
      await ops.pin({ kind: 'tag', tag }, true);
      vault.live = `#${tag} pinned to Home`;
    } catch {
      /* The toast comes from the reload's failure, if any. */
    }
  }
</script>

<div class="home">
  <div class="main">
    {#if empty}
      <section class="dropcard" aria-labelledby="dc-t">
        <span class="mark" aria-hidden="true"><VIcon name="upload" size={28} /></span>
        <h2 id="dc-t">Drop anything here</h2>
        <p>Files, folders, images, links or text. Everything is encrypted on this device before it goes to your server.</p>
        <div class="row">
          <button class="button primary" type="button" onclick={() => onnew('upload')}><VIcon name="upload" />Choose files</button>
          <button class="button" type="button" onclick={() => onnew('newFolder')}><VIcon name="folder" />New folder</button>
          <button class="button" type="button" onclick={() => onnew('newNote')}><VIcon name="note" />New note</button>
        </div>
      </section>
    {:else}
      <section aria-labelledby="h-pinned">
        <div class="sh"><h2 id="h-pinned">Pinned</h2><a class="all" href="#/collections">Collections</a></div>
        {#if vault.home}
          <Pinned pins={vault.home.pinned} onmenu={onrows} />
        {:else}
          <div class="skel-row" aria-hidden="true">{#each [0, 1, 2, 3] as k (k)}<span class="skel"></span>{/each}</div>
        {/if}
      </section>

      <section aria-labelledby="h-recent">
        <div class="sh"><h2 id="h-recent">Recent</h2><a class="all" href="#/recent">View all <VIcon name="chevron" size={12} /></a></div>
        {#if vault.home}
          {#if vault.home.recent.length}
            <Items items={vault.home.recent} {now} label="Recent items" {onmenu} flat />
          {:else}
            <p class="none">Nothing yet. New and changed items from every device show up here.</p>
          {/if}
        {:else}
          <div class="skel-row" aria-hidden="true">{#each [0, 1, 2, 3, 4] as k (k)}<span class="skel tall"></span>{/each}</div>
        {/if}
      </section>

      {#if vault.home?.tags.length}
        <section aria-labelledby="h-tags">
          <div class="sh"><h2 id="h-tags">Tags</h2></div>
          <div class="tagrow">
            {#each vault.home.tags as t (t.tag)}
              <span class="tchip">
                <button class="chip" type="button" onclick={() => filterTag(t.tag)}>#{t.tag}<span class="n">{t.count}</span></button>
                <button class="pinit" type="button" aria-label="Pin #{t.tag} to Home" title="Pin to Home" onclick={(e) => pinTag(e, t.tag)}><VIcon name="pin" size={12} /></button>
              </span>
            {/each}
          </div>
        </section>
      {/if}
    {/if}
  </div>

  <aside class="side card lg" aria-label="Stash">
    {#if Stash}
      <Stash call={stashCall} subscribe={listen} layout="column" limit={6} onopenvault={openVault} />
      <a class="all open-stash" href="#/stash">Open Stash <VIcon name="chevron" size={12} /></a>
    {/if}
  </aside>
</div>

<style>
  .home {
    display: grid;
    grid-template-columns: minmax(0, 1fr) 300px;
    gap: var(--space-6);
    align-items: start;
    min-height: 100%;
    padding: var(--space-2) var(--space-6) var(--space-6);
  }
  .main {
    display: flex;
    flex-direction: column;
    gap: 28px;
    min-width: 0;
  }
  .sh {
    display: flex;
    align-items: baseline;
    justify-content: space-between;
    margin: 0 2px var(--space-3);
  }
  h2 {
    margin: 0;
    font-size: var(--text-lg);
    font-weight: var(--weight-semibold);
  }
  .all {
    display: inline-flex;
    align-items: center;
    gap: 2px;
    padding: 2px 6px;
    margin-right: -6px;
    border-radius: var(--radius-sm);
    color: var(--text-secondary);
    font-size: var(--text-sm);
    font-weight: var(--weight-medium);
    text-decoration: none;
    transition: background-color var(--motion-micro) var(--ease-out);
  }
  .all:hover {
    background: var(--surface-hover);
    color: var(--text-primary);
    transition-duration: var(--motion-instant);
  }
  .none {
    margin: 0;
    color: var(--text-secondary);
  }
  .tagrow {
    display: flex;
    flex-wrap: wrap;
    gap: 6px;
  }
  .tchip {
    position: relative;
    display: inline-flex;
  }
  .tchip .chip {
    padding-right: 30px;
  }
  .n {
    color: var(--text-secondary);
    font-size: var(--text-2xs);
    font-variant-numeric: tabular-nums;
  }
  .pinit {
    position: absolute;
    top: 4px;
    right: 4px;
    display: grid;
    place-items: center;
    width: 20px;
    height: 20px;
    padding: 0;
    border: 0;
    border-radius: var(--radius-full);
    background: none;
    color: var(--text-secondary);
    opacity: 0;
    cursor: pointer;
    transition: opacity var(--motion-micro) var(--ease-out);
  }
  .tchip:hover .pinit,
  .pinit:focus-visible {
    opacity: 1;
  }
  .pinit:hover {
    background: var(--surface-hover);
    color: var(--text-primary);
  }
  /* The Stash column: a card (kit .card.lg). */
  .side {
    position: sticky;
    top: 0;
    display: flex;
    flex-direction: column;
    gap: var(--space-2);
    padding: var(--space-4);
  }
  .open-stash {
    align-self: flex-end;
  }
  .dropcard {
    display: flex;
    flex-direction: column;
    align-items: center;
    gap: var(--space-2);
    padding: 12vh var(--space-6);
    border: 1.5px dashed var(--border-strong);
    border-radius: var(--radius-xl);
    text-align: center;
  }
  .dropcard h2 {
    font-size: var(--text-3xl);
    font-feature-settings: var(--font-display-features);
    letter-spacing: -0.02em;
  }
  .dropcard p {
    max-width: 46ch;
    margin: 0;
    color: var(--text-secondary);
  }
  .mark {
    display: grid;
    place-items: center;
    width: 56px;
    height: 56px;
    margin-bottom: var(--space-3);
    border-radius: var(--radius-xl);
    background: var(--surface);
    box-shadow: var(--sheet-shadow), 0 6px 16px -8px light-dark(rgb(19 18 26 / 0.18), rgb(0 0 0 / 0.5));
    color: var(--accent);
  }
  .row {
    display: flex;
    flex-wrap: wrap;
    justify-content: center;
    gap: var(--space-2);
    margin-top: var(--space-4);
  }
  /* Loading: still placeholders (no pulse). */
  .skel-row {
    display: grid;
    grid-template-columns: repeat(auto-fill, minmax(168px, 1fr));
    gap: var(--gap);
  }
  .skel {
    height: 150px;
    border-radius: var(--radius-xl);
    background: var(--skeleton);
  }
  .skel.tall {
    height: 240px;
  }
  @media (max-width: 1199px) {
    .home {
      grid-template-columns: minmax(0, 1fr);
    }
    .side {
      position: static;
    }
  }
  @media (max-width: 600px) {
    .home {
      padding: var(--space-2) var(--space-4) var(--space-5);
    }
  }
</style>
