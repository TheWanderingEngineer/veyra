<script lang="ts">
  // veyra://downloads/ (DL-001): every download with progress, speed and time left; pause / resume / cancel /
  // retry / open / show in folder / remove; search; clear finished. Risky file types need an explicit confirmation
  // before opening (DL-004). Data and contracts: ./api.ts and docs/bridge/downloads.md.
  import { onMount, tick } from 'svelte';
  import { api, isMock } from './api';
  import { PageBridgeError } from '../../lib/page-bridge';
  import {
    dangerMessage,
    fraction,
    isActive,
    merge,
    statusText,
    type Download,
  } from '../../components/downloads/model';
  import { hostOf } from '../../lib/url';
  import { toast } from '../../lib/toast';
  import StatePanel from '../../components/feedback/StatePanel.svelte';
  import { GLYPH } from '../../components/feedback/glyphs';

  let query = $state('');
  let items: Download[] = $state.raw([]);
  let loading = $state(true);
  let error = $state('');
  let pendingOpen: Download | null = $state(null);

  let searchInput: HTMLInputElement;
  let dialog: HTMLDialogElement;

  const dayFormat = new Intl.DateTimeFormat(undefined, { weekday: 'long', year: 'numeric', month: 'long', day: 'numeric' });
  const startOfDay = (ms: number) => {
    const d = new Date(ms);
    return new Date(d.getFullYear(), d.getMonth(), d.getDate()).getTime();
  };
  function dayLabel(start: number): string {
    const today = startOfDay(Date.now());
    if (start === today) return 'Today';
    if (start === startOfDay(today - 1)) return 'Yesterday';
    return dayFormat.format(start);
  }

  const visible = $derived.by(() => {
    const words = query.trim().toLowerCase().split(/\s+/).filter(Boolean);
    if (!words.length) return items;
    return items.filter((d) => {
      const hay = `${d.fileName} ${d.url}`.toLowerCase();
      return words.every((w) => hay.includes(w));
    });
  });

  const groups = $derived.by(() => {
    const out: { start: number; label: string; items: Download[] }[] = [];
    for (const d of visible) {
      const start = startOfDay(d.startTime);
      let g = out[out.length - 1];
      if (!g || g.start !== start) out.push((g = { start, label: dayLabel(start), items: [] }));
      g.items.push(d);
    }
    return out;
  });

  const finishedCount = $derived(items.filter((d) => !isActive(d)).length);

  // ------------------------------------------------------------------ loading

  let generation = 0;
  async function load(): Promise<void> {
    const gen = ++generation;
    try {
      const list = await api.list();
      if (gen !== generation) return;
      items = list;
      error = '';
    } catch (e) {
      if (gen === generation) error = e instanceof Error ? e.message : String(e);
    } finally {
      if (gen === generation) loading = false;
    }
  }

  let reloadTimer: ReturnType<typeof setTimeout> | undefined;
  function scheduleReload(ms = 250): void {
    clearTimeout(reloadTimer);
    reloadTimer = setTimeout(() => void load(), ms);
  }

  onMount(() => {
    void load();
    api.onChanged((c) => {
      items = merge(items, c);
      // Private downloads are not broadcast: this window may need to list them (only private windows see them).
      if (c.privateChanged) scheduleReload();
    });
    // The dev mock has no events: poll so the running download moves.
    const poll = isMock ? setInterval(() => void load(), 1000) : undefined;
    searchInput.focus();
    return () => clearInterval(poll);
  });

  // ------------------------------------------------------------------ actions

  /** Results and failures are toasts (UI-031); `done` is left out where the result shows by itself (a file opens). */
  async function run(action: () => Promise<unknown>, done?: string): Promise<void> {
    try {
      await action();
      if (done) toast(done);
    } catch (e) {
      if (e instanceof PageBridgeError && e.code === 410) {
        toast('The file was moved or deleted', { kind: 'error' });
        scheduleReload(0);
      } else {
        toast(`Failed: ${e instanceof Error ? e.message : String(e)}`, { kind: 'error' });
      }
    }
  }

  function openItem(d: Download): void {
    if (d.danger !== 'safe') {
      pendingOpen = d;
      void tick().then(() => {
        dialog.returnValue = '';
        dialog.showModal();
      });
      return;
    }
    void run(() => api.open(d.id));
  }

  // The submit event is synchronous (the dialog's close event can lag in a background tab).
  function onDialogSubmit(e: SubmitEvent): void {
    const d = pendingOpen;
    if (d && (e.submitter as HTMLButtonElement | null)?.value === 'open') {
      void run(() => api.open(d.id, true));
    }
  }

  async function remove(d: Download): Promise<void> {
    items = items.filter((x) => x.id !== d.id);
    await run(() => api.remove(d.id), `${d.fileName} removed from the list`);
  }

  function onPageKeydown(e: KeyboardEvent): void {
    const inField = e.target instanceof HTMLInputElement;
    if (((e.ctrlKey || e.metaKey) && e.key.toLowerCase() === 'f') || (e.key === '/' && !inField)) {
      e.preventDefault();
      searchInput.focus();
      searchInput.select();
    }
  }

  const extOf = (name: string) => {
    const dot = name.lastIndexOf('.');
    return dot > 0 ? name.slice(dot + 1, dot + 5).toUpperCase() : 'FILE';
  };
  const openable = (d: Download) => d.state === 'complete' && d.fileExists !== false && d.path !== '';
