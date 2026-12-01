<script lang="ts">
  // veyra://vault/ (VLT-*, VAULT_SPEC §12): the frame — navigation, the top bar (breadcrumbs, search with
  // Ctrl/Cmd+K and #tag completion, grid / list, sort, details, New), the filter chips and the details pane host.
  // Everything inside the frame is ./Views.svelte, a lazy chunk requested right away (page JS budget, §12.7), and
  // through it the other lazy parts. Contract: docs/bridge/vault.md.
  import type { Component } from 'svelte';
  import FIcon from './FIcon.svelte';
  import Nav from './Nav.svelte';
  import { isMock } from './api';
  import { SORT_LABELS } from './core';
  import { searchSoon, setPrefs, start, vault } from './store.svelte';

  const mac = /Mac/.test(navigator.platform);
  let search: HTMLInputElement;
  const sugg = $state({ index: -1 });

  // The views and the frame's own handlers (./frame.ts) load at once, in parallel with the first data.
  let Views: Component | null = $state.raw(null);
  let fx = $state.raw<typeof import("./frame") | null>(null);
  void import('./Views.svelte').then((m) => (Views = m.default));
  void import('./frame').then((m) => (fx = m));
  void start();

  let Details: Component | null = $state.raw(null);
  $effect(() => {
    if (vault.prefs.details && !Details) void import('./Details.svelte').then((m) => (Details = m.default));
  });

  const vs = $derived(vault.status?.state);
  const blocked = $derived(vs === 'signed_out' || vs === 'unavailable' || vs === 'private');
  const showsItems = $derived(vault.searching || vault.route.view === 'files' || vault.route.view === 'recent' || vault.route.view === 'trash');
  const title = $derived(
    vault.searching
      ? 'Search'
      : vault.route.view === 'files'
        ? (vault.folder?.name ?? 'All files')
        : vault.route.view === 'trash'
          ? vault.route.folderId
            ? `Trash › ${vault.folder?.name ?? ''}`
            : 'Trash'
          : ({ home: 'Home', stash: 'Stash', collections: 'Collections', recent: 'Recent' } as Record<string, string>)[vault.route.view]!,
  );
  $effect(() => {
    document.title = title === 'Home' ? 'Vault' : `${title} · Vault`;
  });
  const crumbs = $derived(vault.route.view === 'files' && !vault.searching ? vault.path.map((c, i) => (i ? c : { ...c, name: 'All files' })) : []);
  let crumbOver = $state<string | null>(null);

  const suggestions = $derived(fx && vault.query.includes('#') ? fx.suggestionsFor(vault.query, vault.tags) : []);

  /** Ctrl/Cmd+K and "/" focus the search; the other page keys are the views chunk's. */
  function onKeydown(e: KeyboardEvent): void {
    const t = e.target as HTMLElement;
    const field = t instanceof HTMLInputElement || t instanceof HTMLTextAreaElement;
    if (((mac ? e.metaKey : e.ctrlKey) && e.key.toLowerCase() === 'k') || (e.key === '/' && !field && !vault.modal && !vault.editing)) {
      e.preventDefault();
      search.focus();
      search.select();
    }
  }
</script>

<svelte:window onkeydown={onKeydown} />

