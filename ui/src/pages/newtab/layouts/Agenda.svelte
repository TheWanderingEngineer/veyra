<script lang="ts">
  // The Agenda layout (NTP-008): today in large type (weekday, date, week number and the time), the week as a strip,
  // then columns: the most visited sites (history.topSites, already on this device), the reading list (Extras.svelte,
  // when its widget is on) and a quick note (agenda.note, up to 400 characters with line breaks, saved as you type).
  // Today's focus and recently closed join when their widgets are on.
  import { onDestroy } from 'svelte';
  import { hostOf, label, monogram, tint } from '../api';
  import { dateLines, firstDayOfWeek, weekOf } from './model';
  import { liveNow } from './now.svelte';
  import type { LayoutProps } from './types';

  let { config, sites, onChange, onOpen, focus, closed, quote, intro }: LayoutProps = $props();

  const clock = liveNow();
  const firstDay = firstDayOfWeek();
  // The date lines change at midnight; the minute clock above renews them in time.
  const lines = $derived(dateLines(clock.now));
  const week = $derived(weekOf(clock.now, firstDay));
  const time = $derived(
    new Intl.DateTimeFormat(undefined, { hour: 'numeric', minute: '2-digit', hourCycle: config.clock24h ? 'h23' : 'h12' }).format(
      clock.now,
    ),
  );

  // The note: a local draft while typing (the saved value comes back cleaned, which must not move the caret), saved
  // 600 ms after the last key and when the field is left.
  let area: HTMLTextAreaElement | undefined = $state();
  let draft = $state('');
  let saveTimer = 0;
  $effect(() => {
    const saved = config.agenda.note;
    if (document.activeElement !== area) draft = saved;
  });
  function saveNote() {
    clearTimeout(saveTimer);
    if (draft !== config.agenda.note) onChange({ agenda: { note: draft.slice(0, 400) } });
  }
  function noteInput() {
    clearTimeout(saveTimer);
    saveTimer = window.setTimeout(saveNote, 600);
  }
  onDestroy(saveNote);

  function openSite(url: string, e: MouseEvent) {
    if (e.button > 1) return;
    e.preventDefault();
    onOpen(url, e.button === 1 || e.ctrlKey || e.metaKey);
  }
  const shownSites = $derived((sites ?? []).slice(0, 8));
</script>

