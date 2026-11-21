<script lang="ts">
  // Omnibox suggestion dropdown (OMN-003): a listbox owned by the address field (combobox). Rows never take
  // focus; the field keeps it and points at the selected row with aria-activedescendant.
  import Favicon from '../Favicon.svelte';
  import Icon from '../Icon.svelte';
  import { displayUrl, type Row } from './suggest';
  import { hostOf, hueBucket, monogram } from '../../lib/url';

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
</script>

<ul class="list" {id} role="listbox" aria-label="Suggestions">
  {#each rows as row, i (row.kind === 'tab' ? `t${row.tab.id}` : `h${row.url}`)}
    {@const url = row.kind === 'tab' ? row.tab.url : row.url}
    {@const title = (row.kind === 'tab' ? row.tab.title : row.title) || displayUrl(url)}
    <!-- Mouse only; keyboard selection goes through the field (combobox pattern). -->
    <!-- svelte-ignore a11y_click_events_have_key_events -->
    <li
      id="{id}-{i}"
      class="row"
      class:selected={i === selected}
      role="option"
      aria-selected={i === selected}
      onmousedown={(e) => e.preventDefault()}
      onclick={(e) => onpick(i, e.ctrlKey || e.metaKey || e.button === 1)}
      onmousemove={() => i !== selected && onhover(i)}
    >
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
    </li>
  {/each}
</ul>

<style>
  .list {
    margin: 0;
    padding: var(--space-1);
    list-style: none;
  }
  .row {
    display: flex;
    align-items: center;
    gap: var(--space-2);
    min-height: 38px;
    padding: var(--space-1) var(--space-2);
    border-radius: var(--radius-md);
  }
  .row:hover {
    background: var(--surface-hover);
  }
  .row.selected {
    background: var(--tab-active);
  }
  .letter {
    display: grid;
    place-items: center;
    flex: none;
    width: 16px;
    height: 16px;
    border-radius: var(--radius-sm);
    font-size: 10px;
    font-weight: var(--weight-semibold);
    line-height: 1;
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
  }
  .hint {
    display: none;
    flex: none;
    color: var(--text-secondary);
    font-size: var(--text-xs);
  }
  .row.selected .hint {
    display: block;
  }
</style>
