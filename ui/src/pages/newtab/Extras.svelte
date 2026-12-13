<script lang="ts">
  // Optional new tab widgets in one lazy chunk (extras.ts mounts it at the end of the stage; never in private windows;
  // hidden in the Minimal, Focus, Zen and Cinema layouts by CSS). It reads the page's config itself (newtab.getConfig), again whenever the page
  // becomes visible, and takes the Customize switches at once (Customize.svelte sends a veyra:widgets window event):
  //  - Reading list (NTP-004, RL-001; on by default): the newest unread items with site, reading time and progress.
  //    A click opens the item in the reader (Ctrl/Cmd or middle click: a background tab); "Show all" opens the
  //    sidebar's reading list sheet (readinglist.showPanel). Hidden while nothing is unread. Reloaded when the page
  //    becomes visible or takes the focus (e.g. back from the sheet; the page's one event subscription stays with
  //    NewTab.svelte, whose chunk size is fixed).
  //  - Usage meters (MEM-008; off by default): Veyra's own CPU, memory and network, live while the page is visible.
  import { onMount } from 'svelte';
  import { call, parseConfig, type Config } from './api';
  import { itemMetaParts, itemTitle, parseList, sections, type ReadingItem } from '../../components/readinglist/model';
  import Meters from '../../components/meters/Meters.svelte';

  const SHOWN = 4;
  let widgets = $state.raw<Config['widgets'] | null>(null);
  let unread = $state.raw<ReadingItem[]>([]);
  let total = $state(0);
  const readingList = $derived(!!widgets?.readingList);
  const meters = $derived(!!widgets?.meters);

  async function loadConfig() {
    try {
      widgets = parseConfig(await call('newtab.getConfig')).widgets;
    } catch {
      /* Keep what is shown. */
    }
  }
  let listAt = 0;
  async function loadList() {
    listAt = Date.now();
    try {
      const all = sections(parseList(await call('readinglist.list')), '').unread;
      total = all.length;
      unread = all.slice(0, SHOWN);
    } catch {
      unread = [];
      total = 0;
    }
  }

  onMount(() => {
    void loadConfig();
    const onVisible = () => {
      if (document.visibilityState !== 'visible') return;
      void loadConfig();
      if (readingList) void loadList();
    };
    const onFocus = () => {
      if (readingList && Date.now() - listAt > 1000) void loadList();
    };
    const onSwitch = (e: Event) => {
      if (widgets) widgets = { ...widgets, ...(e as CustomEvent<Partial<Config['widgets']>>).detail };
    };
    document.addEventListener('visibilitychange', onVisible);
    addEventListener('focus', onFocus);
    addEventListener('veyra:widgets', onSwitch);
    return () => {
      document.removeEventListener('visibilitychange', onVisible);
      removeEventListener('focus', onFocus);
      removeEventListener('veyra:widgets', onSwitch);
    };
  });
  $effect(() => {
    if (readingList) void loadList();
  });

  function open(item: ReadingItem, e: MouseEvent) {
    if (e.button > 1) return;
    e.preventDefault();
    const background = e.button === 1 || e.ctrlKey || e.metaKey;
    void call('readinglist.open', { id: item.id, reader: true, disposition: background ? 'background' : 'current' }).catch(() => {});
  }
</script>

{#if readingList && unread.length}
  <section class="nt-extra" aria-labelledby="nt-rl-title" data-widget="readinglist">
    <div class="head">
      <h2 id="nt-rl-title">Reading list</h2>
      <button type="button" class="all" onclick={() => void call('readinglist.showPanel').catch(() => {})}>
        Show all{total > SHOWN ? ` (${total})` : ''}
      </button>
    </div>
    <ul>
      {#each unread as item (item.id)}
        <li>
          <a href={item.url} class="open" onclick={(e) => open(item, e)} onauxclick={(e) => open(item, e)} title={item.url}>
            <span class="title" dir="auto">{itemTitle(item)}</span>
            <span class="meta">{itemMetaParts(item).join(' · ')}</span>
            {#if item.permille > 0}
              <progress max="1000" value={item.permille} aria-label="Read so far"></progress>
            {/if}
          </a>
        </li>
      {/each}
    </ul>
  </section>
{/if}

{#if meters}
  <section class="nt-extra" aria-labelledby="nt-meters-title" data-widget="meters">
    <div class="head"><h2 id="nt-meters-title">Veyra right now</h2></div>
    <div class="meters"><Meters compact sample={() => call('meters.sample')} /></div>
  </section>
{/if}

<style>
  .nt-extra {
    width: min(616px, 100%);
  }
  /* The Minimal, Focus, Zen and Cinema layouts show no widgets (the others place them: layouts/). */
  :global(:is(.style-minimal, .style-pomodoro, .style-zen, .style-cinema)) > .nt-extra {
    display: none;
  }
  .head {
    display: flex;
    align-items: baseline;
    justify-content: space-between;
    padding: 0 var(--space-2);
  }
  h2 {
    margin: 0 0 var(--space-1);
    color: var(--ink-2, var(--text-secondary));
    font-size: var(--text-sm);
    font-weight: var(--weight-medium);
    text-shadow: var(--ink-shadow, none);
  }
  .all {
    border: 0;
    background: none;
    color: var(--ink-2, var(--text-secondary));
    font-size: var(--text-sm);
    cursor: pointer;
    text-shadow: var(--ink-shadow, none);
  }
  .all:hover {
    color: var(--ink, inherit);
    text-decoration: underline;
  }
  ul {
    display: grid;
    gap: 2px;
    margin: 0;
    padding: 0;
    list-style: none;
  }
  .open {
    position: relative;
    display: flex;
    align-items: center;
    gap: var(--space-3);
    min-height: var(--row-h);
    padding: 0 var(--space-2);
    border-radius: var(--radius-md);
    color: inherit;
    font-size: var(--text-md);
    text-decoration: none;
    text-shadow: var(--ink-shadow, none);
    transition: background-color var(--motion-micro) var(--ease-standard);
  }
  .open:hover,
  .open:focus-visible {
    background-color: var(--tile-hover, var(--surface-hover));
    transition-duration: var(--motion-instant);
  }
  .open:focus-visible {
    outline-offset: -2px;
  }
  .title {
    flex: 1;
    min-width: 0;
    overflow: hidden;
    white-space: nowrap;
    text-overflow: ellipsis;
  }
  .meta {
    flex: none;
    color: var(--ink-2, var(--text-secondary));
    font-size: var(--text-sm);
    font-variant-numeric: tabular-nums;
  }
  /* Reading progress: a hairline along the row's bottom edge. */
  progress {
    position: absolute;
    right: var(--space-2);
    bottom: 3px;
    left: var(--space-2);
    width: auto;
    height: 2px;
    border: 0;
    border-radius: 1px;
    appearance: none;
    background: color-mix(in srgb, currentColor 14%, transparent);
    color: inherit;
    overflow: hidden;
  }
  progress::-webkit-progress-bar {
    background: transparent;
  }
  progress::-webkit-progress-value {
    background: currentColor;
    opacity: 0.55;
  }
  .meters {
    padding: var(--space-1) var(--space-2) 0;
    text-shadow: var(--ink-shadow, none);
  }
</style>