</script>

<svelte:window onkeydown={onPageKeydown} />

<header>
  <div class="bar">
    <h1>Downloads</h1>
    <label class="search field">
      <svg class="ic" width="16" height="16" viewBox="0 0 24 24" aria-hidden="true" focusable="false"><path d="M11 5a6 6 0 1 0 0 12a6 6 0 1 0 0-12z" /><path d="M15.5 15.5L20 20" /></svg>
      <input
        bind:this={searchInput}
        bind:value={query}
        type="search"
        placeholder="Search downloads"
        aria-label="Search downloads"
        autocomplete="off"
        spellcheck="false"
      />
    </label>
    <button class="button" type="button" disabled={finishedCount === 0} onclick={() => run(() => api.clearFinished(), 'Finished downloads cleared')}>
      Clear finished
    </button>
  </div>
</header>

<main>
  {#if isMock}<p class="note">Development mock: data is fake.</p>{/if}
  <!-- UI-009: a failed refresh over downloads already shown is a note; an empty list gets a designed state. -->
  {#if error && visible.length}<p class="note warning" role="alert">{error}</p>{/if}

  {#if loading}
    <StatePanel kind="loading" title="Loading downloads…" />
  {:else if visible.length === 0 && error}
    <StatePanel kind="error" title="Downloads could not be loaded" text={error} action={{ label: 'Try again', run: () => load() }} />
  {:else if visible.length === 0 && query.trim()}
    <StatePanel glyph={GLYPH.search} title="No downloads match “{query.trim()}”" text="Search looks at file names and addresses." />
  {:else if visible.length === 0}
    <StatePanel glyph={GLYPH.download} title="No downloads yet" text="Files you download appear here." />
  {:else}
    {#each groups as g (g.start)}
      <section class="group" aria-labelledby="day-{g.start}">
        <h2 id="day-{g.start}">{g.label}</h2>
        <ul class="day card">
          {#each g.items as d (d.id)}
            {@const host = hostOf(d.url)}
            {@const f = fraction(d)}
            {@const gone = d.state === 'cancelled' || d.fileExists === false}
            <li class="row" class:active={isActive(d)} class:muted={gone} class:failed={d.state === 'interrupted'}>
              <span class="ext" class:risky={d.danger !== 'safe'} aria-hidden="true">{extOf(d.fileName)}</span>
              <div class="body">
                <div class="line">
                  {#if openable(d)}
                    <button class="name link" type="button" title="Open {d.fileName}" onclick={() => openItem(d)}>{d.fileName}</button>
                  {:else}
                    <span class="name" class:struck={gone}>{d.fileName}</span>
                  {/if}
                  {#if d.danger === 'dangerous'}
                    <span class="badge" title="Can run programs when opened">Program</span>
                  {:else if d.danger === 'archive'}
                    <span class="badge" title="May contain programs">Archive</span>
                  {/if}
                  {#if d.private}<span class="badge private">Private</span>{/if}
                </div>
                {#if isActive(d)}
                  <div
                    class="progress"
                    class:paused={d.state === 'paused'}
                    class:indeterminate={f === null}
                    role="progressbar"
                    aria-label="Progress of {d.fileName}"
                    aria-valuemin={0}
                    aria-valuemax={100}
                    aria-valuenow={f === null ? undefined : Math.round(f * 100)}
                  >
                    <span style:--f={f ?? 0}></span>
                  </div>
                {/if}
                <span class="meta"
                  ><span class="status">{statusText(d)}</span>{#if host}<span class="host" title={d.url}>· {host}</span>{/if}</span
                >
              </div>
              <div class="actions">
                {#if d.state === 'in_progress' && d.live}
                  <button class="button small" type="button" onclick={() => run(() => api.pause(d.id), 'Paused')}>Pause</button>
                {:else if (d.state === 'paused' || d.state === 'interrupted') && d.live}
                  <button class="button small" type="button" onclick={() => run(() => api.resume(d.id), 'Resumed')}>Resume</button>
                {/if}
                {#if isActive(d) && d.live}
                  <button class="button small" type="button" onclick={() => run(() => api.cancel(d.id), 'Cancelled')}>Cancel</button>
                {/if}
                {#if d.state === 'cancelled' || d.state === 'interrupted' || (d.state === 'complete' && d.fileExists === false)}
                  <button class="button small" type="button" onclick={() => run(() => api.retry(d.id), 'Downloading again')}>Retry</button>
                {/if}
                {#if openable(d)}
                  <button class="button small" type="button" onclick={() => run(() => api.showInFolder(d.id))}>Show in folder</button>
                {/if}
                {#if !isActive(d)}
                  <button class="icon-button" type="button" aria-label="Remove {d.fileName} from the list" title="Remove from list" onclick={() => remove(d)}>
                    <svg class="ic" width="16" height="16" viewBox="0 0 24 24" aria-hidden="true" focusable="false"><path d="M7.5 7.5l9 9" /><path d="M16.5 7.5l-9 9" /></svg>
                  </button>
                {/if}
              </div>
            </li>
          {/each}
        </ul>
      </section>
    {/each}
  {/if}
</main>

<!-- DL-004: opening a risky file type needs an explicit confirmation. Escape / Cancel keep it closed. -->
<dialog bind:this={dialog} aria-labelledby="dialog-title" onclose={() => (pendingOpen = null)}>
  {#if pendingOpen}
    <form method="dialog" onsubmit={onDialogSubmit}>
      <!-- svelte-ignore a11y_autofocus -->
      <h2 id="dialog-title" tabindex="-1" autofocus>Open this file?</h2>
      <p>{dangerMessage(pendingOpen)}</p>
      {#if hostOf(pendingOpen.url)}<p class="hint">Downloaded from {hostOf(pendingOpen.url)}</p>{/if}
      <div class="dialog-actions">
        <button class="button" value="">Cancel</button>
        <button class="button danger" value="open">Open anyway</button>
      </div>
    </form>
  {/if}
</dialog>

<style>
  /* The page frame (shared look with history and bookmarks): a translucent bar that blurs what scrolls under it,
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
  ul {
    display: grid;
    gap: 2px;
    margin: 0;
    padding: var(--space-1);
    list-style: none;
  }
  @keyframes -global--global-sweep {
    from {
      translate: -100% 0;
    }
    to {
      translate: 360% 0;
    }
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
    margin: var(--space-2) 0 0;
  }
  @media (max-width: 600px) {
    main {
      padding: 0 var(--space-4);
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
    .ic {
      flex: none;
      fill: none;
      stroke: currentColor;
      stroke-width: 1.75;
      stroke-linecap: round;
      stroke-linejoin: round;
    }
  
    /* Kit fix-up: page.css's `button { font: inherit; color: inherit }` outranks kit.css's :where() rules. Delete
       once page.css wraps that reset in :where(). */
    .button {
      font-weight: var(--weight-medium);
    }
    .button.small {
      font-size: var(--text-sm);
    }
    .button.danger {
      color: light-dark(#fff, #2a0a07);
    }
    .button:disabled {
      color: var(--text-disabled);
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
      transition:
        background-color var(--motion-micro) var(--ease-out),
        scale var(--motion-standard) var(--ease-spring);
    }
    .icon-button:hover {
      background: var(--surface-hover);
      color: var(--text-primary);
    }
    .icon-button:active {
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
  
    .group {
      margin: var(--space-6) 0;
    }
    .group h2 {
      margin: 0 var(--space-3) var(--space-2);
      color: var(--text-secondary);
      font-size: var(--text-sm);
      font-weight: var(--weight-medium);
      line-height: 24px;
    }
  
    .row {
      display: flex;
      align-items: center;
      gap: var(--space-3);
      min-height: 56px;
      padding: var(--space-2) var(--space-2) var(--space-2) var(--space-3);
      border-radius: var(--radius-md);
      transition: background-color var(--motion-micro) var(--ease-out);
    }
    .row:hover,
    .row:focus-within {
      background: var(--surface-hover);
      transition-duration: var(--motion-instant);
    }
    /* The file: a small tile with the extension, tinted by state (active, risky, failed, gone). */
    .ext {
      display: grid;
      place-items: center;
      flex: none;
      width: 36px;
      height: 36px;
      border-radius: var(--radius-md);
      background: var(--mono-1-bg);
      box-shadow: inset 0 0 0 var(--border-w) var(--border);
      color: var(--mono-1-fg);
      font-size: var(--text-2xs);
      font-weight: var(--weight-semibold);
    }
    .ext.risky {
      background: var(--mono-3-bg);
      color: var(--mono-3-fg);
    }
    .active .ext {
      background: var(--accent-soft);
      color: var(--accent);
    }
    .failed .ext {
      background: var(--mono-4-bg);
      color: var(--mono-4-fg);
    }
    .muted .ext {
      background: var(--mono-5-bg);
      color: var(--mono-5-fg);
    }
    .body {
      display: flex;
      flex: 1;
      flex-direction: column;
      gap: 3px;
      min-width: 0;
    }
    .line {
      display: flex;
      align-items: center;
      gap: var(--space-2);
      min-width: 0;
    }
    .name {
      min-width: 0;
      overflow: hidden;
      text-overflow: ellipsis;
      white-space: nowrap;
      font-weight: var(--weight-medium);
    }
    .name.link {
      padding: 0;
      border: 0;
      border-radius: var(--radius-sm);
      background: none;
      text-align: left;
      cursor: pointer;
    }
    .name.link:hover {
      color: var(--accent);
    }
    .struck {
      color: var(--text-secondary);
      text-decoration: line-through;
    }
    .badge {
      flex: none;
      padding: 0 7px;
      border-radius: var(--radius-full);
      background: var(--mono-3-bg);
      color: var(--mono-3-fg);
      font-size: var(--text-xs);
      font-weight: var(--weight-medium);
      line-height: 18px;
    }
    .badge.private {
      background: var(--mono-0-bg);
      color: var(--mono-0-fg);
    }
    .meta {
      display: flex;
      gap: var(--space-1);
      min-width: 0;
      color: var(--text-secondary);
      font-size: var(--text-sm);
      font-variant-numeric: tabular-nums;
      white-space: nowrap;
    }
    .status {
      flex: none;
    }
    .failed .status {
      color: var(--danger);
    }
    .host {
      overflow: hidden;
      text-overflow: ellipsis;
    }
  
    /* Progress: a slim accent bar with a rounded cap, moved by transform. Unknown size: a short segment that steps
       across (no endless smooth motion). Paused: the bar in secondary ink. */
    .progress {
      position: relative;
      height: 4px;
      margin: 3px 0 1px;
      border-radius: var(--radius-full);
      background: var(--skeleton);
      overflow: hidden;
    }
    .progress span {
      position: absolute;
      inset: 0;
      border-radius: inherit;
      background: var(--accent);
      translate: calc(var(--f) * 100% - 100%) 0;
      transition: translate var(--motion-standard) var(--ease-out);
    }
    .paused span {
      background: var(--text-secondary);
    }
    .indeterminate span {
      width: 28%;
      translate: none;
      animation: sweep 1.8s steps(9) infinite;
    }
    .actions {
      display: flex;
      flex: none;
      align-items: center;
      gap: 6px;
    }
    /* Finished rows: their actions fade in on hover or keyboard focus (running and failed ones keep theirs in view). */
    .row:not(.active, .failed) .actions {
      opacity: 0;
      transition: opacity var(--motion-micro) var(--ease-out);
    }
    .dialog-actions {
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
      .row {
        flex-wrap: wrap;
      }
      .actions {
        opacity: 1 !important;
        width: 100%;
        justify-content: flex-end;
      }
    }
    .row:is(:hover, :focus-within) .actions {
      opacity: 1;
    }
  }
</style>
