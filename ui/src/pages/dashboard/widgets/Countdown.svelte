<script lang="ts">
  // Countdown (WRK-005): days (and hours, minutes) until a date and time, ticking each second in its last hour; after
  // it, how long ago. Without a date it asks for one.
  import { onMount } from 'svelte';
  import Setup from './Setup.svelte';
  import type { WidgetProps } from '../widgets';

  let { widget, openSettings }: WidgetProps = $props();
  const label = $derived((widget.cfg.label as string) || widget.title || 'Countdown');
  const target = $derived.by(() => {
    const t = widget.cfg.target as string;
    if (!t) return null;
    const d = new Date(t.length === 10 ? `${t}T00:00` : t);
    return Number.isNaN(d.getTime()) ? null : d;
  });

  let now = $state(Date.now());
  onMount(() => {
    let timer: ReturnType<typeof setTimeout>;
    const tick = () => {
      now = Date.now();
      const left = target ? Math.abs(target.getTime() - now) : Infinity;
      timer = setTimeout(tick, left < 3600_000 ? 1000 - (now % 1000) : 60_000 - (now % 60_000));
    };
    tick();
    return () => clearTimeout(timer);
  });

  const diff = $derived(target ? target.getTime() - now : 0);
  const parts = $derived.by(() => {
    const ms = Math.abs(diff);
    const d = Math.floor(ms / 86_400_000);
    const h = Math.floor((ms % 86_400_000) / 3_600_000);
    const m = Math.floor((ms % 3_600_000) / 60_000);
    const s = Math.floor((ms % 60_000) / 1000);
    return { d, h, m, s };
  });
  const when = $derived(target ? new Intl.DateTimeFormat(undefined, { weekday: 'short', day: 'numeric', month: 'short', year: target.getFullYear() !== new Date().getFullYear() ? 'numeric' : undefined, hour: target.getHours() || target.getMinutes() ? 'numeric' : undefined, minute: target.getHours() || target.getMinutes() ? '2-digit' : undefined }).format(target) : '');
  const pad = (n: number) => String(n).padStart(2, '0');
</script>

{#if !target}
  <Setup icon="countdown" text="Count down to a date: a trip, a launch, a birthday." action="Choose a date" onclick={openSettings} />
{:else}
  <div class="cd" class:past={diff < 0}>
    <div class="label" dir="auto">{label}</div>
    {#if diff >= 0}
      {#if parts.d > 0}
        <div class="big"><span class="n">{parts.d}</span><span class="u">{parts.d === 1 ? 'day' : 'days'}</span></div>
        <div class="small">{parts.h} h {parts.m} min · {when}</div>
      {:else if parts.h > 0}
        <div class="big"><span class="n">{parts.h}</span><span class="u">h</span><span class="n">{pad(parts.m)}</span><span class="u">min</span></div>
        <div class="small">{when}</div>
      {:else}
        <div class="big" role="timer"><span class="n">{pad(parts.m)}:{pad(parts.s)}</span></div>
        <div class="small">{when}</div>
      {/if}
    {:else}
      <div class="big">
        {#if parts.d === 0}<span class="n done">It's here</span>{:else}<span class="n">{parts.d}</span><span class="u">{parts.d === 1 ? 'day ago' : 'days ago'}</span>{/if}
      </div>
      <div class="small">{when}</div>
    {/if}
  </div>
{/if}

<style>
  .cd {
    display: flex;
    flex: 1;
    flex-direction: column;
    justify-content: center;
    gap: 4px;
    min-height: 0;
    padding: 14px 18px;
  }
  .label {
    overflow: hidden;
    color: var(--text-secondary);
    font-size: var(--text-sm);
    font-weight: var(--weight-medium);
    white-space: nowrap;
    text-overflow: ellipsis;
  }
  .big {
    display: flex;
    align-items: baseline;
    gap: 6px;
    line-height: 1;
  }
  .n {
    font-size: clamp(28px, min(30cqh, 20cqw), 80px);
    font-weight: 300;
    font-feature-settings: var(--font-display-features), 'tnum';
    letter-spacing: -0.035em;
  }
  .n.done {
    color: var(--accent);
    font-size: clamp(24px, min(22cqh, 14cqw), 56px);
    font-weight: var(--weight-semibold);
    letter-spacing: -0.02em;
  }
  .u {
    margin-inline-end: 6px;
    color: var(--text-secondary);
    font-size: var(--text-lg);
  }
  .small {
    color: var(--text-tertiary);
    font-size: var(--text-sm);
    font-variant-numeric: tabular-nums;
  }
  .past .n:not(.done) {
    color: var(--text-secondary);
  }
</style>
