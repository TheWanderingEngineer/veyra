<script lang="ts">
  // veyra://history/ (HIS-002): visits grouped by day, instant search, delete an entry / a day / a time range / a
  // site, "never record" sites (HIS-007). Data and contracts: ./api.ts and docs/bridge/history.md.
  import { onMount, tick } from 'svelte';
  import { api, isMock, type Cursor, type Visit } from './api';
  import { dayKey, dayLabel, timeLabel, RANGES } from './time';
  import { hostOf, hueBucket, monogram } from '../../lib/url';
  import { toast } from '../../lib/toast';
  import StatePanel from '../../components/feedback/StatePanel.svelte';
  import Radio from '../../lib/controls/Radio.svelte';
  import { GLYPH } from '../../components/feedback/glyphs';

  let query = $state('');
  let items: Visit[] = $state.raw([]);
  let next: Cursor | null = $state(null);
  let loading = $state(true);
  let loadingMore = $state(false);
  let error = $state('');
  let excluded: string[] = $state.raw([]);

  let menu: { visit: Visit; x: number; y: number; opener: HTMLElement } | null = $state(null);
  let pending: { title: string; message: string | null; run: () => Promise<unknown> } | null = $state(null);
  let rangeChoice = $state(RANGES[0]!.id);

  let searchInput: HTMLInputElement;
  let listEl: HTMLElement | undefined = $state();
  let sentinel: HTMLElement | undefined = $state();
  let dialog: HTMLDialogElement;
  let menuEl: HTMLElement | undefined = $state();

  const groups = $derived.by(() => {
    const out: { key: string; label: string; start: number; end: number; items: Visit[] }[] = [];
    for (const v of items) {
      const key = dayKey(v.time);
      let g = out[out.length - 1];
      if (!g || g.key !== key) {
        const d = new Date(v.time);
        const start = new Date(d.getFullYear(), d.getMonth(), d.getDate()).getTime();
        const end = new Date(d.getFullYear(), d.getMonth(), d.getDate() + 1).getTime() - 1;
        g = { key, label: dayLabel(v.time), start, end, items: [] };
        out.push(g);
      }
      g.items.push(v);
    }
    return out;
  });

  // ------------------------------------------------------------------ loading

  let generation = 0;

  async function load(keepCount = false): Promise<void> {
    const gen = ++generation;
    const limit = keepCount ? Math.min(200, Math.max(100, items.length)) : 100;
    try {
      const page = await api.search(query.trim(), null, limit);
      if (gen !== generation) return;
      items = page.items;
      next = page.next;
      error = '';
    } catch (e) {
      if (gen === generation) error = e instanceof Error ? e.message : String(e);
    } finally {
      if (gen === generation) loading = false;
    }
  }

  async function loadMore(): Promise<void> {
    if (!next || loadingMore) return;
    loadingMore = true;
    const gen = generation;
    try {
      const page = await api.search(query.trim(), next);
      if (gen !== generation) return;
      const seen = new Set(items.map((v) => v.id));
      items = [...items, ...page.items.filter((v) => !seen.has(v.id))];
      next = page.next;
    } catch (e) {
      error = e instanceof Error ? e.message : String(e);
    } finally {
      loadingMore = false;
    }
  }

  async function loadSettings(): Promise<void> {
    try {
      excluded = (await api.settings()).excludedHosts;
    } catch {
      /* The section stays empty. */
    }
  }

  let searchTimer: ReturnType<typeof setTimeout> | undefined;
  function onSearchInput(value: string): void {
    query = value;
    clearTimeout(searchTimer);
    searchTimer = setTimeout(() => void load(), 120);
  }

  let changedTimer: ReturnType<typeof setTimeout> | undefined;
  onMount(() => {
    void load();
    void loadSettings();
    api.onChanged(() => {
      // Another tab navigated or something was deleted: refresh what is shown.
      clearTimeout(changedTimer);
      changedTimer = setTimeout(() => {
        void load(true);
        void loadSettings();
      }, 150);
    });
    searchInput.focus();
  });

  $effect(() => {
    if (!sentinel) return;
    const io = new IntersectionObserver((entries) => {
      if (entries.some((e) => e.isIntersecting)) void loadMore();
    }, { rootMargin: '400px' });
    io.observe(sentinel);
    return () => io.disconnect();
  });

  // ------------------------------------------------------------------ actions

  // Results and failures are toasts (UI-031). Deleted history cannot come back, so there is no Undo.
  async function act(run: () => Promise<unknown>, done: string): Promise<void> {
    try {
      await run();
      toast(done);
      await load(true);
      await loadSettings();
    } catch (e) {
      toast(`Failed: ${e instanceof Error ? e.message : String(e)}`, { kind: 'error' });
    }
  }

  async function removeVisit(v: Visit): Promise<void> {
    // Keep keyboard focus in the list: move it to the next row (or the previous one).
    const links = rowLinks();
    const index = links.findIndex((a) => a.dataset.id === String(v.id));
    const neighbor = links[index + 1] ?? links[index - 1];
    const neighborId = neighbor?.dataset.id;
    items = items.filter((x) => x.id !== v.id);
    await act(() => api.deleteVisits([v.id]), 'Removed from history');
    await tick();
    if (neighborId) rowLinks().find((a) => a.dataset.id === neighborId)?.focus();
  }

  /** Opens the confirmation dialog; |run| executes if the user confirms. message null: show the time ranges. */
  function ask(title: string, message: string | null, run: () => Promise<unknown>): void {
    pending = { title, message, run };
    void tick().then(() => {
      dialog.returnValue = '';
      dialog.showModal();
    });
  }

  // The submit event is synchronous; the dialog's close event is dispatched with rendering and can lag in a
  // background tab, so the action runs from here.
  function onDialogSubmit(e: SubmitEvent): void {
    const p = pending;
    if (p && (e.submitter as HTMLButtonElement | null)?.value === 'ok') void act(p.run, `${p.title}: done`);
  }

  function deleteRangeChoice(): Promise<unknown> {
    const ms = RANGES.find((r) => r.id === rangeChoice)?.ms;
    if (ms === undefined) return Promise.resolve();
    const now = Date.now();
    return ms === null ? api.clearAll() : api.deleteRange(Math.max(0, now - ms), now, true);
  }

  function open(e: MouseEvent, v: Visit): void {
    // Middle click or Ctrl/Cmd/Shift+click: new tab (Shift: foreground). Plain click: this tab.
    const newTab = e.button === 1 || e.ctrlKey || e.metaKey || e.shiftKey;
    if (e.button > 1) return;
    e.preventDefault();
    void api.open(v.url, newTab, e.shiftKey).catch((err: unknown) => toast(`Cannot open: ${String(err)}`, { kind: 'error' }));
  }

  // ------------------------------------------------------------- keyboard

  function rowLinks(): HTMLAnchorElement[] {
    return listEl ? [...listEl.querySelectorAll<HTMLAnchorElement>('a.entry')] : [];
  }

  function onListKeydown(e: KeyboardEvent): void {
    const target = e.target as HTMLElement;
    if (!target.matches('a.entry')) return;
    const links = rowLinks();
    const i = links.indexOf(target as HTMLAnchorElement);
    if (e.key === 'ArrowDown' || e.key === 'ArrowUp') {
      e.preventDefault();
      links[Math.min(links.length - 1, Math.max(0, i + (e.key === 'ArrowDown' ? 1 : -1)))]?.focus();
    } else if (e.key === 'Home' || e.key === 'End') {
      e.preventDefault();
      (e.key === 'Home' ? links[0] : links[links.length - 1])?.focus();
    } else if (e.key === 'Delete') {
      e.preventDefault();
      const v = items.find((x) => String(x.id) === target.dataset.id);
      if (v) void removeVisit(v);
    }
  }

  function onPageKeydown(e: KeyboardEvent): void {
    // Ctrl/Cmd+F or "/" focuses the search field.
    const inField = e.target instanceof HTMLInputElement;
    if (((e.ctrlKey || e.metaKey) && e.key.toLowerCase() === 'f') || (e.key === '/' && !inField)) {
      e.preventDefault();
      searchInput.focus();
      searchInput.select();
    }
  }

  async function openMenu(e: MouseEvent, v: Visit): Promise<void> {
    const button = e.currentTarget as HTMLElement;
    const r = button.getBoundingClientRect();
    menu = { visit: v, x: r.right, y: r.bottom + window.scrollY, opener: button };
    await tick();
    menuEl?.querySelector<HTMLElement>('[role="menuitem"]')?.focus();
  }

  function closeMenu(restoreFocus = true): void {
    const opener = menu?.opener;
    menu = null;
    if (restoreFocus) opener?.focus();
  }

  function onMenuKeydown(e: KeyboardEvent): void {
    const entries = [...(menuEl?.querySelectorAll<HTMLElement>('[role="menuitem"]') ?? [])];
    const i = entries.indexOf(document.activeElement as HTMLElement);
    if (e.key === 'Escape') {
      e.preventDefault();
      closeMenu();
    } else if (e.key === 'ArrowDown' || e.key === 'ArrowUp') {
      e.preventDefault();
      const n = entries.length;
      entries[(i + (e.key === 'ArrowDown' ? 1 : n - 1)) % n]?.focus();
    } else if (e.key === 'Tab') {
      closeMenu(false);
    }
  }

  function menuAction(run: () => void): void {
    // Run first: the handlers read the menu's entry, which closing clears.
    run();
    closeMenu();
  }

  function onWindowPointerdown(e: PointerEvent): void {
    if (menu && menuEl && !menuEl.contains(e.target as Node) && e.target !== menu.opener) closeMenu(false);
  }
