<script lang="ts">
  // veyra://settings/ (section 22.8): settings that apply immediately (UI-020), one section at a time with a left
  // navigation, deep links to every section and row (veyra://settings/#shields, #webrtc, UI-022) and a search over
  // all sections. The sections, their icons, search words and lazily loaded components are listed in ./sections.ts
  // (adding a section = one entry there); their shared look is ./settings.css. Data and contracts: ./api.ts.
  import { onMount, tick, untrack, type Component } from 'svelte';
  import { api, isMock } from './api';
  import { themeFromChange, applyTheme } from '../../lib/theme';
  import StatePanel from '../../components/feedback/StatePanel.svelte';
  import { NAV_BREAKS, SECTIONS, matchIds, resolveHash, searchWords, type SectionProps, type SettingsSection } from './sections';
  import { prefs } from './prefs.svelte';
  import { say } from './say';
  import type { PrefValue } from './api';

  // ------------------------------------------------------------------ search

  let query = $state('');
  const words = $derived(searchWords(query));
  const searching = $derived(words.length > 0);
  const matched = $derived(matchIds(words));
  const results = $derived(SECTIONS.filter((s) => matched.has(s.id)));
  /** Passed to every section: rows of entries that do not match the search are hidden. */
  const show = (id: string) => !searching || matched.has(id);

  // ------------------------------------------------------------------ location

  let hash = $state(location.hash);
  const target = $derived(resolveHash(hash));
  const active = $derived(target.section);

  /** hashchange and popstate (Back / Forward): the same-document part of the route (main.ts owns the path). */
  function syncHash(): void {
    if (location.hash !== hash) hash = location.hash;
    else if (target.anchor) void reveal(target.anchor);
  }

  // ------------------------------------------------------------------ lazily loaded section components

  let components = $state.raw<Record<string, Component<SectionProps>>>({});
  let failures = $state.raw<Record<string, true>>({});
  const loading = new Set<string>();

  function ensure(s: SettingsSection): void {
    if (components[s.id] || loading.has(s.id)) return;
    loading.add(s.id);
    s.load().then(
      (m) => (components = { ...components, [s.id]: m.default as Component<SectionProps> }),
      () => (failures = { ...failures, [s.id]: true }),
    ).finally(() => loading.delete(s.id));
  }
  function retry(s: SettingsSection): void {
    const { [s.id]: _, ...rest } = failures;
    failures = rest;
    ensure(s);
  }

  $effect(() => {
    if (searching) results.forEach(ensure);
    else ensure(active);
  });

  // ------------------------------------------------------------------ scrolling

  let main: HTMLElement | undefined = $state();
  let nav: HTMLElement | undefined = $state();
  let revealRun = 0;
  const sleep = (ms: number) => new Promise((r) => setTimeout(r, ms));

  /** Scrolls a row of the open section into view once it exists and its section stopped growing above it. */
  async function reveal(id: string): Promise<void> {
    const run = ++revealRun;
    let el: HTMLElement | null = null;
    for (let waited = 0; waited < 6000 && run === revealRun; waited += 50) {
      el = document.getElementById(id);
      if (el && main?.contains(el)) break;
      el = null;
      await sleep(50);
    }
    if (!el) return;
    let top = Number.NaN;
    for (let i = 0; i < 12 && run === revealRun; i++) {
      const now = el.getBoundingClientRect().top + scrollY;
      if (Math.abs(now - top) < 1) break;
      top = now;
      el.scrollIntoView({ block: 'start' });
      await sleep(60);
    }
    if (run !== revealRun) return;
    el.classList.remove('flash');
    void el.offsetWidth; // Restart the highlight.
    el.classList.add('flash');
  }

  // A new section starts at the top; a row link scrolls to the row.
  $effect(() => {
    const { section, anchor } = target;
    untrack(() => {
      document.title = `${section.title} - Settings`;
      revealRun++;
      if (anchor) void reveal(anchor);
      else if (!searching) scrollTo({ top: 0 });
      // Keep the active entry visible in the navigation (the horizontal bar at narrow widths).
      void tick().then(() => nav?.querySelector('[aria-current="page"]')?.scrollIntoView({ block: 'nearest', inline: 'nearest' }));
    });
  });

  // ------------------------------------------------------------------ search highlight

  // Matched words in the visible text, with the CSS Custom Highlight API (no DOM changes in the sections).
  $effect(() => {
    const list = words.filter((w) => w.length > 1);
    const registry = typeof CSS !== 'undefined' ? CSS.highlights : undefined;
    if (!registry || !main) return;
    if (list.length === 0) {
      registry.delete('st-match');
      return;
    }
    const root = main;
    let frame = 0;
    const paint = () => {
      frame = 0;
      const ranges: Range[] = [];
      const walker = document.createTreeWalker(root, NodeFilter.SHOW_TEXT, {
        acceptNode: (n) =>
          n.parentElement?.closest('option, textarea, script, style, .results-head') ? NodeFilter.FILTER_REJECT : NodeFilter.FILTER_ACCEPT,
      });
      for (let n = walker.nextNode(); n; n = walker.nextNode()) {
        const text = (n.nodeValue ?? '').toLowerCase();
        for (const w of list) {
          for (let i = text.indexOf(w); i >= 0; i = text.indexOf(w, i + w.length)) {
            const r = new Range();
            r.setStart(n, i);
            r.setEnd(n, i + w.length);
            ranges.push(r);
          }
        }
      }
      registry.set('st-match', new Highlight(...ranges));
    };
    paint();
    // Sections load and fill in after the search started.
    const observer = new MutationObserver(() => (frame ||= requestAnimationFrame(paint)));
    observer.observe(root, { childList: true, subtree: true, characterData: true });
    return () => {
      observer.disconnect();
      cancelAnimationFrame(frame);
      registry.delete('st-match');
    };
  });

  // ------------------------------------------------------------------ keyboard

  const searchField = () => document.getElementById('settings-search') as HTMLInputElement | null;

  function onPageKeydown(e: KeyboardEvent): void {
    const t = e.target as HTMLElement | null;
    const inField = !!t?.closest('input, select, textarea, [contenteditable], [role=combobox]');
    if (((e.ctrlKey || e.metaKey) && e.key.toLowerCase() === 'f') || (e.key === '/' && !inField)) {
      e.preventDefault();
      searchField()?.focus();
      searchField()?.select();
    }
  }

  function onSearchKeydown(e: KeyboardEvent): void {
    if (e.key === 'Escape' && query) {
      e.preventDefault();
      query = '';
    } else if ((e.key === 'Enter' || e.key === 'ArrowDown') && searching && results.length) {
      // Into the results: their first control.
      e.preventDefault();
      main?.querySelector<HTMLElement>('.result :is(input, select, button, a[href], textarea):not(:disabled)')?.focus();
    }
  }

  /** Arrow keys move between the navigation entries (one tab stop, roving tabindex). */
  function onNavKeydown(e: KeyboardEvent): void {
    const links = [...(nav?.querySelectorAll<HTMLAnchorElement>('a.item') ?? [])];
    const i = links.indexOf(document.activeElement as HTMLAnchorElement);
    if (i < 0) return;
    const next =
      e.key === 'ArrowDown' || e.key === 'ArrowRight'
        ? (i + 1) % links.length
        : e.key === 'ArrowUp' || e.key === 'ArrowLeft'
          ? (i - 1 + links.length) % links.length
          : e.key === 'Home'
            ? 0
            : e.key === 'End'
              ? links.length - 1
              : -1;
    if (next < 0) return;
    e.preventDefault();
    links[next]!.focus();
  }

  function onNavClick(e: MouseEvent, s: SettingsSection): void {
    query = '';
    // Same section again (e.g. after a search): back to its top.
    if (location.hash === `#${s.id}` || (!location.hash && s === SECTIONS[0])) {
      e.preventDefault();
      scrollTo({ top: 0 });
      if (location.hash !== `#${s.id}`) history.pushState(null, '', `#${s.id}`);
      syncHash();
    }
  }

  // ------------------------------------------------------------------ mount

  onMount(() => {
    // The page's single event subscription (shared with the site settings route, main.ts).
    api.onEvent((e) => {
      if (e.event !== 'settings.changed') return;
      const t = themeFromChange(e.data);
      if (t) applyTheme(t);
      if (typeof e.data.key === 'string' && e.data.value !== undefined && e.data.value !== null) {
        prefs.apply(e.data.key, e.data.value as PrefValue);
      }
    });
    void prefs.load();
  });
