<script lang="ts">
  // The live background library (NTP-006): every clip of the browser's catalog as a poster card, grouped by mood
  // (the collections), with instant search over names, tags and collections, a "Downloaded" filter and a hover
  // preview. Its own lazy chunk, opened from the Customize panel ("Open library").
  //
  // Light by design (NTP-007): nothing is fetched to open it. A card's poster is asked for when the card comes into
  // view (IntersectionObserver), its tiny preview loop only while the pointer or the focus rests on it (never with
  // reduced motion), a clip's video only when it is chosen. Choosing a clip that is not on this device downloads it
  // (a ring on the card) and applies it once ready; the browser then deletes the clips no profile uses.
  //
  // Keyboard: arrows move between cards (rows and columns as laid out, mirrored right to left), Home/End, Enter or
  // Space choose, "/" goes to the search, Escape clears the search, then closes. Large catalogs stay smooth: cards
  // off screen skip layout and paint (content-visibility) and hold no video.
  import { onMount } from 'svelte';
  import type { LiveBackground } from '../config';
  import Glyph from '../Glyph.svelte';
  import { bytesOnDevice, formatBytes, formatSeconds, isBusy, progressOf, type LiveItem } from './parse';
  import { countClips, librarySections, moveInGrid, words, type LibraryFilter } from './search';
  import Heart from './Heart.svelte';
  import { chooseLive, isFavorite, live, loadLive, requestPosters, requestPreview, setFavorite } from './store.svelte';

  let {
    background,
    inUse,
    isPrivate,
    pickFor,
    onClose,
  }: {
    background: string;
    /** Every style's background (a download replaced by another pick is cancelled unless one of them shows it). */
    inUse: string[];
    isPrivate: boolean;
    /** Makes the change that chooses |bg| for the current style (made now, applied now or once downloaded). */
    pickFor: (bg: LiveBackground) => () => void;
    onClose: () => void;
  } = $props();

  let dialog: HTMLDialogElement | undefined = $state();
  let search: HTMLInputElement | undefined = $state();
  let scroller: HTMLDivElement | undefined = $state();
  let query = $state('');
  let filter = $state<LibraryFilter>('all');
  let error = $state('');
  let focusId = $state('');
  let hoverId = $state('');
  let playingId = $state('');

  const reducedQuery = matchMedia('(prefers-reduced-motion: reduce)');
  let reduced = $state(reducedQuery.matches);
  const canDownload = $derived(!isPrivate && live.available);

  const currentId = $derived(background.startsWith('live:') ? background.slice(5) : '');
  const collectionName = (id: string) => live.collections.find((c) => c.id === id)?.name ?? '';
  const searching = $derived(words(query).length > 0);
  const favorites = $derived(new Set(live.favorites));
  const sections = $derived(librarySections(live.items, live.collections, query, filter, favorites));
  const shown = $derived(sections.flatMap((s) => s.items));
  const counts = $derived(countClips(live.items, live.collections, query, favorites));
  const onDevice = $derived(live.items.filter((x) => x.video));
  const deviceBytes = $derived(live.items.reduce((n, x) => n + bytesOnDevice(x), 0));
  // The card that takes Tab: the one focused last, else the clip in use, else the first.
  const tabId = $derived(
    shown.some((x) => x.id === focusId) ? focusId : shown.some((x) => x.id === currentId) ? currentId : (shown[0]?.id ?? ''),
  );

  onMount(() => {
    dialog?.showModal();
    void loadLive();
    const onReduced = () => (reduced = reducedQuery.matches);
    reducedQuery.addEventListener('change', onReduced);
    return () => {
      reducedQuery.removeEventListener('change', onReduced);
      observer?.disconnect();
      clearTimeout(hoverTimer);
    };
  });

  // Back to the top when the filter or the search changes (the old position means nothing in the new list).
  $effect(() => {
    void filter;
    void query;
    scroller?.scrollTo({ top: 0 });
  });

  // ---------------------------------------------------------------------------------------------------------
  // Posters: asked for as cards come into view (with a margin, so they are there when scrolled to).

  let observer: IntersectionObserver | null = null;
  function seen(node: HTMLElement, id: string) {
    observer ??= new IntersectionObserver(
      (entries) => {
        const ids = entries.filter((e) => e.isIntersecting).map((e) => (e.target as HTMLElement).dataset.id ?? '');
        if (ids.length) requestPosters(ids.filter(Boolean));
      },
      { root: scroller ?? null, rootMargin: '320px 0px' },
    );
    node.dataset.id = id;
    observer.observe(node);
    return {
      update(next: string) {
        node.dataset.id = next;
      },
      destroy() {
        observer?.unobserve(node);
      },
    };
  }

  // ---------------------------------------------------------------------------------------------------------
  // Hover previews: after a short rest on a card (a pointer passing over fetches nothing).

  let hoverTimer = 0;
  function rest(id: string) {
    clearTimeout(hoverTimer);
    // The query itself: its change event comes only with the next frame.
    if (reducedQuery.matches) return;
    hoverTimer = window.setTimeout(() => {
      hoverId = id;
      requestPreview(id);
    }, 220);
  }
  function leave(id: string) {
    clearTimeout(hoverTimer);
    if (hoverId === id) hoverId = '';
    if (playingId === id) playingId = '';
  }

  // ---------------------------------------------------------------------------------------------------------
  // Choosing

  async function choose(item: LiveItem) {
    error = '';
    focusId = item.id;
    if (!item.video && !canDownload) return;
    try {
      await chooseLive(item, pickFor(`live:${item.id}`), canDownload, inUse);
    } catch {
      error = `Could not start the download of “${item.name}”.`;
    }
  }

  // ---------------------------------------------------------------------------------------------------------
  // Keyboard

  function cards(): HTMLButtonElement[] {
    return scroller ? [...scroller.querySelectorAll<HTMLButtonElement>('button.tile')] : [];
  }
  function focusCard(el: HTMLButtonElement | undefined) {
    if (!el) return;
    focusId = el.dataset.id ?? '';
    el.focus({ preventScroll: true });
    el.scrollIntoView({ block: 'nearest', behavior: reduced ? 'auto' : 'smooth' });
  }

  function gridKeys(event: KeyboardEvent) {
    // F on a card: favorite it or not (the heart on the card does the same for the mouse).
    if ((event.key === 'f' || event.key === 'F') && !event.ctrlKey && !event.metaKey && !event.altKey) {
      const card = (event.target as HTMLElement).closest<HTMLButtonElement>('button.tile');
      const item = card && live.items.find((x) => x.id === card.dataset.id);
      if (!item) return;
      event.preventDefault();
      setFavorite(item.id, !isFavorite(item.id)).catch(() => (error = `Could not change the favorites.`));
      return;
    }
    if (!['ArrowLeft', 'ArrowRight', 'ArrowUp', 'ArrowDown', 'Home', 'End'].includes(event.key)) return;
    const list = cards();
    const from = list.indexOf(document.activeElement as HTMLButtonElement);
    if (from < 0) return;
    event.preventDefault();
    // Columns as laid out: a card's position in its row (rows by their top edge).
    const columns: number[] = [];
    let top = -Infinity;
    let column = 0;
    for (const el of list) {
      // The card's top on screen (offsetTop would be its place in its cell, which holds the heart too).
      const y = el.getBoundingClientRect().top;
      column = Math.abs(y - top) > 4 ? 0 : column + 1;
      top = Math.abs(y - top) > 4 ? y : top;
      columns.push(column);
    }
    const rtl = getComputedStyle(scroller!).direction === 'rtl';
    focusCard(list[moveInGrid(columns, from, event.key, rtl)]);
  }

  function dialogKeys(event: KeyboardEvent) {
    const typing = event.target instanceof HTMLInputElement;
    if (event.key === 'Escape' && !event.defaultPrevented) {
      // Closed here rather than by the browser: Chromium may close a dialog opened without a click together with the
      // one under it (Customize) on a single Escape.
      event.preventDefault();
      dialog?.close();
    } else if (event.key === '/' && !typing && !event.ctrlKey && !event.metaKey && !event.altKey) {
      event.preventDefault();
      search?.focus();
      search?.select();
    }
  }

  function searchKeys(event: KeyboardEvent) {
    if (event.key === 'Escape' && query) {
      // The first Escape clears the search; the next one closes.
      event.preventDefault();
      event.stopPropagation();
      query = '';
    } else if (event.key === 'ArrowDown' || (event.key === 'Enter' && shown.length)) {
      event.preventDefault();
      const list = cards();
      focusCard(list.find((el) => el.dataset.id === tabId) ?? list[0]);
      if (event.key === 'Enter' && searching && shown[0]) void choose(shown[0]);
    }
  }

  // A click on the dimmed page around the sheet closes it.
  function backdropClick(event: MouseEvent) {
    if (event.target === dialog) dialog?.close();
  }

  function stateText(item: LiveItem, selected: boolean, waiting: boolean): string {
    if (isBusy(item)) {
      if (item.state === 'verifying') return 'Checking…';
      if (item.state === 'queued') return waiting ? 'Waiting…' : 'Queued';
      return `Downloading ${Math.round(progressOf(item) * 100)}%`;
    }
    if (item.state === 'failed') return 'Download failed · Try again';
    if (selected) return 'In use';
    if (item.video) return 'On this device';
    return formatBytes(item.bytes);
  }

  const R = 15;
  const C = 2 * Math.PI * R;
