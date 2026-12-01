<script module lang="ts">
  // The lazy chunk also carries the omnibox helpers the field needs only after the first focus: search keywords
  // (OMN-006), remote search suggestions (OMN-003/007, fetched by the browser process: docs/bridge/search.md) and
  // quick answers (OMN-010). Keeping them here keeps the always-loaded sidebar bundle small (PERF-013).
  import { call, ui } from '../../lib/store.svelte';
  import { keywordFor, parseKeywords, parseRemote, quickAnswer, type Keyword } from './local';
  import type { Row } from './suggest';

  export { quickAnswer };

  let keywords: Keyword[] = [];

  /** Reloads the keyword list (engines and bookmarks); called on every focus of the field. */
  export async function loadKeywords(): Promise<void> {
    try {
      keywords = ui.mock
        ? [
            { keyword: 'yt', name: 'YouTube' },
            { keyword: 'w', name: 'Wikipedia' },
            { keyword: 'gh', name: 'GitHub' },
          ]
        : parseKeywords(await call('search.keywords'));
    } catch (err) {
      console.warn('[veyra] search.keywords failed', err);
    }
  }

  /** The search keyword |text| is exactly, or null. */
  export const findKeyword = (text: string): Keyword | null => keywordFor(text, keywords);

  /** Rows shown above the local suggestions: "Search YouTube" when |text| is a keyword, and a quick answer. */
  export function localRows(text: string): Row[] {
    const out: Row[] = [];
    const k = findKeyword(text);
    if (k) out.push({ kind: 'keyword', ...k });
    const answer = quickAnswer(text);
    if (answer) out.push({ kind: 'answer', answer });
    return out;
  }

  /**
   * What a picked search suggestion |s| sends: "yt <s>" in keyword mode or when |typed| started with a keyword
   * ("yt cats": the suggestions came from YouTube), else a forced default-engine search for <s>.
   */
  export function suggestionTarget(typed: string, s: string, chipKeyword?: string): { text: string; search: boolean } {
    const words = typed.trim().split(/\s+/);
    const k = chipKeyword ?? (words.length > 1 ? findKeyword(words[0]!)?.keyword : undefined);
    return k ? { text: `${k} ${s}`, search: false } : { text: s, search: true };
  }

  /** |rows| plus the remote suggestions they do not already show, appended (rows never move, OMN-004). */
  export function withRemote(rows: Row[], items: string[]): Row[] {
    const have = new Set(rows.map((r) => (r.kind === 'search' ? r.text.toLowerCase() : '')));
    return [...rows, ...items.filter((s) => !have.has(s.toLowerCase())).map((text): Row => ({ kind: 'search', text }))];
  }

  /**
   * Remote suggestions for |text| (in keyword mode from that engine). The browser process decides whether anything
   * is sent (settings, private windows, URL-like text) and debounces; an empty list is the normal "nothing" answer.
   */
  export async function fetchRemote(text: string, keyword?: string): Promise<string[]> {
    if (ui.mock) return text.length > 1 ? [`${text} news`, `${text} meaning`] : [];
    try {
      return parseRemote(await call('search.suggest', keyword ? { text, keyword } : { text }));
    } catch {
      return [];
    }
  }
</script>

<script lang="ts">
  // Omnibox suggestion dropdown (OMN-003): a listbox owned by the address field (combobox). Rows never take
  // focus; the field keeps it and points at the selected row with aria-activedescendant.
  import { onMount } from 'svelte';
  import Favicon from '../Favicon.svelte';
  import Icon from '../Icon.svelte';
  import { displayUrl } from './suggest';
  import { dismissible } from '../../lib/dismiss';
  import { hostOf, hueBucket, monogram } from '../../lib/url';

  // Shown only while the address field has the focus: a press outside the sidebar (lib/dismiss.ts) takes it away,
  // as the page getting the focus would in a single-document browser (the list closes, the edits stay).
  onMount(() => dismissible(() => (document.activeElement as HTMLElement | null)?.blur()));

  let {
    rows,
    selected,
    id,
    onpick,
    onhover,
  }: {
    rows: Row[];
    selected: number;
    id: string;
    onpick: (index: number, newTab: boolean) => void;
    onhover: (index: number) => void;
  } = $props();

  const key = (row: Row): string =>
    row.kind === 'tab'
      ? `t${row.tab.id}`
      : row.kind === 'history'
        ? `h${row.url}`
        : row.kind === 'search'
          ? `s${row.text}`
          : row.kind === 'keyword'
            ? `k${row.keyword}`
            : 'a';
</script>

