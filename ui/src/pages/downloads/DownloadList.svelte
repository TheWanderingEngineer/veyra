<script lang="ts">
  // The list of veyra://downloads/ (DL-001, DL-008, DL-009), a lazy chunk of the page (Downloads.svelte keeps the
  // header, the data and the open-risky-file dialog): category chips with counts, date sections (Today, Yesterday,
  // This week, Earlier) or one section per site, search over name, site, address, type and category (./organize.ts),
  // and keyboard moves between rows: Up/Down/Home/End, Enter opens, Delete removes from the list. A held download
  // (DL-010) says why and offers Keep / Discard; one the antivirus blocked is not offered again.
  import { api } from './api';
  import { byDate, bySite, countKinds, KIND_LABEL, KINDS, kindOf, ofKind, search, type Section } from './organize';
  import { fraction, heldMessage, isActive, isBlocked, statusText, type Download, type Kind } from '../../components/downloads/model';
  import StatePanel from '../../components/feedback/StatePanel.svelte';
  import { GLYPH } from '../../components/feedback/glyphs';
  import { hostOf } from '../../lib/url';

  let {
    items,
    query,
    run,
    openItem,
    remove,
  }: {
    items: Download[];
    query: string;
    run: (action: () => Promise<unknown>, done?: string) => Promise<void>;
    openItem: (d: Download) => void;
    remove: (d: Download) => Promise<void>;
  } = $props();

  const SITE_KEY = 'veyra.downloads.bySite';
  let kind = $state<Kind | 'all'>('all');
  let sites = $state(readSites());
  function readSites(): boolean {
    try {
      return localStorage.getItem(SITE_KEY) === '1';
    } catch {
      return false;
    }
  }
  $effect(() => {
    try {
      localStorage.setItem(SITE_KEY, sites ? '1' : '0');
    } catch {
      // Storage off: the choice lasts for this visit.
    }
  });

  const found = $derived(search(items, query));
  const counts = $derived(countKinds(found));
  const chips = $derived(KINDS.filter((k) => counts[k] > 0 || k === kind));
  const shown = $derived(ofKind(found, kind));
  const sections: Section[] = $derived(sites ? bySite(shown) : byDate(shown));

  const extOf = (name: string) => {
    const dot = name.lastIndexOf('.');
    return dot > 0 ? name.slice(dot + 1, dot + 5).toUpperCase() : 'FILE';
  };
  const openable = (d: Download) => d.state === 'complete' && d.fileExists !== false && d.path !== '';

  // Rows are focusable (tabindex -1): Up/Down/Home/End move between them, Enter opens the file, Delete removes it.
  function onKeydown(e: KeyboardEvent) {
    if (e.ctrlKey || e.metaKey || e.altKey) return;
    const row = (e.target as Element | null)?.closest?.<HTMLElement>('li.row');
    if (!row || e.target !== row) return;
    const rows = [...document.querySelectorAll<HTMLElement>('main li.row')];
    const i = rows.indexOf(row);
    const d = items.find((x) => x.id === Number(row.dataset.id));
    let next = -1;
    switch (e.key) {
      case 'ArrowDown':
        next = Math.min(rows.length - 1, i + 1);
        break;
      case 'ArrowUp':
        if (i === 0) {
          e.preventDefault();
          document.querySelector<HTMLElement>('header input')?.focus();
          return;
        }
        next = i - 1;
        break;
      case 'Home':
        next = 0;
        break;
      case 'End':
        next = rows.length - 1;
        break;
      case 'Enter':
        if (d && openable(d)) openItem(d);
        e.preventDefault();
        return;
      case 'Delete':
        if (d && !isActive(d)) {
          (rows[i + 1] ?? rows[i - 1])?.focus();
          void remove(d);
        }
        e.preventDefault();
        return;
      default:
        return;
    }
    e.preventDefault();
    rows[next]?.focus();
  }
</script>

<svelte:document onkeydown={onKeydown} />

