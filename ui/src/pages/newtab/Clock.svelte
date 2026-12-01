<script lang="ts">
  // Large local clock with date and greeting (NTP-003 style 3). Ticks once a minute (or second), aligned to
  // the wall clock, and stops while the tab is hidden: idle means idle.
  import type { ClockSize, ClockWeight } from './config';

  let {
    h24,
    seconds,
    greeting,
    name,
    weight = 'light',
    size = 'large',
  }: { h24: boolean; seconds: boolean; greeting: boolean; name: string; weight?: ClockWeight; size?: ClockSize } =
    $props();

  let now = $state(new Date());

  const timeParts = $derived(
    new Intl.DateTimeFormat(undefined, {
      hour: 'numeric',
      minute: '2-digit',
      second: seconds ? '2-digit' : undefined,
      hourCycle: h24 ? 'h23' : 'h12',
    }).formatToParts(now),
  );
  const time = $derived(
    timeParts
      .filter((p) => p.type !== 'dayPeriod')
      .map((p) => p.value)
      .join('')
      .trim(),
  );
  const period = $derived(timeParts.find((p) => p.type === 'dayPeriod')?.value ?? '');
  const date = $derived(
    new Intl.DateTimeFormat(undefined, { weekday: 'long', month: 'long', day: 'numeric' }).format(now),
  );
  const hello = $derived.by(() => {
    const h = now.getHours();
    const part = h >= 5 && h < 12 ? 'Good morning' : h >= 12 && h < 18 ? 'Good afternoon' : 'Good evening';
    return name ? `${part}, ${name}` : part;
  });

  $effect(() => {
    const step = seconds ? 1000 : 60_000;
    let timer = 0;
    const tick = () => {
      now = new Date();
      clearTimeout(timer);
      if (document.visibilityState === 'visible') timer = window.setTimeout(tick, step - (Date.now() % step) + 20);
    };
    const onVisibility = () => tick();
    tick();
    document.addEventListener('visibilitychange', onVisibility);
    return () => {
      clearTimeout(timer);
      document.removeEventListener('visibilitychange', onVisibility);
    };
  });
</script>

<div class="clock w-{weight} s-{size}">
  <p class="time">
    <time datetime={now.toISOString()}>{time}</time>{#if period}<span class="period">{period}</span>{/if}
  </p>
  <p class="date">{date}</p>
  {#if greeting}<p class="hello">{hello}</p>{/if}
</div>

<style>
  /* The display voice (single-storey a, round punctuation) with tabular figures, so the digits never shift. */
  .clock {
    --clock-size: clamp(72px, 11vw, 136px);
    --clock-weight: 300;
    display: grid;
    justify-items: center;
    text-align: center;
  }
  .s-small {
    --clock-size: clamp(52px, 7vw, 88px);
  }
  .s-medium {
    --clock-size: clamp(60px, 9vw, 112px);
  }
  .w-thin {
    --clock-weight: 200;
  }
  .w-regular {
    --clock-weight: 400;
  }
  .w-bold {
    --clock-weight: 600;
  }
  p {
    margin: 0;
    text-shadow: var(--ink-shadow, none);
  }
  .time {
    font-size: var(--clock-size);
    font-weight: var(--clock-weight);
    font-feature-settings: var(--font-display-features);
    font-variant-numeric: tabular-nums;
    line-height: 1;
    letter-spacing: -0.04em;
  }
  .period {
    margin-left: 0.14em;
    color: var(--ink-2);
    font-size: 0.24em;
    font-weight: var(--weight-medium);
    letter-spacing: 0;
  }
  .date {
    margin-top: var(--space-4);
    font-size: var(--text-xl);
    font-weight: var(--weight-medium);
  }
  .hello {
    margin-top: 2px;
    color: var(--ink-2);
    font-size: var(--text-lg);
  }
</style>