<div class="vt app" class:details={vault.prefs.details && showsItems && !blocked}>
  <Nav />

  <main class="main">
    <header class="top">
      <div class="title">
        {#if crumbs.length > 1}
          <ol class="crumbs" aria-label="Folder path">
            {#each crumbs as c, i (c.id)}
              <li>
                {#if i < crumbs.length - 1}
                  <a
                    href={c.id ? `#/files/${c.id}` : '#/files'}
                    class:over={crumbOver === c.id}
                    ondragover={(e) => fx?.crumbOver(e, c.id) && (crumbOver = c.id)}
                    ondragleave={() => (crumbOver = null)}
                    ondrop={(e) => ((crumbOver = null), fx?.crumbDrop(e, c.id))}>{c.name}</a
                  >
                  <FIcon name="chevron" size={12} />
                {:else}
                  <h1 aria-current="page">{c.name}</h1>
                {/if}
              </li>
            {/each}
          </ol>
        {:else}
          <h1>{title}</h1>
        {/if}
      </div>

      <div class="search field" role="search">
        <FIcon name="search" />
        <input
          bind:this={search}
          bind:value={vault.query}
          oninput={() => ((sugg.index = -1), searchSoon())}
          onkeydown={(e) => fx?.searchKey(e, search, suggestions, sugg)}
          type="search"
          role="combobox"
          placeholder="Search the Vault"
          aria-label="Search the Vault"
          aria-controls="vault-items"
          aria-autocomplete="list"
          aria-expanded={suggestions.length > 0}
          aria-activedescendant={sugg.index >= 0 ? `tag-s-${sugg.index}` : undefined}
          autocomplete="off"
          spellcheck="false"
          disabled={blocked}
        />
        {#if vault.query || vault.tagFilters.length}
          <button class="ib x" type="button" aria-label="Clear search" onclick={() => fx?.clearSearch()}><FIcon name="close" size={14} /></button>
        {:else}
          <kbd aria-hidden="true">{mac ? '⌘K' : 'Ctrl K'}</kbd>
        {/if}
        {#if suggestions.length}
          <ul class="menu sugg" role="listbox" aria-label="Tags">
            {#each suggestions as t, i (t)}
              <li id="tag-s-{i}" role="option" aria-selected={i === sugg.index}>
                <button type="button" tabindex="-1" onmousedown={(e) => e.preventDefault()} onclick={() => fx?.pickTag(search, t, sugg)}><FIcon name="tag" size={14} />#{t}</button>
              </li>
            {/each}
          </ul>
        {/if}
      </div>

      <div class="tools">
        {#if showsItems}
          <div class="seg" role="group" aria-label="View">
            <button class="ib" type="button" aria-label="Grid" title="Grid" aria-pressed={vault.prefs.view === 'grid'} onclick={() => setPrefs({ view: 'grid' })}><FIcon name="grid" /></button>
            <button class="ib" type="button" aria-label="List" title="List" aria-pressed={vault.prefs.view === 'list'} onclick={() => setPrefs({ view: 'list' })}><FIcon name="list" /></button>
          </div>
          <button class="ib" type="button" aria-label="Sort: {SORT_LABELS[vault.prefs.sort]}" title="Sort: {SORT_LABELS[vault.prefs.sort]}" aria-haspopup="menu" onclick={(e) => fx?.sortMenu(e)}><FIcon name="sort" /></button>
          <button class="ib" type="button" aria-label="Details" title="Details (i)" aria-pressed={vault.prefs.details} onclick={() => setPrefs({ details: !vault.prefs.details })}><FIcon name="panel" /></button>
        {/if}
        {#if blocked}
          <!-- Nothing to create while signed out / without a Vault. -->
        {:else if !vault.inTrash}
          <button class="button primary new" type="button" aria-haspopup="menu" onclick={(e) => fx?.newMenu(e)}><FIcon name="plus" /><span>New</span></button>
        {:else if !vault.route.folderId}
          <button class="button" type="button" disabled={!vault.items.length} onclick={() => import('./actions').then((m) => m.emptyTrash())}>Empty Trash</button>
        {/if}
      </div>
    </header>

    {#if Views}
      <Views />
    {:else}
      <div class="boot" aria-label="Loading" role="status"></div>
    {/if}
    {#if isMock}<p class="mock" title="window.cefQuery is missing: the data is from src/pages/vault/devMock.ts">Development mock</p>{/if}
  </main>

  {#if vault.prefs.details && showsItems && !blocked && Details}<Details />{/if}
</div>
<p class="sr-only" aria-live="polite">{vault.live}</p>

<style>
  .app {
    display: grid;
    grid-template-columns: auto minmax(0, 1fr);
    height: 100%;
  }
  .app.details {
    grid-template-columns: auto minmax(0, 1fr) var(--pane-w);
  }
  /* The views' scrollers name their scroll timeline (--vs): the bar's hairline shows once something scrolls under it. */
  .main {
    position: relative;
    display: flex;
    flex-direction: column;
    min-width: 0;
    min-height: 0;
    timeline-scope: --vs;
  }
  .top {
    position: relative;
    display: flex;
    align-items: center;
    gap: var(--space-4);
    min-height: 68px;
    padding: var(--space-3) var(--space-6) var(--space-2);
  }
  .top::after {
    content: '';
    position: absolute;
    inset: auto 0 0;
    height: 1px;
    background: var(--border);
    opacity: 0;
    animation: vt-edge linear both;
    animation-timeline: --vs;
    animation-range: 0 24px;
  }
  @keyframes -global-vt-edge {
    to {
      opacity: 1;
    }
  }
  .title {
    flex: 1 1 0;
    min-width: 0;
  }
  h1 {
    margin: 0;
    overflow: hidden;
    font-size: var(--text-4xl);
    line-height: 1.25;
    text-overflow: ellipsis;
    white-space: nowrap;
  }
  .crumbs {
    display: flex;
    align-items: center;
    min-width: 0;
    margin: 0;
    padding: 0;
    list-style: none;
  }
  .crumbs li {
    display: flex;
    flex: 0 1 auto;
    align-items: center;
    gap: 2px;
    min-width: 3.5em;
    color: var(--text-tertiary);
  }
  /* The open folder keeps its name; the path before it gives way first. */
  .crumbs li:last-child {
    flex: 0 0 auto;
    max-width: 65%;
    min-width: 0;
  }
  .crumbs a {
    max-width: 180px;
    padding: 2px 6px;
    overflow: hidden;
    border-radius: var(--radius-md);
    color: var(--text-secondary);
    font-size: var(--text-lg);
    font-weight: var(--weight-medium);
    text-decoration: none;
    text-overflow: ellipsis;
    white-space: nowrap;
    transition: background-color var(--motion-micro) var(--ease-out);
  }
  .crumbs a:hover {
    background: var(--surface-hover);
    color: var(--text-primary);
    transition-duration: var(--motion-instant);
  }
  .crumbs a.over {
    background: var(--accent-soft);
    box-shadow: inset 0 0 0 1.5px var(--accent);
    color: var(--accent);
  }
  .crumbs h1 {
    padding-left: 6px;
  }
  /* The kit's .field: a quiet box at rest, the focus halo while typing. */
  .search {
    position: relative;
    display: flex;
    flex: 0 1 380px;
    align-items: center;
    gap: var(--space-2);
    height: 34px;
    padding: 0 5px 0 10px;
    color: var(--text-secondary);
  }
  .search input {
    flex: 1;
    min-width: 0;
    height: 100%;
    border: 0;
    outline: none;
    background: transparent;
    color: var(--text-primary);
  }
  .search input::placeholder {
    color: var(--text-secondary);
  }
  .search input::-webkit-search-cancel-button {
    display: none;
  }
  .x {
    width: 24px;
    height: 24px;
  }
  .sugg {
    position: absolute;
    top: calc(100% + 6px);
    right: 0;
    left: 0;
    margin: 0;
    list-style: none;
  }
  .sugg button {
    display: flex;
    align-items: center;
    gap: var(--space-2);
    width: 100%;
    height: 30px;
    padding: 0 var(--space-2);
    border: 0;
    border-radius: var(--radius-md);
    background: none;
    color: var(--text-primary);
    font-size: var(--text-md);
  }
  .sugg [aria-selected='true'] button,
  .sugg button:hover {
    background: var(--surface-hover);
  }
  .tools {
    display: flex;
    flex: none;
    align-items: center;
    gap: 2px;
  }
  /* Grid / list: a well with the chosen view as a lifted sheet. */
  .seg {
    display: flex;
    gap: 2px;
    margin-right: var(--space-1);
    padding: 2px;
    border-radius: 9px;
    background: var(--surface-hover);
  }
  .seg .ib {
    width: 30px;
    height: 28px;
  }
  .seg [aria-pressed='true'] {
    background: var(--tab-active);
    box-shadow: var(--rim), var(--shadow-1);
  }
  .new {
    margin-left: var(--space-2);
  }
  .boot {
    flex: 1;
  }
  .mock {
    position: absolute;
    right: var(--space-4);
    bottom: var(--space-2);
    margin: 0;
    color: var(--text-tertiary);
    font-size: var(--text-2xs);
    pointer-events: none;
  }
  @media (max-width: 900px) {
    .top {
      flex-wrap: wrap;
    }
    .search {
      flex-basis: 100%;
      order: 3;
    }
    .app.details {
      grid-template-columns: auto minmax(0, 1fr);
    }
  }
  @media (max-width: 600px) {
    .app {
      grid-template-columns: minmax(0, 1fr);
      grid-template-rows: auto minmax(0, 1fr);
    }
    .top {
      padding-inline: var(--space-4);
    }
    h1 {
      font-size: var(--text-3xl);
    }
    .new span {
      display: none;
    }
  }
</style>
