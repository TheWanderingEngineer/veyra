<script lang="ts">
  // Weather (WRK-005): now, the next hours or the next days for one place, from Open-Meteo (no key, no account; the
  // place's coordinates are the only thing sent). Checked every 30 minutes while the dashboard is visible; the last
  // forecast is kept with the dashboard, so it paints at once and still shows offline (marked with its age).
  import { untrack } from 'svelte';
  import Head from './Head.svelte';
  import Setup from './Setup.svelte';
  import Problem from './Problem.svelte';
  import Sky from './Sky.svelte';
  import { ago, every, fetchJson, FetchError, isOnline } from '../live';
  import { forecastUrl, parseForecast, weatherCode, type Forecast } from '../services';
  import type { WidgetProps } from '../widgets';

  type Place = { name: string; region: string; lat: number; lon: number };
  let { widget, setCache, openSettings }: WidgetProps = $props();
  const c = $derived(widget.cfg);
  const place = $derived((c.place as Place | null) ?? null);
  const imperial = $derived(c.units === 'imperial');
  const src = $derived(place ? forecastUrl(place.lat, place.lon, imperial) : '');
  const f = $derived(widget.cache.src === src && widget.cache.data ? (parseForecast(widget.cache.data) as Forecast | null) : null);
  const title = $derived(widget.title || place?.name || 'Weather');

  let error = $state('');
  let offline = $state(false);
  let now = $state(Date.now());

  async function load() {
    now = Date.now();
    if (!src) return;
    if (!isOnline()) {
      offline = true;
      return;
    }
    offline = false;
    try {
      const { value, fetched } = await fetchJson(src);
      if (!parseForecast(value)) throw new FetchError(502, 'The weather service sent an answer this widget does not understand.');
      error = '';
      setCache({ src, data: value, checkedAt: fetched.fetchedMs });
    } catch (e) {
      error = e instanceof FetchError ? e.message : String(e);
      if (!isOnline()) offline = true;
    }
  }

  $effect(() => {
    void src;
    return untrack(() => every(30 * 60_000, load, widget.id));
  });

  const deg = (t: number) => (Number.isFinite(t) ? `${Math.round(t)}°` : '–');
  const sky = $derived(f ? weatherCode(f.code) : null);
  // Open-Meteo times are the place's local time without a zone ("2026-12-08T14:00"): read them as UTC and format
  // them in UTC, so the hour shown is the place's own.
  const hourFmt = new Intl.DateTimeFormat(undefined, { hour: 'numeric', timeZone: 'UTC' });
  const dayFmt = new Intl.DateTimeFormat(undefined, { weekday: 'short', timeZone: 'UTC' });
  const local = (t: string) => {
    const [y, m, d] = t.slice(0, 10).split('-').map(Number);
    return new Date(Date.UTC(y!, m! - 1, d!, t.length > 10 ? Number(t.slice(11, 13)) : 12));
  };
  const hourLabel = (t: string) => hourFmt.format(local(t));
  const dayLabel = (t: string, i: number) => (i === 0 ? 'Today' : dayFmt.format(local(t)));
  // The days' bars share one scale.
  const range = $derived.by(() => {
    if (!f?.days.length) return { lo: 0, hi: 1 };
    const lo = Math.min(...f.days.map((d) => d.min).filter(Number.isFinite));
    const hi = Math.max(...f.days.map((d) => d.max).filter(Number.isFinite));
    return { lo, hi: hi > lo ? hi : lo + 1 };
  });
  const pct = (t: number) => ((t - range.lo) / (range.hi - range.lo)) * 100;
  const stale = $derived(typeof widget.cache.checkedAt === 'number' && now - (widget.cache.checkedAt as number) > 3 * 3600_000);
  const meta = $derived(offline ? 'Offline' : error && f ? 'Could not update' : stale ? ago(widget.cache.checkedAt as number, now) : '');
</script>

