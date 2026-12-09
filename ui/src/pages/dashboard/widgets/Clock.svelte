<script lang="ts">
  // Clock (WRK-005): the time (digital or analog) and date of this computer or a chosen time zone, and up to eight
  // other places with their time and whether it is already tomorrow there. Ticks each second only when seconds show.
  import { onMount } from 'svelte';
  import type { WidgetProps } from '../widgets';

  let { widget }: WidgetProps = $props();
  const c = $derived(widget.cfg);
  const tz = $derived((c.tz as string) || undefined);
  const hour12 = $derived(c.hour12 === '12' ? true : c.hour12 === '24' ? false : undefined);
  const seconds = $derived(!!c.seconds);
  const analog = $derived(c.style === 'analog');
  const zones = $derived((Array.isArray(c.zones) ? c.zones : []) as { label: string; tz: string }[]);

  let now = $state(new Date());
  onMount(() => {
    let timer: ReturnType<typeof setTimeout>;
    const next = () => {
      now = new Date();
      const step = seconds || analog ? 1000 - (Date.now() % 1000) : 60000 - (Date.now() % 60000);
      timer = setTimeout(next, step + 5);
    };
    next();
    return () => clearTimeout(timer);
  });

  const fmt = (opts: Intl.DateTimeFormatOptions, zone = tz) => {
    try {
      return new Intl.DateTimeFormat(undefined, { ...opts, timeZone: zone });
    } catch {
      return new Intl.DateTimeFormat(undefined, opts);
    }
  };
  const timeParts = $derived(fmt({ hour: 'numeric', minute: '2-digit', ...(seconds ? { second: '2-digit' } : {}), hour12 }).formatToParts(now));
  const main = $derived(timeParts.filter((p) => p.type !== 'dayPeriod' && p.type !== 'second').map((p) => p.value).join('').replace(/[:.\s]+$/, ''));
  const secs = $derived(timeParts.find((p) => p.type === 'second')?.value ?? '');
  const period = $derived(timeParts.find((p) => p.type === 'dayPeriod')?.value ?? '');
  const dateLine = $derived(fmt({ weekday: 'long', day: 'numeric', month: 'long' }).format(now));
  const zoneName = $derived(tz ? tz.split('/').pop()!.replace(/_/g, ' ') : '');

  // Analog hands in the chosen zone.
  const hms = $derived.by(() => {
    const p = fmt({ hour: 'numeric', minute: 'numeric', second: 'numeric', hour12: false }).formatToParts(now);
    const g = (t: string) => Number(p.find((x) => x.type === t)?.value ?? 0);
    return { h: g('hour') % 12, m: g('minute'), s: g('second') };
  });

  const dayKey = (zone: string | undefined) => fmt({ year: 'numeric', month: '2-digit', day: '2-digit' }, zone).format(now);
  function rel(zone: string): string {
    const here = dayKey(tz);
    const there = dayKey(zone);
    if (there === here) return '';
    return there > here ? 'Tomorrow' : 'Yesterday';
  }
</script>