</script>

<svelte:window onkeydown={onPageKeydown} onpointerdown={onWindowPointerdown} />

<header>
  <div class="bar">
    <h1>History</h1>
    <label class="search field">
      <svg class="ic" width="16" height="16" viewBox="0 0 24 24" aria-hidden="true" focusable="false"><path d="M11 5a6 6 0 1 0 0 12a6 6 0 1 0 0-12z" /><path d="M15.5 15.5L20 20" /></svg>
      <input
        bind:this={searchInput}
        value={query}
        oninput={(e) => onSearchInput(e.currentTarget.value)}
        type="search"
        placeholder="Search history"
        aria-label="Search history"
        autocomplete="off"
        spellcheck="false"
      />
    </label>
    <button class="button" type="button" onclick={() => ask('Delete browsing history', null, deleteRangeChoice)}>Delete browsing history…</button>
  </div>
</header>

<main>
  {#if isMock}<p class="note">Development mock: data is fake.</p>{/if}
  <!-- UI-009: a failed refresh over entries already shown is a note; an empty list gets a designed state. -->
  {#if error && items.length}<p class="note warning" role="alert">{error}</p>{/if}

  {#if loading}
    <StatePanel kind="loading" title="Loading history…" />
  {:else if items.length === 0 && error}
    <StatePanel kind="error" title="History could not be loaded" text={error} action={{ label: 'Try again', run: () => load() }} />
  {:else if items.length === 0 && query.trim()}
    <StatePanel glyph={GLYPH.search} title="No history matches “{query.trim()}”" text="Search looks at page titles and addresses." />
  {:else if items.length === 0}
    <StatePanel glyph={GLYPH.history} title="Your history is empty" text="Pages you visit appear here, grouped by day." />
  {:else}
    <!-- svelte-ignore a11y_no_noninteractive_element_interactions -->
    <div class="days" bind:this={listEl} onkeydown={onListKeydown} role="list" aria-label="History entries">
      {#each groups as g (g.key)}
        <section class="group" role="listitem" aria-labelledby="day-{g.key}">
          <div class="head">
            <h2 id="day-{g.key}">{g.label}</h2>
            <button class="link-button" type="button" onclick={() => ask('Remove day', `Remove every visit from ${g.label}?`, () => api.deleteRange(g.start, g.end))}>
              Remove day
            </button>
          </div>
          <ul class="day card">
            {#each g.items as v (v.id)}
              {@const host = hostOf(v.url)}
              <li class="row">
                <time datetime={new Date(v.time).toISOString()}>{timeLabel(v.time)}</time>
                <span class="letter" style:--b="var(--mono-{hueBucket(host || v.title)}-bg)" style:--c="var(--mono-{hueBucket(host || v.title)}-fg)" aria-hidden="true">{monogram(v.url, v.title)}</span>
                <a class="entry" href={v.url} data-id={v.id} onclick={(e) => open(e, v)} onauxclick={(e) => open(e, v)} title={v.url}>
                  <span class="name">{v.title || v.url}</span>
                  {#if host}<span class="host">{host}</span>{/if}
                </a>
                <button class="icon-button" type="button" aria-label="Remove {v.title || v.url} from history" title="Remove from history" onclick={() => removeVisit(v)}>
                  <svg class="ic" width="16" height="16" viewBox="0 0 24 24" aria-hidden="true" focusable="false"><path d="M7.5 7.5l9 9" /><path d="M16.5 7.5l-9 9" /></svg>
                </button>
                <button
                  class="icon-button"
                  type="button"
                  aria-label="More actions for {v.title || v.url}"
                  aria-haspopup="menu"
                  aria-expanded={menu?.visit.id === v.id}
                  onclick={(e) => openMenu(e, v)}
                >
                  <svg class="ic" width="16" height="16" viewBox="0 0 24 24" aria-hidden="true" focusable="false">
                    <circle cx="5" cy="12" r="1.2" /><circle cx="12" cy="12" r="1.2" /><circle cx="19" cy="12" r="1.2" />
                  </svg>
                </button>
              </li>
            {/each}
          </ul>
        </section>
      {/each}
    </div>
    {#if next}
      <div class="more" bind:this={sentinel}>
        <button class="button" type="button" onclick={loadMore} disabled={loadingMore}>{loadingMore ? 'Loading…' : 'Show more'}</button>
      </div>
    {/if}
  {/if}

  <section class="group excluded" aria-labelledby="excluded-title">
    <div class="head"><h2 id="excluded-title">Sites never recorded</h2></div>
    {#if excluded.length === 0}
      <p class="hint">None. Use “Never record this site” in an entry's menu.</p>
    {:else}
      <ul class="day card">
        {#each excluded as host (host)}
          <li class="row">
            <span class="letter" style:--b="var(--mono-{hueBucket(host)}-bg)" style:--c="var(--mono-{hueBucket(host)}-fg)" aria-hidden="true">{monogram(`https://${host}/`, host)}</span>
            <span class="name">{host}</span>
            <button class="link-button" type="button" onclick={() => act(() => api.includeHost(host), `${host} will be recorded again`)} aria-label="Record {host} again">
              Record again
            </button>
          </li>
        {/each}
      </ul>
    {/if}
  </section>
</main>

{#if menu}
  <!-- Site actions cover the whole site: "www.example.com" acts on example.com and its subdomains. -->
  {@const host = hostOf(menu.visit.url).replace(/^www\./, '')}
  {@const v = menu.visit}
  <div class="menu" role="menu" tabindex="-1" aria-label="Entry actions" bind:this={menuEl} style:left="{menu.x}px" style:top="{menu.y}px" onkeydown={onMenuKeydown}>
    <button role="menuitem" type="button" onclick={() => menuAction(() => void act(() => api.deleteUrl(v.url), 'Every visit to this page removed'))}>
      Remove all visits to this page
    </button>
    {#if host}
      <button
        role="menuitem"
        type="button"
        onclick={() => menuAction(() => ask('Delete site history', `Remove every visit to ${host} and its subdomains?`, () => api.deleteHost(host)))}
      >
        Delete all from {host}
      </button>
      <hr />
      <button role="menuitem" type="button" onclick={() => menuAction(() => void act(() => api.excludeHost(host), `${host} will not be recorded`))}>
        Never record {host}
      </button>
    {/if}
  </div>
{/if}

<!-- Native modal: traps focus, Escape cancels; the submit button's value becomes returnValue. -->
<dialog bind:this={dialog} aria-labelledby="dialog-title" onclose={() => (pending = null)}>
  {#if pending}
    <form method="dialog" onsubmit={onDialogSubmit}>
      <!-- Initial focus on the heading: an Enter that opened the dialog must not also press a button in it. -->
      <!-- svelte-ignore a11y_autofocus -->
      <h2 id="dialog-title" tabindex="-1" autofocus>{pending.title}</h2>
      {#if pending.message === null}
        <fieldset>
          <legend>Time range</legend>
          {#each RANGES as r (r.id)}
            <label class="radio"><Radio name="range" checked={rangeChoice === r.id} onchange={() => (rangeChoice = r.id)} /> {r.label}</label>
          {/each}
        </fieldset>
        <p class="hint">Cookies and cache stay. Site visit scores are cleared now; some hidden lists of visited sites are removed the next time Veyra starts. Both in full, whatever the range.</p>
      {:else}
        <p>{pending.message}</p>
      {/if}
      <div class="actions">
        <button class="button" value="">Cancel</button>
        <button class="button danger" value="ok">Delete</button>
      </div>
    </form>
  {/if}
</dialog>

<style>
  /* The page frame (shared look with downloads and bookmarks): a translucent bar that blurs what scrolls under it,
     with a hairline that appears only once something does; one centered column of cards. */
  header {
    position: sticky;
    top: 0;
    z-index: 2;
    background: color-mix(in oklab, var(--bg) 78%, transparent);
    backdrop-filter: blur(20px);
  }
  header::after {
    content: '';
    position: absolute;
    inset: auto 0 0;
    height: 1px;
    background: var(--border);
    opacity: 0;
    animation: edge linear both;
    animation-timeline: scroll();
    animation-range: 0 24px;
  }
  @keyframes -global--global-edge {
    to {
      opacity: 1;
    }
  }
  .bar,
  main {
    max-width: 880px;
    margin: 0 auto;
    padding: 0 var(--space-6);
  }
  h1 {
    margin: 0 auto 0 0;
    font-size: var(--text-4xl);
    line-height: 1.2;
  }
  circle {
    fill: currentColor;
  }
  ul {
    display: grid;
    gap: 2px;
    margin: 0;
    padding: var(--space-1);
    list-style: none;
  }
  .row:is(:hover, :focus-within, :has([aria-expanded='true'])) .icon-button {
    opacity: 1;
  }
  time {
    flex: none;
    width: 60px;
    color: var(--text-secondary);
    font-size: var(--text-sm);
    font-variant-numeric: tabular-nums;
  }

  /* UI-009 states in the display voice, the loading ring stepped (no endless smooth motion). */
  main :global(.state:not(.compact)) {
    padding-top: 10vh;
  }
  main :global(.state .title) {
    font-size: var(--text-3xl);
    font-feature-settings: var(--font-display-features);
    letter-spacing: -0.02em;
  }
  main :global(.state .spinner) {
    animation-timing-function: steps(12);
  }
  hr {
    height: 1px;
    margin: var(--space-1) var(--space-2);
    border: 0;
    background: var(--border);
  }

  dialog {
    width: min(400px, calc(100vw - 32px));
    padding: var(--space-6);
    border: 0;
  }
  dialog h2 {
    margin: 0 0 var(--space-2);
    font-size: var(--text-xl);
    font-weight: var(--weight-semibold);
  }
  dialog h2:focus-visible {
    outline: none;
  }
  dialog p {
    margin: 0;
    color: var(--text-secondary);
  }
  dialog .hint {
    margin: var(--space-3) 0 0;
  }
  fieldset {
    margin: var(--space-3) 0 0;
    padding: 0;
    border: 0;
  }
  legend {
    padding: 0;
    margin-bottom: var(--space-1);
    color: var(--text-secondary);
    font-size: var(--text-sm);
    font-weight: var(--weight-medium);
  }
  @media (max-width: 600px) {
    main {
      padding: 0 var(--space-4);
    }
    time {
      display: none;
    }
  }

  /* Page-only class names, written global to keep the page within its CSS budget (Svelte's scoping hash costs
     15-23 bytes per selector); none of them is used by a component on this page. */
  :global {
    .bar {
      display: flex;
      align-items: center;
      gap: var(--space-3);
      height: 64px;
    }
    .search {
      display: flex;
      flex: 0 1 300px;
      align-items: center;
      gap: var(--space-2);
      min-width: 0;
      color: var(--text-secondary);
      cursor: text;
    }
    .search input {
      flex: 1;
      min-width: 0;
      height: 100%;
      border: 0;
      outline: none;
      background: none;
    }
  
    /* Kit fix-up: page.css's `button { font: inherit; color: inherit }` outranks kit.css's :where() rules. Delete
       once page.css wraps that reset in :where(). */
    .button,
    .link-button {
      font-weight: var(--weight-medium);
    }
    .link-button {
      color: var(--accent);
      font-size: var(--text-sm);
    }
    .button.danger {
      color: light-dark(#fff, #2a0a07);
    }
    .button:disabled {
      color: var(--text-disabled);
    }
  
    .ic {
      flex: none;
      fill: none;
      stroke: currentColor;
      stroke-width: 1.75;
      stroke-linecap: round;
      stroke-linejoin: round;
    }
    .icon-button {
      display: grid;
      place-items: center;
      flex: none;
      width: var(--icon-button);
      height: var(--icon-button);
      border: 0;
      border-radius: var(--radius-md);
      background: none;
      color: var(--text-secondary);
      opacity: 0;
      transition:
        opacity var(--motion-micro) var(--ease-out),
        background-color var(--motion-micro) var(--ease-out),
        scale var(--motion-standard) var(--ease-spring);
    }
    .icon-button:hover {
      background: var(--surface-hover);
      color: var(--text-primary);
    }
    .icon-button:active {
      background: var(--surface-pressed);
      scale: 0.92;
    }
  
    .note,
    .hint {
      margin: var(--space-4) var(--space-3) 0;
      color: var(--text-secondary);
      font-size: var(--text-sm);
    }
    .note.warning {
      color: var(--warning);
    }
  
    /* Day groups: a quiet heading over a card of rows. */
    .group {
      margin: var(--space-6) 0;
    }
    .head {
      display: flex;
      align-items: center;
      justify-content: space-between;
      min-height: 24px;
      margin: 0 var(--space-1) var(--space-2) var(--space-3);
    }
    .head h2 {
      margin: 0;
      color: var(--text-secondary);
      font-size: var(--text-sm);
      font-weight: var(--weight-medium);
    }
    .head .link-button {
      opacity: 0.85;
    }
  
    /* Rows behave like the sidebar's tab rows: the wash appears at once and fades out, actions fade in without moving
       anything, a press squeezes the row a little. */
    .row {
      display: flex;
      align-items: center;
      gap: var(--space-3);
      height: 38px;
      padding: 0 var(--space-1) 0 var(--space-3);
      border-radius: var(--radius-md);
      transition:
        background-color var(--motion-micro) var(--ease-out),
        scale var(--motion-standard) var(--ease-spring);
    }
    .row:hover,
    .row:focus-within {
      background: var(--surface-hover);
      transition-duration: var(--motion-instant), var(--motion-standard);
    }
    .row:has(.entry:active) {
      background: var(--surface-pressed);
      scale: 0.99;
    }
    .row:has(.entry:focus-visible) {
      outline: var(--focus-w) solid var(--focus-ring);
    }
    .letter {
      display: grid;
      place-items: center;
      flex: none;
      width: 16px;
      height: 16px;
      border-radius: 4px;
      font-size: var(--text-2xs);
      font-weight: var(--weight-semibold);
      line-height: 1;
      background: var(--b);
      color: var(--c);
    }
    .entry {
      display: flex;
      flex: 1;
      align-items: center;
      align-self: stretch;
      gap: var(--space-2);
      min-width: 0;
      color: var(--text-primary);
      text-decoration: none;
    }
    .entry:focus-visible {
      outline: none;
    }
    .name {
      min-width: 0;
      overflow: hidden;
      text-overflow: ellipsis;
      white-space: nowrap;
    }
    .host {
      flex: none;
      max-width: 40%;
      overflow: hidden;
      text-overflow: ellipsis;
      white-space: nowrap;
      color: var(--text-secondary);
      font-size: var(--text-sm);
    }
    .more {
      display: flex;
      justify-content: center;
      padding: var(--space-2) 0 var(--space-4);
    }
    .excluded {
      margin-top: calc(var(--space-6) * 2);
    }
    .excluded .hint {
      margin-top: 0;
    }
    .excluded .name {
      flex: 1;
    }
  
    .menu {
      position: absolute;
      margin-top: var(--space-1);
      z-index: 3;
      display: flex;
      flex-direction: column;
      min-width: 232px;
      padding: var(--space-1);
      transform: translateX(-100%);
      /* The menu sits left of its anchor: grow from its top right corner (the transform's origin). */
      transform-origin: 0 0;
      border: var(--border-w) solid transparent;
      border-radius: var(--radius-lg);
      background: var(--surface-raised);
      box-shadow: var(--rim), var(--shadow-popover);
    }
    .menu button {
      height: 30px;
      padding: 0 var(--space-3);
      border: 0;
      border-radius: var(--radius-md);
      background: none;
      font-size: var(--text-md);
      text-align: left;
      white-space: nowrap;
    }
    .radio {
      display: flex;
      align-items: center;
      gap: var(--space-2);
      min-height: 32px;
    }
    .actions {
      display: flex;
      justify-content: flex-end;
      gap: var(--space-2);
      margin-top: var(--space-6);
    }
    @media (max-width: 600px) {
      .bar {
        flex-wrap: wrap;
        height: auto;
        padding: var(--space-3) var(--space-4);
      }
      .search {
        flex: 1 0 100%;
        order: 1;
      }
    }
    .menu button:is(:hover, :focus-visible) {
      background: var(--surface-hover);
    }
  }
</style>
