<script lang="ts">
  // Large local clock with date and greeting (NTP-003 style 3). Ticks once a minute (or second), aligned to
  // the wall clock, and stops while the tab is hidden: idle means idle.
  let {
    h24,
    seconds,
    greeting,
    name,
  }: { h24: boolean; seconds: boolean; greeting: boolean; name: string } = $props();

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

<div class="clock">
  <p class="time">
    <time datetime={now.toISOString()}>{time}</time>{#if period}<span class="period">{period}</span>{/if}
  </p>
  <p class="date">{date}</p>
  {#if greeting}<p class="hello">{hello}</p>{/if}
</div>

<style>
  .clock {
    display: grid;
    justify-items: center;
    gap: var(--space-1);
    text-align: center;
  }
  p {
    margin: 0;
  }
  .time {
    font-size: clamp(64px, 11vw, 128px);
    font-weight: 300;
    line-height: 1;
    letter-spacing: -0.02em;
    font-variant-numeric: tabular-nums;
  }
  .period {
    margin-left: 0.15em;
    font-size: 0.28em;
    font-weight: var(--weight-regular);
    letter-spacing: 0;
  }
  .date {
    margin-top: var(--space-3);
    font-size: var(--text-2xl);
    color: var(--ink-2, var(--text-secondary));
  }
  .hello {
    font-size: var(--text-2xl);
    font-weight: var(--weight-medium);
  }
</style>
