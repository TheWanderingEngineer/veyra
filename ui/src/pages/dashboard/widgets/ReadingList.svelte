<script lang="ts">
  // Reading list (WRK-005, RL-001): the newest unread pages saved for later, opened in Reader in a new tab (Ctrl/Cmd
  // or the middle button: in the background); "All" opens the sidebar's reading list. Reloaded when the dashboard
  // becomes visible again or gets the focus, so it follows what you saved elsewhere.
  import { onMount } from 'svelte';
  import Head from './Head.svelte';
  import KIcon from '../KIcon.svelte';
  import { workspace } from '../../../lib/workspace';
  import { itemMetaParts, itemTitle, parseList, sections, type ReadingItem } from '../../../components/readinglist/model';
  import type { WidgetProps } from '../widgets';

  let { widget }: WidgetProps = $props();
  const count = $derived(typeof widget.cfg.count === 'number' ? widget.cfg.count : 6);
  let all = $state.raw<ReadingItem[] | null>(null);
  let failed = $state(false);
  const shown = $derived(all ? all.slice(0, count) : null);

  let at = 0;
  async function load() {
    at = Date.now();
    try {
      all = sections(parseList(await workspace.call('readinglist.list')), '').unread;
      failed = false;
    } catch {
      failed = all === null;
      all ??= [];
    }
  }
  onMount(() => {
    void load();
    const again = () => {
      if (document.visibilityState === 'visible' && Date.now() - at > 1000) void load();
    };
    document.addEventListener('visibilitychange', again);
    addEventListener('focus', again);
    return () => {
      document.removeEventListener('visibilitychange', again);
      removeEventListener('focus', again);
    };
  });

  function open(item: ReadingItem, e: MouseEvent) {
    if (e.button > 1) return;
    e.preventDefault();
    const background = e.button === 1 || e.ctrlKey || e.metaKey;
    void workspace.call('readinglist.open', { id: item.id, reader: true, disposition: background ? 'background' : 'tab' }).catch(() => {});
  }
  const showAll = () => void workspace.call('readinglist.showPanel').catch(() => {});
</script>

<Head title={widget.title || 'Reading list'} meta={all && all.length ? `${all.length} unread` : ''}>
  <button type="button" class="link-button all" onclick={showAll}>All</button>
</Head>
{#if !shown}
  <div class="skeleton" aria-hidden="true">{#each [0, 1, 2] as k (k)}<span></span>{/each}</div>
{:else if failed}
  <p class="empty">The reading list is not available.</p>
{:else if !shown.length}
  <div class="empty">
    <KIcon name="readinglist" size={20} />
    <p>Nothing unread. Save a page for later from the address bar or the page's menu.</p>
  </div>
{:else}
  <ul>
    {#each shown as item (item.id)}
      <li>
        <a href={item.url} onclick={(e) => open(item, e)} onauxclick={(e) => open(item, e)} title={itemTitle(item)}>
          <span class="t" dir={item.dir || 'auto'}>{itemTitle(item)}</span>
          <span class="m">{#each itemMetaParts(item) as p, i (i)}{#if i}<span aria-hidden="true"> · </span>{/if}<bdi>{p}</bdi>{/each}</span>
        </a>
      </li>
    {/each}
  </ul>
{/if}

<style>
  .all {
    order: 3;
    font-size: var(--text-xs);
  }
  ul {
    flex: 1;
    min-height: 0;
    margin: 4px 0 0;
    padding: 0 6px 8px;
    overflow-y: auto;
    list-style: none;
  }
  a {
    display: grid;
    gap: 1px;
    padding: 7px 10px;
    border-radius: var(--radius-md);
    color: inherit;
    text-decoration: none;
    transition: background-color var(--motion-micro) var(--ease-standard);
  }
  a:hover {
    background: var(--surface-hover);
  }
  .t {
    overflow: hidden;
    font-size: var(--text-md);
    white-space: nowrap;
    text-overflow: ellipsis;
  }
  .m {
    overflow: hidden;
    color: var(--text-tertiary);
    font-size: var(--text-xs);
    white-space: nowrap;
    text-overflow: ellipsis;
  }
  .empty {
    display: flex;
    flex: 1;
    flex-direction: column;
    align-items: center;
    justify-content: center;
    gap: 8px;
    margin: 0;
    padding: 12px 18px;
    color: var(--text-tertiary);
    text-align: center;
  }
  .empty p {
    max-width: 30ch;
    margin: 0;
    color: var(--text-secondary);
    font-size: var(--text-sm);
  }
  .skeleton {
    display: grid;
    gap: 16px;
    padding: 14px 16px;
  }
  .skeleton span {
    height: 14px;
    border-radius: 6px;
    background: var(--skeleton);
  }
</style>
