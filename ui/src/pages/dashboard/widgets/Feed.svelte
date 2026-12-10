<script lang="ts">
  // News feed (WRK-005): the latest items of an RSS / Atom / JSON feed, or of a site whose feed is found in its page
  // (<link rel="alternate">, remembered as feedUrl). Items new since you last looked carry a dot; a click opens the
  // item in a new tab (Ctrl/Cmd or the middle button: in the background). Pictures are optional (each one is fetched
  // by the browser from its site). The items last shown are kept with the dashboard, so it paints at once.
  import { untrack } from 'svelte';
  import Head from './Head.svelte';
  import Setup from './Setup.svelte';
  import Problem from './Problem.svelte';
  import { ago, every, fetchWeb, FetchError, hostOf, isOnline, openUrl } from '../live';
  import { discoverFeeds, parseFeed } from '../feed';
  import type { WidgetProps } from '../widgets';

  type Item = { t: string; l: string; d: number; i: string };
  let { widget, update, setCache, openSettings }: WidgetProps = $props();
  const c = $derived(widget.cfg);
  const url = $derived(typeof c.url === 'string' ? c.url : '');
  const feedUrl = $derived(typeof c.feedUrl === 'string' && c.feedUrl ? c.feedUrl : url);
  const minutes = $derived(typeof c.refreshMin === 'number' ? c.refreshMin : 30);
  const count = $derived(typeof c.count === 'number' ? c.count : 6);
  const cached = $derived(widget.cache.src === url && Array.isArray(widget.cache.items) ? (widget.cache.items as Item[]) : null);
  const items = $derived(cached ? cached.slice(0, count) : null);
  const seenTop = $derived(typeof widget.cache.seen === 'string' ? widget.cache.seen : '');
  const title = $derived(widget.title || (typeof widget.cache.title === 'string' && widget.cache.src === url ? widget.cache.title : '') || hostOf(url) || 'Feed');

  let error = $state('');
  let offline = $state(false);
  let now = $state(Date.now());
  let pictures = $state.raw<Record<string, string>>({});

  async function load() {
    now = Date.now();
    if (!url) return;
    if (!isOnline()) {
      offline = true;
      return;
    }
    offline = false;
    try {
      let f = await fetchWeb(feedUrl, 'feed');
      let feed = parseFeed(f.body, f.url);
      if (!feed && /^\s*</.test(f.body)) {
        // A web page: its own feed.
        const found = discoverFeeds(f.body, f.url)[0];
        if (!found) throw new FetchError(415, 'No feed found on that page. Try the address of its RSS or Atom feed.');
        update({ feedUrl: found.url }, false);
        f = await fetchWeb(found.url, 'feed');
        feed = parseFeed(f.body, f.url);
      }
      if (!feed) throw new FetchError(415, 'That address is not a feed.');
      error = '';
      const list: Item[] = feed.items
        .filter((i) => i.title && i.link)
        .slice(0, 20)
        .map((i) => ({ t: i.title, l: i.link, d: i.date, i: i.image }));
      setCache({ src: url, title: feed.title, items: list, checkedAt: f.fetchedMs, ...(widget.cache.src !== url ? { seen: list[0]?.l ?? '' } : {}) });
    } catch (e) {
      error = e instanceof FetchError ? e.message : String(e);
      if (!isOnline()) offline = true;
    }
  }

  $effect(() => {
    void feedUrl;
    void minutes;
    return untrack(() => every(minutes * 60_000, load, widget.id));
  });

  // Items above the one you last saw are new; looking at the widget (the page visible) marks them seen after a while.
  const newOnes = $derived.by(() => {
    if (!items || !seenTop) return new Set<string>();
    const at = items.findIndex((i) => i.l === seenTop);
    return new Set((at < 0 ? [] : items.slice(0, at)).map((i) => i.l));
  });
  $effect(() => {
    if (!items?.length || items[0]!.l === seenTop) return;
    const top = items[0]!.l;
    const mark = () => document.visibilityState === 'visible' && setCache({ seen: top });
    const t = setTimeout(mark, 8000);
    return () => clearTimeout(t);
  });

  // Pictures, when asked for: fetched by the browser as data: URLs, kept in memory only.
  $effect(() => {
    if (!c.images || !items) return;
    let live = true;
    const want = items.filter((i) => i.i && !(i.i in pictures)).slice(0, 12);
    for (const i of want) {
      fetchWeb(i.i, 'image')
        .then((f) => live && (pictures = { ...pictures, [i.i]: f.body }))
        .catch(() => live && (pictures = { ...pictures, [i.i]: '' }));
    }
    return () => (live = false);
  });

  function open(i: Item, e: MouseEvent) {
    if (e.button > 1) return;
    e.preventDefault();
    openUrl(i.l, e);
  }
  const meta = $derived(offline ? 'Offline' : error && items ? 'Could not update' : typeof widget.cache.checkedAt === 'number' ? ago(widget.cache.checkedAt as number, now) : '');
