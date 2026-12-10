<script lang="ts">
  // Crypto prices (WRK-005): Coinbase's public spot price per coin (no key, no account), every few minutes while the
  // dashboard is visible. Display only: Veyra never trades, connects wallets or exchanges. The small line is the
  // prices this widget itself saw (the last 48 checks, kept with the dashboard), not a market chart.
  import { untrack } from 'svelte';
  import Head from './Head.svelte';
  import Setup from './Setup.svelte';
  import Problem from './Problem.svelte';
  import { ago, every, fetchJson, FetchError, isOnline } from '../live';
  import { parseSpot, spotUrl } from '../services';
  import type { WidgetProps } from '../widgets';

  type Seen = { p: number[]; t: number };
  let { widget, setCache, openSettings }: WidgetProps = $props();
  const c = $derived(widget.cfg);
  const coins = $derived(Array.isArray(c.coins) ? (c.coins as string[]) : []);
  const fiat = $derived(typeof c.fiat === 'string' ? c.fiat : 'USD');
  // Plain values for the refresh effect: it restarts only when they change.
  const coinKey = $derived(coins.join());
  const minutes = $derived(typeof c.refreshMin === 'number' ? c.refreshMin : 5);
  const mine = $derived(widget.cache.fiat === fiat && typeof widget.cache.seen === 'object' && widget.cache.seen !== null);
  const seen = $derived(mine ? (widget.cache.seen as Record<string, Seen>) : {});
  const title = $derived(widget.title || 'Crypto');
  const KEEP = 48;

  let error = $state('');
  let offline = $state(false);
  let now = $state(Date.now());

  async function load() {
    now = Date.now();
    if (!coins.length) return;
    if (!isOnline()) {
      offline = true;
      return;
    }
    offline = false;
    const results = await Promise.allSettled(coins.map((coin) => fetchJson(spotUrl(coin, fiat))));
    const before = widget.cache.fiat === fiat && typeof widget.cache.seen === 'object' && widget.cache.seen ? (widget.cache.seen as Record<string, Seen>) : {};
    const next: Record<string, Seen> = {};
    let checkedAt = 0;
    let failed = '';
    coins.forEach((coin, i) => {
      const r = results[i]!;
      const old = before[coin];
      if (r.status === 'fulfilled') {
        const price = parseSpot(r.value.value);
        if (Number.isFinite(price)) {
          // A reused answer (the browser's minute) is not a new point.
          const fresh = !old || r.value.fetched.fetchedMs > old.t;
          next[coin] = fresh ? { p: [...(old?.p ?? []), price].slice(-KEEP), t: r.value.fetched.fetchedMs } : old;
          checkedAt = Math.max(checkedAt, r.value.fetched.fetchedMs);
          return;
        }
        failed ||= `No ${fiat} price for ${coin}.`;
      } else {
        failed ||= r.reason instanceof FetchError ? r.reason.message : String(r.reason);
      }
      if (old) next[coin] = old;
    });
    error = failed;
    if (!isOnline()) offline = true;
    if (checkedAt) setCache({ fiat, seen: next, checkedAt });
  }

  $effect(() => {
    void coinKey;
    void fiat;
    void minutes;
    return untrack(() => every(minutes * 60_000, load, widget.id));
  });

  const price = (n: number) => {
    try {
      return new Intl.NumberFormat(undefined, {
        style: 'currency',
        currency: fiat,
        currencyDisplay: 'narrowSymbol',
        ...(n >= 1 ? { minimumFractionDigits: 2, maximumFractionDigits: 2 } : { maximumSignificantDigits: 4 }),
      }).format(n);
    } catch {
      return n.toFixed(2);
    }
  };
  const W = 64;
  const H = 22;
  function line(p: number[]): string {
    if (p.length < 2) return '';
    const lo = Math.min(...p);
    const hi = Math.max(...p);
    const span = hi - lo || 1;
    return p.map((v, i) => `${((i / (p.length - 1)) * W).toFixed(1)},${(H - 2 - ((v - lo) / span) * (H - 4)).toFixed(1)}`).join(' ');
  }
  function change(p: number[]): number {
    return p.length >= 2 && p[0] ? (p[p.length - 1]! - p[0]) / p[0] : NaN;
  }
  const pctFmt = new Intl.NumberFormat(undefined, { style: 'percent', maximumFractionDigits: 2, signDisplay: 'exceptZero' });
  const rows = $derived(coins.map((coin) => ({ coin, s: seen[coin] })));
  const any = $derived(rows.some((r) => r.s));
  const meta = $derived(offline ? 'Offline' : error && any ? 'Could not update' : typeof widget.cache.checkedAt === 'number' && mine ? ago(widget.cache.checkedAt as number, now) : '');
</script>

<Head {title} {meta} tone={error && any ? 'warn' : ''} />
{#if !coins.length}
  <Setup icon="crypto" text="Spot prices of the coins you choose (display only)." action="Choose coins" onclick={openSettings} />
{:else if !any}
  {#if error || offline}
    <Problem text={error} {offline} onretry={load} />
  {:else}
    <div class="skeleton" aria-hidden="true">{#each coins.slice(0, 3) as k (k)}<span></span>{/each}</div>
  {/if}
{:else}
  <ul>
    {#each rows as { coin, s } (coin)}
      {@const ch = s ? change(s.p) : NaN}
      <li>
        <span class="coin">{coin}</span>
        {#if s && s.p.length >= 2}
          <svg class="spark" class:up={ch > 0} class:down={ch < 0} viewBox="0 0 {W} {H}" width={W} height={H} aria-hidden="true">
            <polyline points={line(s.p)} fill="none" stroke="currentColor" stroke-width="1.5" stroke-linejoin="round" stroke-linecap="round" />
          </svg>
        {:else}
          <span class="spark"></span>
        {/if}
        <span class="right">
          <span class="price">{s ? price(s.p[s.p.length - 1]!) : '–'}</span>
          {#if Number.isFinite(ch) && ch !== 0}<span class="ch" class:up={ch > 0} class:down={ch < 0} title="Since this widget's first check of the line">{pctFmt.format(ch)}</span>{/if}
        </span>
      </li>
    {/each}
  </ul>
{/if}

<style>
  ul {
    flex: 1;
    min-height: 0;
    margin: 4px 0 0;
    padding: 0 14px 10px;
    overflow-y: auto;
    list-style: none;
  }
  li {
    display: flex;
    align-items: center;
    gap: 12px;
    min-height: 40px;
    border-top: var(--border-w) solid var(--border);
  }
  li:first-child {
    border-top: 0;
  }
  .coin {
    flex: none;
    width: 4.2em;
    font-size: var(--text-sm);
    font-weight: var(--weight-semibold);
    letter-spacing: 0.03em;
  }
  .spark {
    flex: 1;
    min-width: 0;
    max-width: 96px;
    height: 22px;
    color: var(--text-tertiary);
  }
  .spark.up,
  .ch.up {
    color: var(--success);
  }
  .spark.down,
  .ch.down {
    color: var(--danger);
  }
  .right {
    display: grid;
    justify-items: end;
    margin-inline-start: auto;
    font-variant-numeric: tabular-nums;
  }
  .price {
    font-size: var(--text-md);
    font-weight: var(--weight-medium);
  }
  .ch {
    font-size: var(--text-xs);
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