<!-- A div, not a header: finish.css tints every page header (the toolbar finishes). -->
<div class="ag-head">
  <p class="ag-eyebrow"><span>Week {lines.week}</span><span aria-hidden="true">·</span><time>{time}</time></p>
  <h1 class="ag-day">{lines.weekday}</h1>
  <p class="ag-date">{lines.date}</p>
  {#if config.agenda.week}
    <ol class="ag-week" aria-label="This week">
      {#each week as d (d.key)}
        <li class:today={d.today} aria-current={d.today ? 'date' : undefined}>
          <span class="wd">{d.name}</span><span class="dn">{d.day}</span>
        </li>
      {/each}
    </ol>
  {/if}
</div>
{@render focus()}
{@render intro()}
{#if config.agenda.sites && shownSites.length}
  <section class="ag-col ag-sites" aria-labelledby="ag-sites-title">
    <h2 id="ag-sites-title">Most visited</h2>
    <ol>
      {#each shownSites as site (site.url)}
        <li>
          <a href={site.url} title={site.url} onclick={(e) => openSite(site.url, e)} onauxclick={(e) => openSite(site.url, e)}>
            <span class="chip mono-{tint(site.url)}" aria-hidden="true">{monogram(site.title, site.url)}</span>
            <span class="name" dir="auto">{label(site.title, site.url)}</span>
            <span class="host">{hostOf(site.url)}</span>
          </a>
        </li>
      {/each}
    </ol>
  </section>
{/if}
<section class="ag-col ag-note">
  <h2><label for="ag-note">Notes</label></h2>
  <textarea
    id="ag-note"
    bind:this={area}
    bind:value={draft}
    maxlength="400"
    rows="7"
    spellcheck="true"
    placeholder="A quick note for today…"
    oninput={noteInput}
    onblur={saveNote}
  ></textarea>
  <span class="count" aria-hidden="true">{draft.length}/400</span>
</section>
{@render closed()}
{@render quote()}

<style>
  :global(.page .stage.style-agenda) {
    display: grid;
    grid-template-columns: repeat(auto-fit, minmax(260px, 1fr));
    align-content: center;
    align-items: start;
    gap: var(--space-5);
    width: min(1120px, 100%);
    margin: 0 auto;
    padding: 9vh var(--space-6) 96px;
  }
  :global(.page .stage.style-agenda > :is(.ag-head, .focus, .quote)) {
    grid-column: 1 / -1;
  }
  :global(.page .stage.style-agenda > .focus) {
    justify-self: start;
    justify-items: start;
    text-align: start;
  }
  :global(.page .stage.style-agenda > .quote) {
    order: 9;
    justify-self: center;
    margin: var(--space-4) 0 0;
  }
  /* Columns: sites, then the reading list (mounted after this by the page), the note, recently closed. */
  :global(.page .stage.style-agenda > :is(.ag-col, .nt-extra, .recent)) {
    width: auto;
    margin: 0;
    padding: var(--space-4) var(--space-4) var(--space-3);
    border-radius: var(--radius-xl);
    background: var(--field-bg);
    box-shadow: inset 0 0 0 var(--border-w) var(--field-border);
    backdrop-filter: blur(18px) saturate(1.3);
  }
  :global(.page .stage.style-agenda > .nt-extra) {
    order: 2;
  }
  .ag-sites {
    order: 1;
  }
  .ag-note {
    order: 3;
  }
  :global(.page .stage.style-agenda > .recent) {
    order: 4;
  }

  .ag-head {
    display: grid;
    justify-items: start;
    gap: 2px;
    text-shadow: var(--ink-shadow, none);
  }
  .ag-eyebrow {
    display: flex;
    gap: var(--space-2);
    margin: 0;
    color: var(--ink-2);
    font-size: var(--text-md);
    font-weight: var(--weight-medium);
    font-variant-numeric: tabular-nums;
    letter-spacing: 0.02em;
  }
  .ag-day {
    margin: 0;
    font-size: clamp(56px, 8.5vw, 112px);
    font-weight: 200;
    font-feature-settings: var(--font-display-features);
    letter-spacing: -0.045em;
    line-height: 1;
  }
  .ag-date {
    margin: 0;
    color: var(--ink-2);
    font-size: clamp(22px, 2.6vw, 32px);
    font-weight: 300;
    letter-spacing: -0.01em;
  }
  .ag-week {
    display: flex;
    gap: var(--space-2);
    margin: var(--space-5) 0 0;
    padding: 0;
    list-style: none;
  }
  .ag-week li {
    display: grid;
    justify-items: center;
    gap: 2px;
    min-width: 46px;
    padding: 8px 6px;
    border-radius: var(--radius-lg);
    color: var(--ink-2);
    font-variant-numeric: tabular-nums;
  }
  .ag-week .wd {
    font-size: var(--text-xs);
    font-weight: var(--weight-medium);
    letter-spacing: 0.04em;
    text-transform: uppercase;
  }
  .ag-week .dn {
    color: var(--ink);
    font-size: var(--text-lg);
    font-weight: var(--weight-medium);
  }
  .ag-week .today {
    background: var(--ink);
    color: var(--ink-on, var(--bg));
    text-shadow: none;
  }
  .ag-week .today .dn {
    color: inherit;
  }

  h2 {
    margin: 0 0 var(--space-2);
    padding: 0 var(--space-1);
    color: var(--ink-2);
    font-size: var(--text-sm);
    font-weight: var(--weight-medium);
  }
  .ag-sites ol {
    display: grid;
    gap: 2px;
    margin: 0;
    padding: 0;
    list-style: none;
  }
  .ag-sites a {
    display: flex;
    align-items: center;
    gap: var(--space-3);
    min-height: 36px;
    padding: 0 var(--space-2);
    border-radius: var(--radius-md);
    color: inherit;
    font-size: var(--text-md);
    text-decoration: none;
    transition: background-color var(--t);
  }
  .ag-sites a:hover,
  .ag-sites a:focus-visible {
    background: var(--tile-hover);
  }
  .ag-sites a:focus-visible {
    outline: 2px solid var(--ring);
    outline-offset: -2px;
  }
  .chip {
    display: grid;
    flex: none;
    place-items: center;
    width: 22px;
    height: 22px;
    border-radius: 6px;
    font-size: 11px;
    font-weight: var(--weight-semibold);
  }
  .name {
    flex: 1;
    min-width: 0;
    overflow: hidden;
    white-space: nowrap;
    text-overflow: ellipsis;
  }
  .host {
    flex: none;
    max-width: 40%;
    overflow: hidden;
    color: var(--ink-2);
    font-size: var(--text-sm);
    white-space: nowrap;
    text-overflow: ellipsis;
  }
  .ag-note {
    position: relative;
    display: grid;
  }
  textarea {
    width: 100%;
    min-height: 168px;
    padding: var(--space-2);
    border: 0;
    border-radius: var(--radius-md);
    background: transparent;
    color: inherit;
    font: inherit;
    font-size: var(--text-md);
    line-height: 1.5;
    resize: vertical;
    transition: background-color var(--t);
  }
  textarea::placeholder {
    color: var(--ink-2);
  }
  textarea:hover {
    background: color-mix(in oklab, var(--tile-hover) 60%, transparent);
  }
  textarea:focus-visible {
    outline: 2px solid var(--ring);
    outline-offset: 0;
    background: var(--tile-hover);
  }
  .count {
    justify-self: end;
    color: var(--ink-2);
    font-size: var(--text-xs);
    font-variant-numeric: tabular-nums;
    opacity: 0;
    transition: opacity var(--t);
  }
  .ag-note:focus-within .count {
    opacity: 1;
  }
</style>