{#if items.length}
  <div class="tools">
    <div class="chips" role="toolbar" aria-label="File types">
      <button class="chip" type="button" aria-pressed={kind === 'all'} data-kind="all" onclick={() => (kind = 'all')}>
        All <span class="count">{counts.all}</span>
      </button>
      {#each chips as k (k)}
        <button class="chip" type="button" aria-pressed={kind === k} data-kind={k} onclick={() => (kind = kind === k ? 'all' : k)}>
          {KIND_LABEL[k]} <span class="count">{counts[k]}</span>
        </button>
      {/each}
    </div>
    <label class="by-site">
      <!-- Not bind:checked: that binding would join the input-binding chunk every page loads (newtab budget). -->
      <input type="checkbox" checked={sites} onchange={(e) => (sites = e.currentTarget.checked)} data-by-site />
      Group by site
    </label>
  </div>
{/if}

{#if items.length === 0}
  <StatePanel glyph={GLYPH.download} title="No downloads yet" text="Files you download appear here." />
{:else if shown.length === 0 && query.trim()}
  <StatePanel
    glyph={GLYPH.search}
    title="No {kind === 'all' ? '' : `${KIND_LABEL[kind].toLowerCase()} `}downloads match “{query.trim()}”"
    text="Search looks at file names, sites, addresses, file types and categories."
  />
{:else if shown.length === 0}
  <StatePanel glyph={GLYPH.download} title="No {KIND_LABEL[kind as Kind].toLowerCase()} downloads" text="Choose All to see every download." />
{:else}
  <p class="sr" role="status">{shown.length === 1 ? '1 download' : `${shown.length} downloads`}</p>
  {#each sections as g (g.key)}
    <section class="group" aria-labelledby="sec-{g.key}">
      <h2 id="sec-{g.key}" dir="auto">{g.label} <span class="count">{g.items.length}</span></h2>
      <ul class="day card">
        {#each g.items as d (d.id)}
          {@const host = hostOf(d.url)}
          {@const f = fraction(d)}
          {@const gone = d.state === 'cancelled' || d.fileExists === false}
          {@const k = kindOf(d)}
          <li
            class="row"
            class:active={isActive(d)}
            class:muted={gone}
            class:failed={d.state === 'interrupted'}
            class:held={!!d.held}
            tabindex="-1"
            data-id={d.id}
            data-kind={k}
            aria-label="{d.fileName}, {KIND_LABEL[k]}, {statusText(d)}"
          >
            <span class="ext" class:risky={d.danger !== 'safe'} aria-hidden="true" title={KIND_LABEL[k]}>{extOf(d.fileName)}</span>
            <div class="body">
              <div class="line">
                {#if openable(d)}
                  <button class="name link" type="button" dir="auto" title="Open {d.fileName}" onclick={() => openItem(d)}>{d.fileName}</button>
                {:else}
                  <span class="name" class:struck={gone} dir="auto">{d.fileName}</span>
                {/if}
                {#if d.danger === 'dangerous'}
                  <span class="badge" title="Can run programs when opened">Program</span>
                {:else if d.danger === 'archive'}
                  <span class="badge" title="May contain programs">Archive</span>
                {/if}
                {#if d.private}<span class="badge private">Private</span>{/if}
              </div>
              {#if d.held}
                <p class="held-why" role="alert">{heldMessage(d)}</p>
              {:else if isActive(d)}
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
                ><span class="status">{statusText(d)}</span>{#if host && !sites}<span class="host" title={d.url}>· {host}</span>{/if}<span
                  class="kind">· {KIND_LABEL[k]}</span
                ></span
              >
            </div>
            <div class="actions">
              {#if d.held}
                <button class="button small" type="button" onclick={() => run(() => api.discard(d.id), 'Discarded')}>Discard</button>
                <button class="button small" type="button" onclick={() => run(() => api.keep(d.id), 'Saving')}>Keep</button>
              {:else if d.state === 'in_progress' && d.live}
                <button class="button small" type="button" onclick={() => run(() => api.pause(d.id), 'Paused')}>Pause</button>
              {:else if (d.state === 'paused' || d.state === 'interrupted') && d.live && !isBlocked(d)}
                <button class="button small" type="button" onclick={() => run(() => api.resume(d.id), 'Resumed')}>Resume</button>
              {/if}
              {#if isActive(d) && d.live && !d.held}
                <button class="button small" type="button" onclick={() => run(() => api.cancel(d.id), 'Cancelled')}>Cancel</button>
              {/if}
              {#if d.state === 'cancelled' || (d.state === 'interrupted' && !isBlocked(d)) || (d.state === 'complete' && d.fileExists === false)}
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

<style>
  /* Category chips (one choice; the chosen one again goes back to All) and the site switch, above the sections. */
  .tools {
    display: flex;
    flex-wrap: wrap;
    align-items: center;
    gap: var(--space-2) var(--space-4);
    margin: var(--space-4) var(--space-1) 0;
  }
  .chips {
    display: flex;
    flex: 1;
    flex-wrap: wrap;
    gap: 6px;
  }
  .chip {
    display: inline-flex;
    align-items: center;
    gap: 6px;
    height: 28px;
    padding: 0 10px;
    border: 0;
    border-radius: var(--radius-full);
    background: var(--surface);
    box-shadow: inset 0 0 0 var(--border-w) var(--border);
    color: var(--text-secondary);
    font-size: var(--text-sm);
    font-weight: var(--weight-medium);
    cursor: pointer;
    transition:
      background-color var(--motion-micro) var(--ease-out),
      color var(--motion-micro) var(--ease-out);
  }
  .chip:hover {
    background: var(--surface-hover);
    color: var(--text-primary);
  }
  .chip[aria-pressed='true'] {
    background: var(--accent-soft);
    box-shadow: inset 0 0 0 var(--border-w) color-mix(in oklab, var(--accent) 40%, transparent);
    color: var(--accent);
  }
  .chip:focus-visible,
  .row:focus-visible {
    outline: none;
    box-shadow: inset 0 0 0 var(--focus-w) var(--focus-ring);
  }
  .count {
    color: var(--text-tertiary);
    font-variant-numeric: tabular-nums;
    font-weight: var(--weight-regular);
  }
  .chip[aria-pressed='true'] .count {
    color: inherit;
  }
  .by-site {
    display: inline-flex;
    align-items: center;
    gap: var(--space-2);
    color: var(--text-secondary);
    font-size: var(--text-sm);
    cursor: pointer;
  }
  .by-site input {
    accent-color: var(--accent);
  }
  .kind {
    flex: none;
  }
  /* DL-010: why a held download waits (warning colour, wraps under the name). */
  .held-why {
    margin: 2px 0 0;
    color: var(--warning);
    font-size: var(--text-sm);
  }
  .sr {
    position: absolute;
    width: 1px;
    height: 1px;
    overflow: hidden;
    clip-path: inset(50%);
    white-space: nowrap;
  }
  @media (prefers-reduced-motion: reduce) {
    .chip {
      transition: none;
    }
  }
  @media (forced-colors: active) {
    .chip[aria-pressed='true'] {
      outline: 2px solid Highlight;
    }
  }
</style>
