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
    return ms === null ? api.clearAll() : api.deleteRange(Math.max(0, now - ms), now);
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
    return listEl ? [...listEl.querySelectorAll<HTMLAnchorElement>('a.title')] : [];
  }

  function onListKeydown(e: KeyboardEvent): void {
    const target = e.target as HTMLElement;
    if (!target.matches('a.title')) return;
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
    <label class="search">
      <svg class="icon" width="16" height="16" viewBox="0 0 24 24" aria-hidden="true" focusable="false"><path d="M11 5a6 6 0 1 0 0 12a6 6 0 1 0 0-12z" /><path d="M15.5 15.5L20 20" /></svg>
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
        <section class="day" role="listitem" aria-labelledby="day-{g.key}">
          <div class="day-head">
            <h2 id="day-{g.key}">{g.label}</h2>
            <button class="link-button" type="button" onclick={() => ask('Remove day', `Remove every visit from ${g.label}?`, () => api.deleteRange(g.start, g.end))}>
              Remove day
            </button>
          </div>
          <ul>
            {#each g.items as v (v.id)}
              {@const host = hostOf(v.url)}
              <li class="row">
                <time datetime={new Date(v.time).toISOString()}>{timeLabel(v.time)}</time>
                <span class="letter mono-{hueBucket(host || v.title)}" aria-hidden="true">{monogram(v.url, v.title)}</span>
                <a class="title" href={v.url} data-id={v.id} onclick={(e) => open(e, v)} onauxclick={(e) => open(e, v)} title={v.url}>
                  <span class="name">{v.title || v.url}</span>
                  {#if host}<span class="host">{host}</span>{/if}
                </a>
                <button class="icon-button" type="button" aria-label="Remove {v.title || v.url} from history" title="Remove from history" onclick={() => removeVisit(v)}>
                  <svg class="icon" width="16" height="16" viewBox="0 0 24 24" aria-hidden="true" focusable="false"><path d="M7.5 7.5l9 9" /><path d="M16.5 7.5l-9 9" /></svg>
                </button>
                <button
                  class="icon-button"
                  type="button"
                  aria-label="More actions for {v.title || v.url}"
                  aria-haspopup="menu"
                  aria-expanded={menu?.visit.id === v.id}
                  onclick={(e) => openMenu(e, v)}
                >
                  <svg class="icon" width="16" height="16" viewBox="0 0 24 24" aria-hidden="true" focusable="false">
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

  <section class="excluded" aria-labelledby="excluded-title">
    <h2 id="excluded-title">Sites never recorded</h2>
    {#if excluded.length === 0}
      <p class="hint">None. Use “Never record this site” in an entry's menu.</p>
    {:else}
      <ul>
        {#each excluded as host (host)}
          <li>
            <span>{host}</span>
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
        <p class="hint">Only the history list is deleted; cookies and cache stay.</p>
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
  header {
    position: sticky;
    top: 0;
    z-index: 2;
    background: color-mix(in oklab, var(--bg) 92%, transparent);
    backdrop-filter: blur(8px);
    border-bottom: var(--border-w) solid var(--border);
  }
  .bar,
  main {
    max-width: 880px;
    margin: 0 auto;
    padding: 0 var(--space-6);
  }
  .bar {
    display: flex;
    align-items: center;
    gap: var(--space-4);
    height: 64px;
  }
  h1 {
    margin: 0;
    font-size: var(--text-3xl);
    font-weight: var(--weight-semibold);
  }
  .search {
    display: flex;
    flex: 1;
    align-items: center;
    gap: var(--space-2);
    height: 36px;
    padding: 0 var(--space-3);
    border-radius: var(--radius-full);
    background: var(--surface-hover);
    color: var(--text-secondary);
  }
  .search:focus-within {
    background: var(--surface);
    box-shadow:
      inset 0 0 0 var(--border-w) var(--border-strong),
      0 0 0 var(--focus-w) var(--focus-ring);
  }
  .search input {
    flex: 1;
    min-width: 0;
    border: 0;
    outline: none;
    background: transparent;
    color: var(--text-primary);
  }

  .icon {
    flex: none;
    fill: none;
    stroke: currentColor;
    stroke-width: 1.75;
    stroke-linecap: round;
    stroke-linejoin: round;
  }
  circle {
    fill: currentColor;
  }

  .button {
    height: 32px;
    padding: 0 var(--space-3);
    border: var(--border-w) solid var(--border-strong);
    border-radius: var(--radius-md);
    background: var(--surface);
    white-space: nowrap;
  }
  .button:hover {
    background: var(--surface-hover);
  }
  .button.danger {
    border-color: transparent;
    background: var(--accent);
    color: var(--accent-text);
  }
  .button:disabled {
    color: var(--text-disabled);
  }
  .link-button {
    padding: 2px var(--space-1);
    border: 0;
    border-radius: var(--radius-sm);
    background: none;
    color: var(--accent);
    font-size: var(--text-sm);
  }
  .link-button:hover {
    text-decoration: underline;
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
  }
  .icon-button:hover {
    background: var(--surface-hover);
    color: var(--text-primary);
  }

  .note,
  .hint {
    color: var(--text-secondary);
  }
  .note.warning {
    color: var(--warning);
  }

  .day {
    margin: var(--space-5) 0;
    border-radius: var(--radius-lg);
    background: var(--surface);
    box-shadow: inset 0 0 0 var(--border-w) var(--border);
    overflow: hidden;
  }
  .day-head {
    display: flex;
    align-items: center;
    justify-content: space-between;
    padding: var(--space-3) var(--space-4) var(--space-1);
  }
  h2 {
    margin: 0;
    font-size: var(--text-md);
    font-weight: var(--weight-semibold);
  }
  ul {
    margin: 0;
    padding: 0 0 var(--space-2);
    list-style: none;
  }
  .row {
    display: flex;
    align-items: center;
    gap: var(--space-3);
    min-height: 40px;
    padding: 0 var(--space-2) 0 var(--space-4);
  }
  .row:hover,
  .row:focus-within {
    background: var(--surface-hover);
  }
  .row .icon-button {
    opacity: 0;
  }
  .row:hover .icon-button,
  .row:focus-within .icon-button,
  .row .icon-button[aria-expanded='true'] {
    opacity: 1;
  }
  time {
    flex: none;
    width: 52px;
    color: var(--text-secondary);
    font-size: var(--text-sm);
    font-variant-numeric: tabular-nums;
  }
  .letter {
    display: grid;
    place-items: center;
    flex: none;
    width: 16px;
    height: 16px;
    border-radius: var(--radius-sm);
    font-size: var(--text-2xs);
    font-weight: var(--weight-semibold);
  }
  .mono-0 { background: var(--mono-0-bg); color: var(--mono-0-fg); }
  .mono-1 { background: var(--mono-1-bg); color: var(--mono-1-fg); }
  .mono-2 { background: var(--mono-2-bg); color: var(--mono-2-fg); }
  .mono-3 { background: var(--mono-3-bg); color: var(--mono-3-fg); }
  .mono-4 { background: var(--mono-4-bg); color: var(--mono-4-fg); }
  .mono-5 { background: var(--mono-5-bg); color: var(--mono-5-fg); }
  .title {
    display: flex;
    flex: 1;
    align-items: baseline;
    gap: var(--space-2);
    min-width: 0;
    padding: var(--space-1) 0;
    border-radius: var(--radius-sm);
    color: var(--text-primary);
    text-decoration: none;
  }
  .title .name {
    min-width: 0;
    overflow: hidden;
    text-overflow: ellipsis;
    white-space: nowrap;
  }
  .title:hover .name {
    text-decoration: underline;
  }
  .title .host {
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
    padding: var(--space-4);
  }

  .excluded {
    margin: var(--space-6) 0;
    padding-top: var(--space-4);
    border-top: var(--border-w) solid var(--border);
  }
  .excluded ul {
    padding: var(--space-2) 0;
  }
  .excluded li {
    display: flex;
    align-items: center;
    gap: var(--space-3);
    min-height: 32px;
  }

  .menu {
    position: absolute;
    z-index: 3;
    display: flex;
    flex-direction: column;
    min-width: 220px;
    padding: var(--space-1);
    transform: translateX(-100%);
    border-radius: var(--radius-lg);
    background: var(--surface);
    box-shadow:
      inset 0 0 0 var(--border-w) var(--border-strong),
      var(--shadow-popover);
  }
  .menu button {
    padding: var(--space-2) var(--space-3);
    border: 0;
    border-radius: var(--radius-md);
    background: none;
    text-align: left;
  }
  .menu button:hover,
  .menu button:focus-visible {
    background: var(--surface-hover);
  }
  .menu button:focus-visible {
    outline-offset: -2px;
  }

  dialog {
    width: min(420px, calc(100vw - 32px));
    padding: var(--space-5);
    border: 0;
    border-radius: var(--radius-lg);
    background: var(--surface);
    color: var(--text-primary);
    box-shadow:
      inset 0 0 0 var(--border-w) var(--border-strong),
      0 16px 48px rgb(0 0 0 / 0.25);
  }
  dialog::backdrop {
    background: rgb(0 0 0 / 0.35);
  }
  dialog h2 {
    margin-bottom: var(--space-3);
    font-size: var(--text-xl);
  }
  fieldset {
    margin: 0;
    padding: 0;
    border: 0;
  }
  legend {
    margin-bottom: var(--space-2);
    color: var(--text-secondary);
  }
  .radio {
    display: flex;
    align-items: center;
    gap: var(--space-2);
    min-height: 28px;
  }
  .actions {
    display: flex;
    justify-content: flex-end;
    gap: var(--space-2);
    margin-top: var(--space-4);
  }
  @media (max-width: 560px) {
    .bar {
      flex-wrap: wrap;
      height: auto;
      padding-block: var(--space-3);
    }
    time {
      display: none;
    }
  }
</style>