</script>

<svelte:window onkeydown={onPageKeydown} onhashchange={syncHash} onpopstate={syncHash} />

{#snippet icon(path: string, size = 18)}
  <svg class="icon" width={size} height={size} viewBox="0 0 24 24" aria-hidden="true" focusable="false"><path d={path} /></svg>
{/snippet}

{#snippet body(s: SettingsSection)}
  {@const C = components[s.id]}
  {#if C}
    <C {say} {show} />
  {:else if failures[s.id]}
    <div class="card"><div class="row"><StatePanel compact kind="error" title="This section could not be loaded." action={{ label: 'Try again', run: () => retry(s) }} /></div></div>
  {:else}
    <div class="card"><div class="row"><StatePanel compact kind="loading" /></div></div>
  {/if}
{/snippet}

<div class="shell">
  <aside class="side">
    <div class="side-top">
      <h1>Settings</h1>
      <div class="search field" role="search">
        {@render icon('M11 4.5a6.5 6.5 0 1 0 0 13a6.5 6.5 0 0 0 0-13zM15.8 15.8L20 20', 16)}
        <input
          id="settings-search"
          value={query}
          oninput={(e) => (query = e.currentTarget.value)}
          onkeydown={onSearchKeydown}
          onfocus={() => SECTIONS.forEach(ensure)}
          type="search"
          placeholder="Search settings"
          aria-label="Search settings"
          aria-controls="settings-main"
          autocomplete="off"
          spellcheck="false"
        />
        {#if query}
          <button class="clear" type="button" aria-label="Clear search" title="Clear search (Esc)" onclick={() => ((query = ''), searchField()?.focus())}>
            {@render icon('M7 7l10 10M17 7L7 17', 14)}
          </button>
        {:else}
          <kbd aria-hidden="true">/</kbd>
        {/if}
      </div>
    </div>
    <nav aria-label="Settings sections" bind:this={nav}>
      <!-- svelte-ignore a11y_no_noninteractive_element_interactions -->
      <ul onkeydown={onNavKeydown}>
        {#each SECTIONS as s (s.id)}
          {@const current = !searching && active.id === s.id}
          {@const dim = searching && !matched.has(s.id)}
          <li class:gap={NAV_BREAKS.has(s.id)}>
            <a
              class="item"
              class:current
              class:dim
              href="#{s.id}"
              aria-current={current ? 'page' : undefined}
              tabindex={(searching ? results[0]?.id === s.id : current) ? 0 : -1}
              onclick={(e) => onNavClick(e, s)}
              onpointerenter={() => ensure(s)}
              onfocus={() => ensure(s)}
            >
              {@render icon(s.icon, 16)}
              <span>{s.title}</span>
            </a>
          </li>
        {/each}
      </ul>
    </nav>
  </aside>

  <main id="settings-main" bind:this={main}>
    <div class="content">
      {#if isMock}<p class="note">Development mock: changes are not saved.</p>{/if}
      {#if prefs.error}
        <div class="card banner">
          <div class="row"><StatePanel compact kind="error" title="Settings could not be loaded: {prefs.error}" action={{ label: 'Try again', run: () => prefs.load() }} /></div>
        </div>
      {/if}

      {#if searching}
        <header class="head results-head">
          <div>
            <h2 class="display">Search results</h2>
            <p class="desc" role="status">
              {results.length === 0 ? '' : `${results.length} ${results.length === 1 ? 'section matches' : 'sections match'} “${query.trim()}”`}
            </p>
          </div>
        </header>
        {#if results.length === 0}
          <div class="card">
            <StatePanel glyph="M11 5a6 6 0 1 0 0 12a6 6 0 1 0 0-12zM15.5 15.5L20 20" title="No settings match “{query.trim()}”" text="Try another word, such as theme, cookies or downloads." />
          </div>
        {/if}
        {#each results as s (s.id)}
          <section class="result" id="result-{s.id}" aria-labelledby="result-{s.id}-title">
            <div class="result-head">
              <span class="tile small">{@render icon(s.icon, 16)}</span>
              <h2 id="result-{s.id}-title">{s.title}</h2>
              <a class="link-button" href="#{s.id}" onclick={(e) => onNavClick(e, s)}>Open section</a>
            </div>
            {@render body(s)}
          </section>
        {/each}
      {:else}
        {#key active.id}
          <section class="page" id={active.id} aria-labelledby="{active.id}-title">
            <header class="head">
              <span class="tile">{@render icon(active.icon, 22)}</span>
              <div>
                <h2 class="display" id="{active.id}-title">{active.title}</h2>
                <p class="desc">{active.description}</p>
              </div>
            </header>
            {@render body(active)}
          </section>
        {/key}
      {/if}
    </div>
  </main>
</div>

<style>
  /* The navigation and the content read as one composition, centered in wide windows. */
  .shell {
    --nav-w: 260px;
    display: grid;
    grid-template-columns: var(--nav-w) minmax(0, 1fr);
    max-width: 1160px;
    min-height: 100vh;
    margin: 0 auto;
  }

  /* ---------------------------------------------------------------- navigation: rows like the sidebar's tab rows */
  .side {
    position: sticky;
    top: 0;
    display: flex;
    flex-direction: column;
    height: 100vh;
    overflow-y: auto;
    scrollbar-width: thin;
  }
  .side-top {
    display: flex;
    flex-direction: column;
    gap: var(--space-4);
    padding: 28px var(--space-4) var(--space-3);
  }
  h1 {
    margin: 0;
    padding: 0 10px;
    font-size: var(--text-3xl);
    line-height: 1.2;
  }
  /* The kit's .field: a quiet well at rest, a sheet with the focus halo while typing. */
  .search {
    display: flex;
    align-items: center;
    gap: var(--space-2);
    padding: 0 6px 0 10px;
    background-color: var(--surface-hover);
    color: var(--text-secondary);
    transition:
      box-shadow var(--motion-micro) var(--ease-standard),
      background-color var(--motion-micro) var(--ease-standard);
  }
  .search:focus-within {
    background-color: var(--surface);
  }
  .search input {
    flex: 1;
    min-width: 0;
    height: 100%;
    padding: 0;
    border: 0;
    outline: none;
    background: transparent;
    color: var(--text-primary);
  }
  .search input::placeholder {
    color: var(--text-secondary);
  }
  .search input::-webkit-search-cancel-button {
    appearance: none;
  }
  .clear {
    display: grid;
    place-items: center;
    width: 24px;
    height: 24px;
    border: 0;
    border-radius: var(--radius-sm);
    background: none;
    color: var(--text-secondary);
    cursor: pointer;
    transition:
      background-color var(--motion-micro) var(--ease-standard),
      color var(--motion-micro) var(--ease-standard);
  }
  .clear:hover {
    background: var(--surface-hover);
    color: var(--text-primary);
    transition-duration: var(--motion-instant);
  }

  nav {
    padding: var(--space-1) var(--space-4) var(--space-6);
  }
  nav ul {
    display: flex;
    flex-direction: column;
    gap: 2px;
    margin: 0;
    padding: 0;
    list-style: none;
  }
  /* Related sections sit together; air, not lines, between the clusters. */
  nav li.gap {
    margin-top: var(--space-3);
  }
  .item {
    position: relative;
    display: flex;
    align-items: center;
    gap: 10px;
    height: var(--row-h);
    padding: 0 10px;
    border-radius: var(--radius-md);
    color: var(--text-primary);
    text-decoration: none;
    white-space: nowrap;
    /* Hover answers at once and lets go slowly; a press squeezes the row a little. */
    transition:
      background-color var(--motion-micro) var(--ease-standard),
      opacity var(--motion-standard) var(--ease-standard),
      scale var(--motion-standard) var(--ease-spring);
  }
  .item .icon {
    color: var(--text-secondary);
    transition: color var(--motion-micro) var(--ease-standard);
  }
  .item:hover {
    background: var(--surface-hover);
    transition-duration: var(--motion-instant), var(--motion-standard), var(--motion-standard);
  }
  .item:hover .icon,
  .item.current .icon {
    color: var(--text-primary);
    transition-duration: var(--motion-instant);
  }
  .item:active {
    background: var(--surface-pressed);
    scale: 0.985;
  }
  /* The open section is a sheet lifted off the window, with the accent marker springing in. */
  .item.current {
    background: var(--tab-active);
    box-shadow: var(--rim), var(--shadow-1);
    font-weight: var(--weight-medium);
  }
  .item.current:hover {
    background: var(--tab-active-hover);
  }
  .item::before {
    content: '';
    position: absolute;
    inset: 9px auto 9px 0;
    width: 3px;
    border-radius: var(--radius-full);
    background: var(--accent);
    opacity: 0;
    scale: 1 0.2;
    transition:
      opacity var(--motion-micro) var(--ease-standard),
      scale var(--motion-emphasis) var(--ease-spring);
  }
  .item.current::before {
    opacity: 1;
    scale: 1;
  }
  .item.dim {
    opacity: 0.45;
  }
  .item span {
    overflow: hidden;
    text-overflow: ellipsis;
  }

  /* ---------------------------------------------------------------- content */
  main {
    min-width: 0;
    outline: none;
  }
  .content {
    max-width: 880px;
    margin: 0 auto;
    padding: 28px 40px 30vh;
  }
  .head {
    display: flex;
    align-items: center;
    gap: var(--space-4);
    margin: 0 0 28px;
  }
  .head h2 {
    margin: 0;
    font-size: var(--text-4xl);
    line-height: 1.2;
    outline: none;
  }
  .desc {
    margin: var(--space-1) 0 0;
    color: var(--text-secondary);
  }
  .desc:empty {
    display: none;
  }
  /* The section's icon on a small raised sheet (concentric with the cards below). */
  .tile {
    display: grid;
    flex: none;
    place-items: center;
    width: 44px;
    height: 44px;
    border-radius: var(--radius-lg);
    background: var(--tab-active);
    box-shadow: var(--rim), var(--shadow-1);
    color: var(--accent);
  }
  .tile.small {
    width: 28px;
    height: 28px;
    border-radius: var(--radius-md);
  }
  .page {
    animation: enter var(--motion-emphasis) var(--ease-out) both;
  }
  @keyframes enter {
    from {
      opacity: 0;
      translate: 0 6px;
    }
  }
  /* A group heading right under the section heading sits closer to it. */
  .head + :global(h3),
  .result-head + :global(h3) {
    margin-top: 0;
  }
  .result + .result {
    margin-top: 40px;
  }
  .result-head {
    display: flex;
    align-items: center;
    gap: var(--space-3);
    margin-bottom: var(--space-3);
  }
  .result-head h2 {
    flex: 1;
    margin: 0;
    font-size: var(--text-2xl);
    font-weight: var(--weight-semibold);
    letter-spacing: -0.01em;
  }
  .banner {
    margin-bottom: var(--space-4);
  }
  .note {
    margin: 0 0 var(--space-3);
    color: var(--text-secondary);
    font-size: var(--text-sm);
  }

  /* ---------------------------------------------------------------- narrow: a compact bar on top */
  @media (max-width: 760px) {
    .shell {
      display: block;
    }
    .side {
      z-index: 3;
      height: auto;
      overflow: visible;
      box-shadow: inset 0 calc(-1 * var(--border-w)) 0 var(--border);
      background: color-mix(in oklab, var(--bg) 86%, transparent);
      backdrop-filter: blur(16px) saturate(1.4);
    }
    .side-top {
      flex-direction: row;
      align-items: center;
      gap: var(--space-3);
      padding: var(--space-3) var(--space-4) var(--space-2);
    }
    h1 {
      padding: 0;
      font-size: var(--text-2xl);
    }
    .search {
      flex: 1;
    }
    nav {
      padding: 0 0 var(--space-2);
    }
    nav ul {
      flex-direction: row;
      gap: var(--space-1);
      padding: 2px var(--space-4) 6px;
      overflow-x: auto;
      scrollbar-width: none;
    }
    nav li.gap {
      margin: 0;
    }
    .item {
      padding: 0 var(--space-3);
      border-radius: var(--radius-full);
      font-size: var(--text-md);
    }
    .item::before {
      display: none;
    }
    .content {
      padding: var(--space-4) var(--space-4) 30vh;
    }
    .head {
      margin: var(--space-2) 0 var(--space-5);
    }
    .head h2 {
      font-size: var(--text-3xl);
    }
    .tile {
      width: 40px;
      height: 40px;
    }
    :global(.st) {
      --st-sticky: 112px;
    }
  }
</style>
