<script lang="ts">
  // Local clock with date and greeting (NTP-003 style 3; every layout that shows a clock, NTP-008). The "default"
  // face is drawn here; the others (NTP-009: digital and analog, clock/Face.svelte) are a lazy chunk. Ticks once a
  // minute, aligned to the wall clock (once a second for seconds on a digital face, or an analog one with reduced
  // motion: a sweeping second hand is a CSS animation), and stops while the tab is hidden: idle means idle.
  import { ANALOG_FACES, type ClockFace, type ClockSize, type ClockWeight } from './config';

  let {
    h24,
    seconds,
    greeting,
    name,
    weight = 'light',
    size = 'large',
    face = 'default',
    date: showDate = true,
  }: {
    h24: boolean;
    seconds: boolean;
    greeting: boolean;
    name: string;
    weight?: ClockWeight;
    size?: ClockSize;
    face?: ClockFace;
    date?: boolean;
  } = $props();

  let now = $state(new Date());
  let Face = $state.raw<typeof import('./clock/Face.svelte').default | null>(null);
  $effect(() => {
    if (face !== 'default' && !Face) import('./clock/Face.svelte').then((m) => (Face = m.default));
  });
  const analog = $derived((ANALOG_FACES as readonly string[]).includes(face));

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
    const step = seconds && (!analog || matchMedia('(prefers-reduced-motion: reduce)').matches) ? 1000 : 60_000;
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

<div class="clock w-{weight} s-{size}" class:wait={face !== 'default' && !Face} data-face={face}>
  {#if face === 'default'}
    <p class="time">
      <time datetime={now.toISOString()}>{time}</time>{#if period}<span class="period">{period}</span>{/if}
    </p>
  {:else if Face}
    <Face {face} {now} {h24} {seconds} {size} />
  {/if}
  {#if showDate}<p class="date">{date}</p>{/if}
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
  .wait {
    visibility: hidden;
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