{#if !place}
  <Setup icon="weather" text="Today and the coming days for a place you choose." action="Choose a place" onclick={openSettings} />
{:else}
  <Head {title} {meta} tone={(error && f) || stale ? 'warn' : ''} />
  {#if !f}
    {#if error || offline}
      <Problem text={error} {offline} onretry={load} />
    {:else}
      <div class="now skeleton" aria-hidden="true"><span class="b"></span><span></span></div>
    {/if}
  {:else}
    <div class="body">
      <div class="now">
        <span class="icon"><Sky sky={sky!.sky} day={f.day} size={44} /></span>
        <span class="temp">{deg(f.temp)}</span>
        <span class="about">
          <span class="label">{sky!.label}</span>
          <span class="sub">Feels {deg(f.feels)}{Number.isFinite(f.wind) ? ` · ${Math.round(f.wind)} ${f.units.wind}` : ''}</span>
        </span>
      </div>
      {#if c.show === 'days'}
        <ol class="days">
          {#each f.days as d, i (d.date)}
            {@const s = weatherCode(d.code)}
            <li title={s.label}>
              <span class="dname">{dayLabel(d.date, i)}</span>
              <Sky sky={s.sky} size={18} />
              <span class="lo">{deg(d.min)}</span>
              <span class="bar" aria-hidden="true"><span class="fill" style:inset-inline-start="{pct(d.min)}%" style:inset-inline-end="{100 - pct(d.max)}%"></span></span>
              <span class="hi">{deg(d.max)}</span>
            </li>
          {/each}
        </ol>
      {:else}
        <ol class="hours">
          {#each f.hours as h (h.time)}
            {@const s = weatherCode(h.code)}
            <li title={s.label}>
              <span class="h">{hourLabel(h.time)}</span>
              <Sky sky={s.sky} day={h.day} size={20} />
              <span class="t">{deg(h.temp)}</span>
              {#if h.rain >= 20}<span class="rain">{Math.round(h.rain)}%</span>{/if}
            </li>
          {/each}
        </ol>
      {/if}
    </div>
  {/if}
{/if}

<style>
  .body {
    display: flex;
    flex: 1;
    flex-direction: column;
    gap: 10px;
    min-height: 0;
    padding: 6px 16px 14px;
  }
  .now {
    display: flex;
    align-items: center;
    gap: 12px;
  }
  .icon {
    display: grid;
    place-items: center;
  }
  .temp {
    font-size: clamp(28px, min(24cqh, 15cqw), 54px);
    font-weight: var(--weight-semibold);
    font-variant-numeric: tabular-nums;
    letter-spacing: -0.03em;
    line-height: 1;
  }
  .about {
    display: grid;
    gap: 2px;
    min-width: 0;
  }
  .label {
    overflow: hidden;
    font-size: var(--text-md);
    font-weight: var(--weight-medium);
    white-space: nowrap;
    text-overflow: ellipsis;
  }
  .sub {
    overflow: hidden;
    color: var(--text-secondary);
    font-size: var(--text-xs);
    white-space: nowrap;
    text-overflow: ellipsis;
  }
  ol {
    min-height: 0;
    margin: 0;
    padding: 0;
    list-style: none;
  }
  .hours {
    display: flex;
    gap: 4px;
    margin-inline: -4px;
    overflow-x: auto;
    scrollbar-width: none;
    mask-image: linear-gradient(to var(--end, right), #000 85%, transparent);
  }
  :global([dir='rtl']) .hours {
    --end: left;
  }
  .hours li {
    display: grid;
    flex: none;
    justify-items: center;
    gap: 4px;
    min-width: 44px;
    padding: 6px 2px;
    border-radius: var(--radius-md);
    font-variant-numeric: tabular-nums;
  }
  .h {
    color: var(--text-tertiary);
    font-size: var(--text-xs);
    white-space: nowrap;
  }
  .t {
    font-size: var(--text-sm);
    font-weight: var(--weight-medium);
  }
  .rain {
    margin-top: -2px;
    color: var(--accent);
    font-size: 10px;
  }
  .days {
    display: grid;
    gap: 2px;
    overflow-y: auto;
  }
  .days li {
    display: grid;
    grid-template-columns: 4.2em 20px 2.6em 1fr 2.6em;
    align-items: center;
    gap: 8px;
    min-height: 28px;
    font-size: var(--text-sm);
    font-variant-numeric: tabular-nums;
  }
  .dname {
    overflow: hidden;
    color: var(--text-secondary);
    white-space: nowrap;
    text-overflow: ellipsis;
  }
  .lo {
    color: var(--text-tertiary);
    text-align: end;
  }
  .hi {
    font-weight: var(--weight-medium);
  }
  .bar {
    position: relative;
    height: 5px;
    border-radius: 3px;
    background: var(--surface-hover);
  }
  .fill {
    position: absolute;
    inset-block: 0;
    min-width: 5px;
    border-radius: 3px;
    background: linear-gradient(to right, color-mix(in oklab, var(--accent) 55%, #6cb4ee), color-mix(in oklab, var(--accent) 45%, #f0a64b));
  }
  .skeleton {
    padding: 10px 16px;
  }
  .skeleton span {
    width: 40%;
    height: 14px;
    border-radius: 6px;
    background: var(--skeleton);
  }
  .skeleton .b {
    width: 64px;
    height: 44px;
    border-radius: 10px;
  }
  /* A short card: now only. */
  @container (max-height: 150px) {
    .hours,
    .days {
      display: none;
    }
  }
</style>