<ul class="list" {id} role="listbox" aria-label="Suggestions">
  {#each rows as row, i (key(row))}
    <!-- Mouse only; keyboard selection goes through the field (combobox pattern). -->
    <!-- svelte-ignore a11y_click_events_have_key_events -->
    <li
      id="{id}-{i}"
      class="row"
      class:selected={i === selected}
      role="option"
      aria-selected={i === selected}
      data-kind={row.kind}
      onmousedown={(e) => e.preventDefault()}
      onclick={(e) => onpick(i, e.ctrlKey || e.metaKey || e.button === 1)}
      onmousemove={() => i !== selected && onhover(i)}
    >
      {#if row.kind === 'tab' || row.kind === 'history'}
        {@const url = row.kind === 'tab' ? row.tab.url : row.url}
        {@const title = (row.kind === 'tab' ? row.tab.title : row.title) || displayUrl(url)}
        {#if row.kind === 'tab'}
          <Favicon tab={row.tab} />
        {:else}
          <span class="letter mono-{hueBucket(hostOf(url) || title)}" aria-hidden="true">{monogram(url, title)}</span>
        {/if}
        <span class="text">
          <span class="title">{title}</span>
          <span class="sub">
            {#if row.kind === 'tab'}<span class="switch"><Icon name="forward" size={11} /> Switch to tab</span>{/if}
            <span class="url">{displayUrl(url)}</span>
          </span>
        </span>
        {#if row.kind === 'history'}
          <span class="hint" aria-hidden="true" title="Shift+Delete removes it from history">⇧Del</span>
        {/if}
      {:else if row.kind === 'search'}
        <span class="glyph" aria-hidden="true"><Icon name="search" size={14} /></span>
        <span class="text"><span class="title">{row.text}</span></span>
      {:else if row.kind === 'keyword'}
        <span class="glyph" aria-hidden="true"><Icon name="search" size={14} /></span>
        <span class="text"><span class="title">Search {row.name}</span></span>
        <span class="key" aria-label="press Tab">Tab</span>
      {:else}
        <span class="glyph answer" aria-hidden="true">=</span>
        <span class="text"><span class="title">{row.answer}</span><span class="sub">Quick answer, computed on this device</span></span>
      {/if}
    </li>
  {/each}
</ul>

<style>
  /* Rows in the sidebar's language (docs/design/REDESIGN.md): 7 px corners inside the dropdown's 10 px sheet (4 px
     padding), icon, title and a secondary line. The selected row (keyboard or pointer) gets the wash, a thin accent
     bar like the active tab's marker, and its glyph in the accent; key hints are key caps. */
  .list {
    margin: 0;
    padding: var(--space-1);
    list-style: none;
  }
  .row {
    position: relative;
    display: flex;
    align-items: center;
    gap: 10px;
    min-height: 36px;
    padding: 3px var(--space-2) 3px 10px;
    border-radius: var(--radius-md);
    transition: background-color var(--motion-micro) var(--ease-standard);
  }
  .row[data-kind='search'],
  .row[data-kind='keyword'] {
    min-height: 32px;
  }
  .row.selected {
    background: var(--surface-hover);
    transition-duration: var(--motion-instant);
  }
  .row:active {
    background: var(--surface-pressed);
  }
  .row::before {
    content: '';
    position: absolute;
    top: 50%;
    left: 3px;
    width: 2px;
    height: 14px;
    border-radius: 1px;
    background: var(--accent);
    opacity: 0;
    scale: 1 0.4;
    translate: 0 -50%;
    transition:
      opacity var(--motion-micro) var(--ease-standard),
      scale var(--motion-standard) var(--ease-spring);
  }
  .row.selected::before {
    opacity: 1;
    scale: 1;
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
    line-height: 1;
  }
  .glyph {
    display: grid;
    place-items: center;
    flex: none;
    width: 16px;
    color: var(--text-secondary);
    transition: color var(--motion-micro) var(--ease-standard);
  }
  .selected .glyph {
    color: var(--accent);
  }
  .glyph.answer {
    font-weight: var(--weight-semibold);
  }
  .mono-0 { background: var(--mono-0-bg); color: var(--mono-0-fg); }
  .mono-1 { background: var(--mono-1-bg); color: var(--mono-1-fg); }
  .mono-2 { background: var(--mono-2-bg); color: var(--mono-2-fg); }
  .mono-3 { background: var(--mono-3-bg); color: var(--mono-3-fg); }
  .mono-4 { background: var(--mono-4-bg); color: var(--mono-4-fg); }
  .mono-5 { background: var(--mono-5-bg); color: var(--mono-5-fg); }
  .text {
    display: flex;
    flex: 1;
    flex-direction: column;
    min-width: 0;
    line-height: 1.25;
  }
  .title,
  .url {
    overflow: hidden;
    text-overflow: ellipsis;
    white-space: nowrap;
  }
  .sub {
    display: flex;
    gap: var(--space-1);
    min-width: 0;
    color: var(--text-secondary);
    font-size: var(--text-xs);
  }
  .switch {
    display: inline-flex;
    flex: none;
    align-items: center;
    gap: 2px;
    color: var(--accent);
    font-weight: var(--weight-medium);
  }
  .switch + .url::before {
    content: '·';
    margin-right: var(--space-1);
    color: var(--text-tertiary);
  }
  .hint,
  .key {
    flex: none;
    min-width: 20px;
    height: 18px;
    padding: 0 5px;
    border-radius: var(--radius-sm);
    background: color-mix(in oklab, var(--text-primary) 4%, transparent);
    box-shadow:
      inset 0 0 0 var(--border-w) var(--border),
      inset 0 -1px 0 var(--border);
    color: var(--text-secondary);
    font-size: var(--text-2xs);
    font-weight: var(--weight-medium);
    font-variant-numeric: tabular-nums;
    line-height: 18px;
    text-align: center;
  }
  .hint {
    display: none;
  }
  .row.selected .hint {
    display: block;
  }
  @media (forced-colors: active) {
    .row.selected {
      outline: 2px solid Highlight;
      outline-offset: -2px;
    }
  }
</style>