<div class="clock" class:analog class:with-zones={zones.length > 0}>
  {#if analog}
    <svg class="face" viewBox="0 0 100 100" role="img" aria-label="{main} {period}">
      <circle cx="50" cy="50" r="47" class="rim" />
      {#each Array.from({ length: 12 }, (_, i) => i) as i (i)}
        <line x1="50" y1="7" x2="50" y2={i % 3 === 0 ? 14 : 11} class="tick" class:major={i % 3 === 0} transform="rotate({i * 30} 50 50)" />
      {/each}
      <line x1="50" y1="50" x2="50" y2="27" class="hand h" transform="rotate({hms.h * 30 + hms.m * 0.5} 50 50)" />
      <line x1="50" y1="50" x2="50" y2="15" class="hand m" transform="rotate({hms.m * 6 + hms.s * 0.1} 50 50)" />
      {#if seconds}<line x1="50" y1="58" x2="50" y2="12" class="hand s" transform="rotate({hms.s * 6} 50 50)" />{/if}
      <circle cx="50" cy="50" r="2.4" class="pin" />
    </svg>
    <div class="side">
      <div class="date">{dateLine}</div>
      {#if zoneName}<div class="zone">{zoneName}</div>{/if}
    </div>
  {:else}
    <div class="now">
      <time class="time" datetime={now.toISOString()}>{main}{#if secs}<span class="secs">:{secs}</span>{/if}{#if period}<span class="period">{period}</span>{/if}</time>
      <div class="date">{dateLine}{zoneName ? ` · ${zoneName}` : ''}</div>
    </div>
  {/if}
  {#if zones.length}
    <ul class="zones">
      {#each zones as z (z.tz + z.label)}
        {@const r = rel(z.tz)}
        <li>
          <span class="label" dir="auto">{z.label || z.tz}</span>
          {#if r}<span class="rel">{r}</span>{/if}
          <span class="t">{fmt({ hour: 'numeric', minute: '2-digit', hour12 }, z.tz).format(now)}</span>
        </li>
      {/each}
    </ul>
  {/if}
</div>

<style>
  .clock {
    display: flex;
    flex: 1;
    flex-direction: column;
    justify-content: center;
    gap: 10px;
    min-height: 0;
    padding: 14px 18px;
  }
  .now {
    display: grid;
    gap: 2px;
  }
  .time {
    font-size: clamp(30px, min(26cqh, 17cqw), 92px);
    font-weight: 300;
    font-feature-settings: var(--font-display-features), 'tnum';
    letter-spacing: -0.035em;
    line-height: 1;
  }
  .with-zones .time {
    font-size: clamp(28px, min(17cqh, 15cqw), 72px);
  }
  .secs {
    color: var(--text-tertiary);
    font-size: 0.5em;
    letter-spacing: -0.01em;
  }
  .period {
    margin-inline-start: 0.25em;
    color: var(--text-secondary);
    font-size: 0.32em;
    font-weight: var(--weight-medium);
    letter-spacing: 0.02em;
  }
  .date {
    color: var(--text-secondary);
    font-size: var(--text-md);
  }
  .zone {
    color: var(--text-tertiary);
    font-size: var(--text-sm);
  }
  .analog {
    flex-direction: row;
    flex-wrap: wrap;
    align-items: center;
    align-content: center;
    gap: 16px;
  }
  .analog.with-zones {
    align-content: start;
  }
  .face {
    width: min(60cqh, 42cqw, 180px);
    height: auto;
    aspect-ratio: 1;
  }
  .analog.with-zones .face {
    width: min(42cqh, 30cqw, 150px);
  }
  .rim {
    fill: color-mix(in oklab, var(--accent) 6%, var(--surface-raised));
    stroke: var(--border-strong);
    stroke-width: 1;
  }
  .tick {
    stroke: var(--text-tertiary);
    stroke-width: 1;
    stroke-linecap: round;
  }
  .tick.major {
    stroke: var(--text-secondary);
    stroke-width: 1.8;
  }
  .hand {
    stroke: var(--text-primary);
    stroke-linecap: round;
  }
  .hand.h {
    stroke-width: 3.6;
  }
  .hand.m {
    stroke-width: 2.4;
  }
  .hand.s {
    stroke: var(--accent);
    stroke-width: 1.1;
  }
  .pin {
    fill: var(--accent);
  }
  .side {
    display: grid;
    gap: 2px;
  }
  .zones {
    display: grid;
    gap: 4px;
    width: 100%;
    margin: 4px 0 0;
    padding: 10px 0 0;
    border-top: var(--border-w) solid var(--border);
    list-style: none;
  }
  .zones li {
    display: flex;
    align-items: baseline;
    gap: 8px;
    font-size: var(--text-md);
  }
  .label {
    flex: 1;
    min-width: 0;
    overflow: hidden;
    color: var(--text-secondary);
    white-space: nowrap;
    text-overflow: ellipsis;
  }
  .rel {
    color: var(--text-tertiary);
    font-size: var(--text-xs);
  }
  .t {
    font-variant-numeric: tabular-nums;
    font-weight: var(--weight-medium);
  }
</style>