</script>

<!-- svelte-ignore a11y_click_events_have_key_events, a11y_no_noninteractive_element_interactions -->
<dialog
  bind:this={dialog}
  class="library"
  aria-labelledby="library-title"
  onclose={onClose}
  onclick={backdropClick}
  onkeydown={dialogKeys}
>
  <header class="top">
    <div class="titles">
      <h2 id="library-title">Live backgrounds</h2>
      <p class="sub">{live.items.length} video loops · a still camera, only the scene moves</p>
    </div>
    <label class="search">
      <Glyph name="search" size={16} />
      <input
        bind:this={search}
        bind:value={query}
        type="text"
        spellcheck="false"
        autocomplete="off"
        placeholder="Search rain, cat, snow, coffee…"
        aria-label="Search live backgrounds"
        aria-controls="library-grid"
        onkeydown={searchKeys}
      />
      {#if query}
        <button type="button" class="clear" aria-label="Clear search" onclick={() => ((query = ''), search?.focus())}>
          <Glyph name="close" size={14} />
        </button>
      {:else}
        <kbd aria-hidden="true">/</kbd>
      {/if}
    </label>
    <button type="button" class="icon" aria-label="Close" onclick={() => dialog?.close()}><Glyph name="close" /></button>
  </header>

  <div class="main">
    <nav class="filters" aria-label="Collections">
      {#snippet chip(id: string, name: string, title = '')}
        <button
          type="button"
          class="chip"
          class:on={filter === id}
          aria-pressed={filter === id}
          {title}
          onclick={() => (filter = id)}
        >
          <span class="chip-name">{name}</span><span class="count">{counts[id] ?? 0}</span>
        </button>
      {/snippet}
      {@render chip('all', 'All')}
      {@render chip('downloaded', 'Downloaded', 'Clips on this device')}
      {@render chip('favorites', 'Favorites', 'Your favorite clips, downloaded or not')}
      <span class="rule" aria-hidden="true"></span>
      {#each live.collections as c (c.id)}
        {#if live.items.some((x) => x.collection === c.id)}{@render chip(c.id, c.name, c.description)}{/if}
      {/each}
    </nav>

    <div class="scroller" bind:this={scroller} id="library-grid">
      {#if !live.loaded}
        <p class="empty">Loading…</p>
      {:else if !shown.length}
        <div class="empty">
          {#if filter === 'downloaded' && !searching}
            <p>No clips on this device yet. Choose one and it downloads.</p>
          {:else if filter === 'favorites' && !searching}
            <p>No favorites yet. Tap the heart on a clip (or press F on it) to keep it here, downloaded or not.</p>
          {:else if searching}
            <p>Nothing matches “{query.trim()}”{filter !== 'all' ? ` in ${filter === 'downloaded' ? 'Downloaded' : filter === 'favorites' ? 'Favorites' : collectionName(filter)}` : ''}.</p>
            {#if filter !== 'all' && counts.all}
              <button type="button" class="link" onclick={() => (filter = 'all')}>Search all collections ({counts.all})</button>
            {/if}
          {:else}
            <p>No clips here.</p>
          {/if}
        </div>
      {:else}
        {#each sections as section (section.id)}
          <section class="section" aria-label={section.name}>
            {#if !searching && filter === 'all'}
              <div class="sec-head">
                <h3>{section.name}</h3>
                {#if section.description}<span class="desc">{section.description}</span>{/if}
              </div>
            {:else if searching}
              <p class="results" role="status">{shown.length} {shown.length === 1 ? 'clip' : 'clips'}</p>
            {/if}
            <!-- svelte-ignore a11y_no_static_element_interactions -->
            <div class="grid" onkeydown={gridKeys}>
              {#each section.items as item (item.id)}
                {@const selected = currentId === item.id}
                {@const waiting = live.pending?.id === item.id}
                {@const busy = isBusy(item)}
                {@const off = !item.video && !canDownload}
                {@const previewing = hoverId === item.id && !!item.preview && !reduced}
                <div class="cell" class:fav={favorites.has(item.id)}>
                <button
                  type="button"
                  class="tile"
                  class:selected
                  class:waiting
                  class:off
                  data-id={item.id}
                  tabindex={item.id === tabId ? 0 : -1}
                  aria-pressed={selected}
                  aria-disabled={off}
                  aria-label={`${item.name}, ${collectionName(item.collection)}, ${formatSeconds(item.seconds)} loop, ${stateText(item, selected, waiting)}${favorites.has(item.id) ? ', favorite' : ''}`}
                  aria-keyshortcuts="F"
                  use:seen={item.id}
                  onclick={() => choose(item)}
                  onpointerenter={() => rest(item.id)}
                  onpointerleave={() => leave(item.id)}
                  onfocus={() => ((focusId = item.id), rest(item.id))}
                  onblur={() => leave(item.id)}
                >
                  <span class="pic" aria-hidden="true">
                    {#if item.poster}
                      <img src={item.poster} alt="" decoding="async" draggable="false" />
                    {:else}
                      <span class="skeleton" class:failed={item.posterState === 'failed'}></span>
                    {/if}
                    {#if previewing}
                      <video
                        class:live={playingId === item.id}
                        src={item.preview}
                        muted
                        loop
                        autoplay
                        playsinline
                        disablepictureinpicture
                        disableremoteplayback
                        tabindex="-1"
                        onplaying={() => (playingId = item.id)}
                      ></video>
                    {/if}
                    {#if busy}
                      <span class="scrim"></span>
                      <svg class="ring" viewBox="0 0 36 36" width="40" height="40">
                        <circle cx="18" cy="18" r={R} class="track" />
                        <circle
                          cx="18"
                          cy="18"
                          r={R}
                          class="bar"
                          stroke-dasharray={C}
                          stroke-dashoffset={C * (1 - (item.state === 'verifying' ? 1 : progressOf(item)))}
                        />
                      </svg>
                    {/if}
                    {#if selected}
                      <span class="badge in-use"><Glyph name="check" size={12} />In use</span>
                    {:else if item.video}
                      <span class="badge ondevice" title="On this device"><Glyph name="check" size={12} /></span>
                    {/if}
                    <span class="hover-meta">{formatSeconds(item.seconds)}{item.video ? '' : ` · ${formatBytes(item.bytes)}`}</span>
                  </span>
                  <span class="cap">
                    <span class="name" dir="auto">{item.name}</span>
                    <span class="meta" class:warn={item.state === 'failed'}>
                      {searching || filter !== 'all' ? `${collectionName(item.collection)} · ` : ''}{stateText(item, selected, waiting)}
                    </span>
                  </span>
                </button>
                <span class="fav-slot"><Heart id={item.id} name={item.name} tabindex={-1} onError={(t) => (error = t)} /></span>
                </div>
              {/each}
            </div>
          </section>
        {/each}
      {/if}
    </div>
  </div>

  <footer class="foot">
    <span class="device">
      On this device: {onDevice.length}
      {onDevice.length === 1 ? 'clip' : 'clips'}, {formatBytes(deviceBytes)}
    </span>
    {#if error}
      <span class="error" role="alert">{error}</span>
    {:else if isPrivate}
      <span class="hint">Downloads are off in a private window</span>
    {:else if !live.available}
      <span class="hint">Downloads need the update server (Settings › Updates)</span>
    {:else}
      <span class="hint">Only the clips you use stay downloaded; the others are removed when you choose a new one.</span>
    {/if}
  </footer>
</dialog>

<style>
  /* A large centered sheet over the dimmed page (the background behind changes as a clip is chosen). Left: the
     collections as a quiet list (chips in a row on narrow windows); right: the poster grid, sections per mood. */
  .library {
    position: fixed;
    inset: 0;
    display: flex;
    flex-direction: column;
    width: min(1240px, calc(100vw - 48px));
    max-width: none;
    height: min(900px, calc(100vh - 48px));
    max-height: none;
    margin: auto;
    padding: 0;
    overflow: hidden;
    border: 0;
    border-radius: var(--radius-xl);
    background: var(--surface-raised);
    color: var(--text-primary);
    box-shadow: var(--rim), var(--shadow-3);
    transition:
      opacity var(--motion-standard) var(--ease-out),
      scale var(--motion-emphasis) var(--ease-spring);
    @starting-style {
      opacity: 0;
      scale: 0.97;
    }
  }
  .library::backdrop {
    /* Darker and softened: Customize stays open under it, out of the way. */
    background: light-dark(rgb(19 18 26 / 0.36), rgb(6 6 10 / 0.58));
    backdrop-filter: blur(6px);
    transition: opacity var(--motion-standard) var(--ease-out);
    @starting-style {
      opacity: 0;
    }
  }

  /* Header: title, search, close. */
  .top {
    display: grid;
    flex: none;
    grid-template-columns: minmax(0, 1fr) minmax(220px, 380px) auto;
    align-items: center;
    gap: var(--space-4);
    padding: var(--space-4) var(--space-4) var(--space-4) var(--space-6);
    border-bottom: var(--border-w) solid var(--border);
  }
  .titles {
    min-width: 0;
  }
  h2 {
    margin: 0;
    font-size: var(--text-xl);
    font-weight: var(--weight-semibold);
    letter-spacing: -0.01em;
  }
  .sub {
    margin: 2px 0 0;
    overflow: hidden;
    color: var(--text-secondary);
    font-size: var(--text-sm);
    white-space: nowrap;
    text-overflow: ellipsis;
  }
  .search {
    display: flex;
    align-items: center;
    gap: var(--space-2);
    height: 36px;
    padding: 0 6px 0 var(--space-3);
    border-radius: var(--radius-lg);
    background: light-dark(rgb(19 18 26 / 0.045), rgb(247 247 250 / 0.06));
    box-shadow: inset 0 0 0 var(--border-w) var(--border);
    color: var(--text-tertiary);
    transition: box-shadow var(--motion-micro) var(--ease-standard);
  }
  .search:focus-within {
    box-shadow:
      inset 0 0 0 1.5px var(--focus-ring),
      0 0 0 3px color-mix(in oklab, var(--focus-ring) 24%, transparent);
  }
  .search input {
    flex: 1;
    min-width: 0;
    height: 100%;
    padding: 0;
    border: 0;
    background: none;
    color: var(--text-primary);
    font: inherit;
    font-size: var(--text-base);
    outline: none;
  }
  .search input::placeholder {
    color: var(--text-tertiary);
  }
  kbd {
    display: grid;
    place-items: center;
    min-width: 22px;
    height: 22px;
    margin-inline-end: 2px;
    border-radius: var(--radius-sm);
    box-shadow: inset 0 0 0 var(--border-w) var(--border-strong);
    color: var(--text-tertiary);
    font: inherit;
    font-size: var(--text-xs);
  }
  .clear,
  .icon {
    display: grid;
    flex: none;
    place-items: center;
    padding: 0;
    border: 0;
    border-radius: var(--radius-md);
    background: none;
    color: var(--text-secondary);
    cursor: pointer;
    transition: background-color var(--motion-micro) var(--ease-standard);
  }
  .clear {
    width: 24px;
    height: 24px;
  }
  .icon {
    width: 32px;
    height: 32px;
  }
  .clear:hover,
  .icon:hover {
    background: var(--surface-hover);
    color: var(--text-primary);
    transition-duration: var(--motion-instant);
  }
  .clear:focus-visible,
  .icon:focus-visible,
  .chip:focus-visible,
  .link:focus-visible {
    outline: var(--focus-w) solid var(--focus-ring);
    outline-offset: 1px;
  }

  /* Body: collections and the grid. */
  .main {
    display: grid;
    flex: 1;
    grid-template-columns: 216px minmax(0, 1fr);
    min-height: 0;
  }
  .filters {
    display: flex;
    flex-direction: column;
    gap: 2px;
    padding: var(--space-4) var(--space-3);
    overflow-y: auto;
    border-inline-end: var(--border-w) solid var(--border);
    scrollbar-width: none;
  }
  .chip {
    display: flex;
    flex: none;
    align-items: center;
    justify-content: space-between;
    gap: var(--space-3);
    min-height: 34px;
    padding: 0 var(--space-3);
    border: 0;
    border-radius: var(--radius-md);
    background: none;
    color: var(--text-secondary);
    font: inherit;
    font-size: var(--text-md);
    text-align: start;
    cursor: pointer;
    transition:
      background-color var(--motion-micro) var(--ease-standard),
      color var(--motion-micro) var(--ease-standard);
  }
  .chip:hover {
    background: var(--surface-hover);
    color: var(--text-primary);
    transition-duration: var(--motion-instant);
  }
  .chip.on {
    background: var(--accent-soft);
    color: var(--text-primary);
    font-weight: var(--weight-medium);
  }
  .chip-name {
    overflow: hidden;
    white-space: nowrap;
    text-overflow: ellipsis;
  }
  .count {
    flex: none;
    color: var(--text-tertiary);
    font-size: var(--text-sm);
    font-variant-numeric: tabular-nums;
  }
  .chip.on .count {
    color: var(--accent);
  }
  .rule {
    flex: none;
    height: var(--border-w);
    margin: var(--space-2) var(--space-3);
    background: var(--border);
  }

  .scroller {
    min-height: 0;
    padding: var(--space-2) var(--space-6) var(--space-6);
    overflow-y: auto;
    overscroll-behavior: contain;
    scroll-padding-block: var(--space-4);
    scrollbar-color: var(--border-strong) transparent;
    scrollbar-width: thin;
  }
  .section + .section {
    margin-top: var(--space-2);
  }
  .sec-head {
    display: flex;
    flex-wrap: wrap;
    align-items: baseline;
    gap: 2px var(--space-3);
    padding: var(--space-4) 0 var(--space-3);
  }
  h3 {
    margin: 0;
    font-size: var(--text-base);
    font-weight: var(--weight-semibold);
  }
  .desc,
  .results {
    color: var(--text-tertiary);
    font-size: var(--text-sm);
  }
  .results {
    margin: 0;
    padding: var(--space-4) 0 var(--space-3);
  }
  .grid {
    display: grid;
    grid-template-columns: repeat(auto-fill, minmax(212px, 1fr));
    gap: var(--space-5) var(--space-4);
  }

  /* A card and its heart (a sibling: buttons do not nest). Off screen: no layout, no paint (70+ cards scroll at
     60 fps). */
  .cell {
    position: relative;
    min-width: 0;
    content-visibility: auto;
    contain-intrinsic-size: auto 190px;
  }
  .fav-slot {
    position: absolute;
    top: var(--space-2);
    inset-inline-start: var(--space-2);
    opacity: 0;
    translate: 0 -2px;
    transition:
      opacity var(--motion-micro) var(--ease-standard),
      translate var(--motion-standard) var(--ease-spring);
  }
  .cell:hover .fav-slot,
  .cell:focus-within .fav-slot,
  .cell.fav .fav-slot {
    opacity: 1;
  }
  .cell:not(:hover) .fav-slot {
    translate: 0;
  }
  /* A card: the 16:9 poster (preview loop over it on hover), then name and one line of state. */
  .tile {
    display: grid;
    gap: var(--space-2);
    min-width: 0;
    padding: 0;
    border: 0;
    background: none;
    color: inherit;
    font: inherit;
    text-align: start;
    cursor: pointer;
  }
  .tile.off {
    cursor: default;
  }
  .pic {
    position: relative;
    display: grid;
    place-items: center;
    aspect-ratio: 16 / 9;
    overflow: hidden;
    border-radius: var(--radius-lg);
    background: light-dark(#e6e5ee, #15141c);
    outline: 2px solid transparent;
    outline-offset: 2px;
    transition:
      outline-color var(--motion-micro) var(--ease-standard),
      translate var(--motion-standard) var(--ease-spring),
      box-shadow var(--motion-standard) var(--ease-standard);
  }
  .pic::after {
    content: '';
    position: absolute;
    inset: 0;
    border-radius: inherit;
    box-shadow: inset 0 0 0 var(--border-w) light-dark(rgb(19 18 26 / 0.1), rgb(255 255 255 / 0.07));
    pointer-events: none;
  }
  .tile:hover:not(.off) .pic {
    translate: 0 -2px;
    box-shadow: 0 8px 22px -10px rgb(0 0 0 / 0.45);
  }
  .tile:active:not(.off) .pic {
    translate: 0;
    scale: 0.985;
  }
  .tile.selected .pic {
    outline-color: var(--accent);
  }
  .tile.waiting .pic {
    outline: 2px dashed var(--accent);
  }
  .tile:focus-visible {
    outline: none;
  }
  .tile:focus-visible .pic {
    outline-color: var(--focus-ring);
    box-shadow: 0 0 0 6px color-mix(in oklab, var(--focus-ring) 22%, transparent);
  }
  .tile.off .pic {
    opacity: 0.6;
  }
  img,
  video,
  .skeleton,
  .scrim {
    position: absolute;
    inset: 0;
    width: 100%;
    height: 100%;
  }
  img,
  video {
    object-fit: cover;
  }
  video {
    opacity: 0;
    transition: opacity var(--motion-emphasis) var(--ease-standard);
  }
  video.live {
    opacity: 1;
  }
  .skeleton {
    background: linear-gradient(
      100deg,
      transparent 30%,
      light-dark(rgb(255 255 255 / 0.5), rgb(255 255 255 / 0.05)) 50%,
      transparent 70%
    );
    background-size: 300% 100%;
    animation: shimmer 1.6s linear infinite;
  }
  .skeleton.failed {
    animation: none;
    background: none;
  }
  @keyframes shimmer {
    from {
      background-position: 100% 0;
    }
    to {
      background-position: 0 0;
    }
  }
  .scrim {
    background: rgb(0 0 0 / 0.38);
  }
  svg.ring {
    position: relative;
    rotate: -90deg;
    fill: none;
    stroke-linecap: round;
  }
  .ring circle {
    stroke-width: 3;
  }
  .ring .track {
    stroke: rgb(255 255 255 / 0.3);
  }
  .ring .bar {
    stroke: #fff;
    transition: stroke-dashoffset var(--motion-standard) var(--ease-standard);
  }
  .badge {
    position: absolute;
    top: var(--space-2);
    inset-inline-end: var(--space-2);
    display: inline-flex;
    align-items: center;
    gap: 4px;
    height: 22px;
    padding: 0 var(--space-2);
    border-radius: var(--radius-full);
    font-size: var(--text-xs);
    font-weight: var(--weight-medium);
    box-shadow: 0 1px 3px rgb(0 0 0 / 0.3);
  }
  .in-use {
    background: var(--accent);
    color: var(--accent-text);
  }
  .ondevice {
    width: 22px;
    padding: 0;
    justify-content: center;
    background: rgb(0 0 0 / 0.5);
    color: #fff;
  }
  /* Length and size, on hover and keyboard focus only (the poster stays clean at rest). */
  .hover-meta {
    position: absolute;
    bottom: var(--space-2);
    inset-inline-start: var(--space-2);
    padding: 3px var(--space-2);
    border-radius: var(--radius-full);
    background: rgb(0 0 0 / 0.55);
    color: rgb(255 255 255 / 0.92);
    font-size: var(--text-xs);
    font-variant-numeric: tabular-nums;
    opacity: 0;
    translate: 0 4px;
    transition:
      opacity var(--motion-micro) var(--ease-standard),
      translate var(--motion-standard) var(--ease-out);
  }
  .tile:hover .hover-meta,
  .tile:focus-visible .hover-meta {
    opacity: 1;
    translate: 0;
  }
  .cap {
    display: grid;
    gap: 1px;
    min-width: 0;
    padding: 0 2px;
  }
  .name,
  .meta {
    overflow: hidden;
    white-space: nowrap;
    text-overflow: ellipsis;
  }
  .name {
    font-size: var(--text-md);
    font-weight: var(--weight-medium);
  }
  .meta {
    color: var(--text-tertiary);
    font-size: var(--text-sm);
    font-variant-numeric: tabular-nums;
  }
  .tile.selected .meta {
    color: var(--accent);
  }
  .meta.warn {
    color: var(--warning);
  }

  .empty {
    display: grid;
    justify-items: center;
    gap: var(--space-2);
    margin: 0;
    padding: 96px var(--space-6);
    color: var(--text-secondary);
    font-size: var(--text-base);
    text-align: center;
  }
  .empty p {
    margin: 0;
  }
  .link {
    padding: 2px 4px;
    border: 0;
    border-radius: var(--radius-sm);
    background: none;
    color: var(--accent);
    font: inherit;
    cursor: pointer;
  }

  .foot {
    display: flex;
    flex: none;
    flex-wrap: wrap;
    align-items: center;
    justify-content: space-between;
    gap: var(--space-1) var(--space-4);
    min-height: 44px;
    padding: var(--space-2) var(--space-6);
    border-top: var(--border-w) solid var(--border);
    color: var(--text-secondary);
    font-size: var(--text-sm);
  }
  .foot .device {
    color: var(--text-primary);
    font-variant-numeric: tabular-nums;
  }
  .hint {
    color: var(--text-tertiary);
  }
  .error {
    color: var(--warning);
  }

  /* Narrow windows: the collections become one scrolling row of chips above the grid. */
  @media (max-width: 820px) {
    .main {
      grid-template-columns: minmax(0, 1fr);
      grid-template-rows: auto minmax(0, 1fr);
    }
    .top {
      grid-template-columns: minmax(0, 1fr) auto;
    }
    .search {
      grid-row: 2;
      grid-column: 1 / -1;
    }
    .filters {
      flex-direction: row;
      gap: var(--space-1);
      padding: var(--space-3) var(--space-4);
      overflow-x: auto;
      overflow-y: hidden;
      border-inline-end: 0;
      border-bottom: var(--border-w) solid var(--border);
    }
    .chip {
      min-height: 30px;
      border-radius: var(--radius-full);
      box-shadow: inset 0 0 0 var(--border-w) var(--border);
    }
    .chip.on {
      box-shadow: none;
    }
    .rule {
      width: var(--border-w);
      height: auto;
      margin: var(--space-1) var(--space-1);
    }
    .scroller {
      padding-inline: var(--space-4);
    }
  }

  @media (prefers-reduced-motion: reduce) {
    .library,
    .library::backdrop,
    .pic,
    .hover-meta,
    .ring .bar,
    video {
      transition: none;
    }
    .skeleton {
      animation: none;
    }
  }
</style>
