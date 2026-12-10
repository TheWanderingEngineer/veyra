<script lang="ts">
  // Calendar (WRK-005): a month at a glance, today marked; the arrows (or PageUp / PageDown) show other months and
  // "Today" comes back. Weeks start as the computer's language does, or as set.
  import { onMount } from 'svelte';
  import WIcon from '../WIcon.svelte';
  import type { WidgetProps } from '../widgets';

  let { widget }: WidgetProps = $props();

  let today = $state(new Date());
  let offset = $state(0); // months from this one
  onMount(() => {
    const t = setInterval(() => (today = new Date()), 60_000);
    return () => clearInterval(t);
  });

  /** 0 = Sunday ... 6 = Saturday. */
  const firstDay = $derived.by(() => {
    const ws = widget.cfg.weekStart;
    if (ws === 'mon') return 1;
    if (ws === 'sun') return 0;
    if (ws === 'sat') return 6;
    try {
      const loc = new Intl.Locale(navigator.language) as Intl.Locale & { weekInfo?: { firstDay: number }; getWeekInfo?: () => { firstDay: number } };
      const fd = loc.getWeekInfo?.().firstDay ?? loc.weekInfo?.firstDay ?? 1;
      return fd % 7;
    } catch {
      return 1;
    }
  });

  const month = $derived(new Date(today.getFullYear(), today.getMonth() + offset, 1));
  const title = $derived(new Intl.DateTimeFormat(undefined, { month: 'long', year: 'numeric' }).format(month));
  const weekdays = $derived(
    Array.from({ length: 7 }, (_, i) => {
      const d = new Date(2024, 0, 7 + ((firstDay + i) % 7)); // 2024-01-07 is a Sunday
      return { short: new Intl.DateTimeFormat(undefined, { weekday: 'narrow' }).format(d), long: new Intl.DateTimeFormat(undefined, { weekday: 'long' }).format(d) };
    }),
  );
  const cells = $derived.by(() => {
    const lead = (month.getDay() - firstDay + 7) % 7;
    const days = new Date(month.getFullYear(), month.getMonth() + 1, 0).getDate();
    const out: { day: number; date: Date; today: boolean; weekend: boolean }[] = [];
    for (let d = 1; d <= days; d++) {
      const date = new Date(month.getFullYear(), month.getMonth(), d);
      out.push({ day: d, date, today: date.toDateString() === today.toDateString(), weekend: date.getDay() === 0 || date.getDay() === 6 });
    }
    return { lead, out };
  });
  const full = new Intl.DateTimeFormat(undefined, { weekday: 'long', day: 'numeric', month: 'long', year: 'numeric' });

  function onKey(e: KeyboardEvent) {
    if (e.key === 'PageUp') offset--;
    else if (e.key === 'PageDown') offset++;
    else if (e.key === 'Home') offset = 0;
    else return;
    e.preventDefault();
  }
</script>

<!-- svelte-ignore a11y_no_noninteractive_element_interactions -->
<section class="cal" aria-label={title} onkeydown={onKey}>
  <div class="calhead head">
    <h2 aria-live="polite">{title}</h2>
    {#if offset !== 0}<button type="button" class="now" onclick={() => (offset = 0)}>Today</button>{/if}
    <button type="button" class="nav" aria-label="Previous month" onclick={() => offset--}><WIcon name="back" size={16} /></button>
    <button type="button" class="nav next" aria-label="Next month" onclick={() => offset++}><WIcon name="back" size={16} /></button>
  </div>
  <div class="grid" role="grid" aria-readonly="true">
    <div class="row" role="row">
      {#each weekdays as w (w.long)}<span class="wd" role="columnheader" aria-label={w.long}>{w.short}</span>{/each}
    </div>
    <div class="days" role="row">
      {#each Array.from({ length: cells.lead }, (_, i) => i) as i (`lead${i}`)}<span class="pad"></span>{/each}
      {#each cells.out as c (c.day)}
        <span class="day" class:today={c.today} class:weekend={c.weekend} role="gridcell" aria-label={full.format(c.date)} aria-current={c.today ? 'date' : undefined}>{c.day}</span>
      {/each}
    </div>
  </div>
</section>

<style>
  .cal {
    display: flex;
    flex: 1;
    flex-direction: column;
    min-height: 0;
    padding: 8px 14px 14px;
  }
  /* The header row ends where the card's options button begins (--tools, Frame.svelte). */
  .calhead {
    display: flex;
    align-items: center;
    gap: 2px;
    min-height: 28px;
    padding-inline: 2px calc(var(--tools, 8px) - 6px);
  }
  h2 {
    flex: 1;
    min-width: 0;
    overflow: hidden;
    white-space: nowrap;
    text-overflow: ellipsis;
    margin: 0;
    font-size: var(--text-md);
    font-weight: var(--weight-semibold);
  }
  .nav,
  .now {
    display: grid;
    place-items: center;
    height: 26px;
    min-width: 26px;
    padding: 0 6px;
    border: 0;
    border-radius: var(--radius-sm);
    background: none;
    color: var(--text-secondary);
    font-size: var(--text-sm);
    cursor: pointer;
  }
  .nav:hover,
  .now:hover {
    background: var(--surface-hover);
    color: var(--text-primary);
  }
  .next :global(svg) {
    scale: -1 1;
  }
  :global([dir='rtl']) .nav :global(svg) {
    scale: -1 1;
  }
  :global([dir='rtl']) .next :global(svg) {
    scale: 1 1;
  }
  .grid {
    display: flex;
    flex: 1;
    flex-direction: column;
    min-height: 0;
    margin-top: 6px;
  }
  .row,
  .days {
    display: grid;
    grid-template-columns: repeat(7, 1fr);
  }
  .days {
    flex: 1;
    grid-auto-rows: 1fr;
  }
  .wd {
    padding: 2px 0 4px;
    color: var(--text-tertiary);
    font-size: var(--text-xs);
    font-weight: var(--weight-medium);
    text-align: center;
  }
  .day {
    display: grid;
    place-items: center;
    min-height: 22px;
    font-size: var(--text-sm);
    font-variant-numeric: tabular-nums;
  }
  .weekend {
    color: var(--text-secondary);
  }
  .day.today {
    position: relative;
    color: var(--accent-text);
    font-weight: var(--weight-semibold);
  }
  .day.today::before {
    content: '';
    position: absolute;
    z-index: -1;
    width: min(30px, 100%);
    aspect-ratio: 1;
    border-radius: 50%;
    background: var(--accent);
  }
  .day.today {
    isolation: isolate;
  }
</style>
