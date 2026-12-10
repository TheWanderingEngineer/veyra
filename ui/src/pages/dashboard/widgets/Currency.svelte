<script lang="ts">
  // Currency (WRK-005): what an amount of one currency is worth in others, at the European Central Bank's daily
  // reference rates (Frankfurter; updated once a working day, around 16:00 CET). Display only: no trading, no
  // accounts. Type an amount right in the card. The rates last shown are kept with the dashboard.
  import { untrack } from 'svelte';
  import Head from './Head.svelte';
  import Problem from './Problem.svelte';
  import Setup from './Setup.svelte';
  import { every, fetchJson, FetchError, isOnline } from '../live';
  import { parseRates, ratesUrl } from '../services';
  import type { WidgetProps } from '../widgets';

  let { widget, editing, update, setCache, openSettings }: WidgetProps = $props();
  const c = $derived(widget.cfg);
  const base = $derived(typeof c.base === 'string' ? c.base : 'USD');
  const targets = $derived(Array.isArray(c.targets) ? (c.targets as string[]) : []);
  const src = $derived(targets.length ? ratesUrl(base, targets) : '');
  const data = $derived(widget.cache.src === src ? parseRates(widget.cache.data) : null);
  const title = $derived(widget.title || 'Currency');

  let error = $state('');
  let offline = $state(false);
  // The amount typed in the card (kept; the settings have it too).
  let typed = $state('1');
  let input = $state<HTMLInputElement>();
  $effect(() => {
    const a = String(c.amount ?? 1);
    untrack(() => {
      if (!input || document.activeElement !== input) typed = a;
    });
  });
  const amount = $derived.by(() => {
    const n = Number(typed.replace(/[\s  ']/g, '').replace(',', '.'));
    return Number.isFinite(n) && n >= 0 ? n : 1;
  });

  async function load() {
    if (!src) return;
    if (!isOnline()) {
      offline = true;
      return;
    }
    offline = false;
    try {
      const { value, fetched } = await fetchJson(src);
      if (!parseRates(value)) throw new FetchError(502, 'The rates service sent an answer this widget does not understand.');
      error = '';
      setCache({ src, data: value, checkedAt: fetched.fetchedMs });
    } catch (e) {
      error = e instanceof FetchError ? e.message : String(e);
      if (!isOnline()) offline = true;
    }
  }

  $effect(() => {
    void src;
    // The rates change once a working day: every 2 hours is plenty.
    return untrack(() => every(2 * 3600_000, load, widget.id));
  });

  let names: Intl.DisplayNames | null = null;
  try {
    names = new Intl.DisplayNames(undefined, { type: 'currency' });
  } catch {
    names = null;
  }
  const nameOf = (code: string) => names?.of(code) ?? code;
  const money = (n: number, code: string) => {
    try {
      return new Intl.NumberFormat(undefined, { style: 'currency', currency: code, currencyDisplay: 'narrowSymbol', maximumFractionDigits: n >= 100 ? 2 : 4, minimumFractionDigits: 2 }).format(n);
    } catch {
      return `${n.toFixed(2)} ${code}`;
    }
  };
  const dateText = $derived(
    data?.date ? new Intl.DateTimeFormat(undefined, { day: 'numeric', month: 'short', timeZone: 'UTC' }).format(new Date(`${data.date}T12:00:00Z`)) : '',
  );
  const meta = $derived(offline ? 'Offline' : error && data ? 'Could not update' : dateText ? `ECB · ${dateText}` : '');

  function commit() {
    if (amount !== c.amount) update({ amount }, false);
  }
</script>

<Head {title} {meta} tone={error && data ? 'warn' : ''} />
{#if !targets.length}
  <Setup icon="currency" text="Choose the currencies to show." action="Choose currencies" onclick={openSettings} />
{:else if !data}
  {#if error || offline}
    <Problem text={error} {offline} onretry={load} />
  {:else}
    <div class="skeleton" aria-hidden="true">{#each targets.slice(0, 3) as t (t)}<span></span>{/each}</div>
  {/if}
{:else}
  <div class="body">
    <label class="from">
      <input
        class="amount"
        inputmode="decimal"
        aria-label="Amount in {nameOf(base)}"
        bind:this={input}
        bind:value={typed}
        onchange={commit}
        onblur={commit}
        disabled={editing}
      />
      <span class="code" title={nameOf(base)}>{base}</span>
    </label>
    <ul>
      {#each targets as t (t)}
        {@const rate = data.rates[t]}
        <li title={rate ? `1 ${base} = ${rate} ${t}` : ''}>
          <span class="name"><span class="code">{t}</span><span class="long">{nameOf(t)}</span></span>
          <span class="val">{rate ? money(amount * rate, t) : '–'}</span>
        </li>
      {/each}
    </ul>
  </div>
{/if}

<style>
  .body {
    display: flex;
    flex: 1;
    flex-direction: column;
    gap: 6px;
    min-height: 0;
    padding: 6px 10px 10px;
  }
  .from {
    display: flex;
    align-items: center;
    gap: 8px;
    padding: 2px 6px;
  }
  .amount {
    flex: 1;
    min-width: 0;
    padding: 2px 6px;
    margin-inline-start: -6px;
    border: 0;
    border-radius: var(--radius-md);
    outline: none;
    background: transparent;
    color: var(--text-primary);
    font: inherit;
    font-size: clamp(20px, 13cqh, 30px);
    font-weight: var(--weight-semibold);
    font-variant-numeric: tabular-nums;
    transition: background-color var(--motion-micro) var(--ease-standard);
  }
  .amount:hover,
  .amount:focus-visible {
    background: var(--surface-hover);
  }
  .code {
    color: var(--text-secondary);
    font-size: var(--text-sm);
    font-weight: var(--weight-semibold);
    letter-spacing: 0.04em;
  }
  ul {
    flex: 1;
    min-height: 0;
    margin: 0;
    padding: 0;
    overflow-y: auto;
    list-style: none;
  }
  li {
    display: flex;
    align-items: baseline;
    gap: 10px;
    padding: 6px;
    border-top: var(--border-w) solid var(--border);
  }
  .name {
    display: flex;
    flex: 1;
    align-items: baseline;
    gap: 8px;
    min-width: 0;
  }
  .long {
    overflow: hidden;
    color: var(--text-tertiary);
    font-size: var(--text-xs);
    white-space: nowrap;
    text-overflow: ellipsis;
  }
  .val {
    font-size: var(--text-md);
    font-weight: var(--weight-medium);
    font-variant-numeric: tabular-nums;
  }
  .skeleton {
    display: grid;
    gap: 14px;
    padding: 14px 16px;
  }
  .skeleton span {
    height: 14px;
    border-radius: 6px;
    background: var(--skeleton);
  }
</style>
