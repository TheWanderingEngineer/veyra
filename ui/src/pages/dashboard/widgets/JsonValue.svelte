<script lang="ts">
  // A value from a JSON address (WRK-005): any public JSON API (a follower count, a build status, a queue length,
  // a station's bikes) and a path into it ("data.items[0].price"). Numbers get the locale's grouping and an arrow
  // when they moved since the last check; the last value is kept with the dashboard.
  import { untrack } from 'svelte';
  import Head from './Head.svelte';
  import Setup from './Setup.svelte';
  import Problem from './Problem.svelte';
  import WIcon from '../WIcon.svelte';
  import { ago, every, fetchJson, FetchError, hostOf, isOnline } from '../live';
  import { direction, formatNumber, getPath, valueText } from '../extract';
  import type { WidgetProps } from '../widgets';

  let { widget, setCache, openSettings }: WidgetProps = $props();
  const c = $derived(widget.cfg);
  const url = $derived(typeof c.url === 'string' ? c.url : '');
  const path = $derived(typeof c.path === 'string' ? c.path : '');
  const key = $derived(`${url}\n${path}`);
  const minutes = $derived(typeof c.refreshMin === 'number' ? c.refreshMin : 10);
  const mine = $derived(widget.cache.key === key);
  const value = $derived(mine && typeof widget.cache.value === 'string' ? widget.cache.value : null);
  const prev = $derived(mine && typeof widget.cache.prev === 'string' ? widget.cache.prev : null);
  const title = $derived(widget.title || path || hostOf(url) || 'JSON value');

  let error = $state('');
  let offline = $state(false);
  let now = $state(Date.now());

  async function check() {
    now = Date.now();
    if (!url) return;
    if (!isOnline()) {
      offline = true;
      return;
    }
    offline = false;
    try {
      const { value: data, fetched } = await fetchJson(url);
      const v = path ? getPath(data, path) : data;
      if (v === undefined) throw new FetchError(415, `Nothing at “${path}” in that answer. Check the path in the settings.`);
      const text = valueText(v);
      error = '';
      const before = widget.cache.key === key && typeof widget.cache.value === 'string' ? widget.cache.value : null;
      setCache(before === text ? { checkedAt: fetched.fetchedMs } : { key, value: text, prev: before, checkedAt: fetched.fetchedMs });
    } catch (e) {
      error = e instanceof FetchError ? e.message : String(e);
      if (!isOnline()) offline = true;
    }
  }

  $effect(() => {
    void key;
    void minutes;
    return untrack(() => every(minutes * 60_000, check, widget.id));
  });

  const asNumber = $derived(value !== null && /^-?\d+(\.\d+)?(e[-+]?\d+)?$/i.test(value) ? Number(value) : null);
  const shown = $derived(
    value === null ? '' : asNumber !== null ? formatNumber(asNumber, typeof c.decimals === 'number' ? c.decimals : -1) : value,
  );
  const dir = $derived(asNumber !== null && prev !== null ? direction(prev, value!) : '');
  const long = $derived(shown.length > 14);
  const meta = $derived(offline ? 'Offline' : error && value !== null ? 'Could not update' : typeof widget.cache.checkedAt === 'number' ? ago(widget.cache.checkedAt as number, now) : '');
</script>

<Head {title} {meta} tone={error && value !== null ? 'warn' : ''} />
{#if !url}
  <Setup icon="json" text="One number or word from any JSON address: a count, a status, a price." action="Set address" onclick={openSettings} />
{:else}
  {#if value === null}
    {#if error || offline}
      <Problem text={error} {offline} onretry={check} />
    {:else}
      <div class="value skeleton" aria-hidden="true"><span></span></div>
    {/if}
  {:else}
    <div class="value" class:long title={value}>
      <output dir="auto">
        {#if c.prefix}<span class="fix">{c.prefix}</span>{/if}<span class="v">{shown}</span>{#if c.suffix}<span class="fix">{c.suffix}</span>{/if}
      </output>
      {#if dir}
        <span class="dir {dir}" aria-label={dir === 'up' ? `Up from ${prev}` : `Down from ${prev}`}><WIcon name={dir} size={16} /></span>
      {/if}
    </div>
  {/if}
{/if}

<style>
  .value {
    display: flex;
    flex: 1;
    align-items: center;
    gap: 8px;
    min-height: 0;
    padding: 4px 16px 14px;
  }
  /* The number stays on one line; a prefix or suffix that does not fit beside it goes to the next line. */
  output {
    display: flex;
    flex-wrap: wrap;
    align-items: baseline;
    column-gap: 0.15em;
    min-width: 0;
    overflow: hidden;
    font-size: clamp(22px, min(22cqh, 13cqw), 56px);
    font-weight: var(--weight-semibold);
    font-variant-numeric: tabular-nums;
    letter-spacing: -0.02em;
    line-height: 1.1;
  }
  .v {
    min-width: 0;
    overflow: hidden;
    white-space: nowrap;
    text-overflow: ellipsis;
  }
  .long output {
    display: -webkit-box;
    font-size: clamp(15px, min(11cqh, 7cqw), 26px);
    font-weight: var(--weight-medium);
    letter-spacing: 0;
    white-space: normal;
    -webkit-line-clamp: 3;
    line-clamp: 3;
    -webkit-box-orient: vertical;
  }
  .fix {
    color: var(--text-secondary);
    font-size: 0.6em;
    font-weight: var(--weight-medium);
  }
  .fix {
    letter-spacing: 0;
    white-space: nowrap;
  }
  .dir {
    display: grid;
    flex: none;
    place-items: center;
    width: 26px;
    height: 26px;
    border-radius: 50%;
  }
  .dir.up {
    background: color-mix(in oklab, var(--success, #2e9e5b) 14%, transparent);
    color: var(--success, #2e9e5b);
  }
  .dir.down {
    background: color-mix(in oklab, var(--danger, #d9443a) 14%, transparent);
    color: var(--danger, #d9443a);
  }
  .skeleton span {
    width: 45%;
    height: 34px;
    border-radius: 8px;
    background: var(--skeleton);
  }
</style>