</script>

{#if !url}
  <Setup icon="feed" text="Headlines from a site, a blog, a subreddit or a YouTube channel." action="Choose a source" onclick={openSettings} />
{:else}
  <Head {title} {meta} tone={error && items ? 'warn' : ''} />
  {#if !items}
    {#if error || offline}
      <Problem text={error} {offline} onretry={load} />
    {:else}
      <div class="skeleton" aria-hidden="true">{#each [0, 1, 2, 3] as k (k)}<span></span>{/each}</div>
    {/if}
  {:else if !items.length}
    <p class="empty">Nothing in this feed yet.</p>
  {:else}
    <ul class="items" class:pics={!!c.images}>
      {#each items as i (i.l)}
        <li>
          <a href={i.l} onclick={(e) => open(i, e)} onauxclick={(e) => open(i, e)} title={i.t}>
            <span class="text">
              <span class="t" dir="auto">{#if newOnes.has(i.l)}<span class="dot" aria-label="New"></span>{/if}{i.t}</span>
              <span class="m">{hostOf(i.l)}{i.d ? ` · ${ago(i.d, now)}` : ''}</span>
            </span>
            {#if c.images && i.i}
              {#if pictures[i.i]}<img src={pictures[i.i]} alt="" />{:else if pictures[i.i] !== ''}<span class="ph" aria-hidden="true"></span>{/if}
            {/if}
          </a>
        </li>
      {/each}
    </ul>
  {/if}
{/if}

<style>
  .items {
    flex: 1;
    min-height: 0;
    margin: 4px 0 0;
    padding: 0 6px 8px;
    overflow-y: auto;
    list-style: none;
  }
  a {
    display: flex;
    align-items: center;
    gap: 10px;
    padding: 7px 10px;
    border-radius: var(--radius-md);
    color: inherit;
    text-decoration: none;
    transition: background-color var(--motion-micro) var(--ease-standard);
  }
  a:hover {
    background: var(--surface-hover);
  }
  .text {
    display: grid;
    flex: 1;
    gap: 1px;
    min-width: 0;
  }
  .t {
    display: -webkit-box;
    overflow: hidden;
    font-size: var(--text-md);
    line-height: 1.35;
    -webkit-line-clamp: 2;
    line-clamp: 2;
    -webkit-box-orient: vertical;
  }
  .dot {
    display: inline-block;
    width: 7px;
    height: 7px;
    margin-inline-end: 6px;
    border-radius: 50%;
    background: var(--accent);
    vertical-align: 1px;
  }
  .m {
    overflow: hidden;
    color: var(--text-tertiary);
    font-size: var(--text-xs);
    white-space: nowrap;
    text-overflow: ellipsis;
  }
  img,
  .ph {
    flex: none;
    width: 64px;
    height: 44px;
    border-radius: 8px;
    object-fit: cover;
  }
  .ph {
    background: var(--skeleton);
  }
  .empty {
    margin: auto;
    color: var(--text-secondary);
    font-size: var(--text-sm);
  }
  .skeleton {
    display: grid;
    gap: 14px;
    padding: 14px 16px;
  }
  .skeleton span {
    height: 12px;
    border-radius: 6px;
    background: var(--skeleton);
  }
  .skeleton span:nth-child(even) {
    width: 65%;
  }
</style>
