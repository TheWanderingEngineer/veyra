<script lang="ts">
  // The Focus layout (NTP-008, "pomodoro" in the config): a big clock, today's focus as one line, and a Pomodoro timer
  // under it. The timer lives in the configuration (pomodoro.until, the end of the running phase), so every new tab
  // shows the same countdown and a restart loses nothing; it is computed from the wall clock, never from counted
  // ticks. While it runs the page redraws once a second (only while visible); idle, nothing ticks.
  import type { LayoutProps } from './types';
  import { formatLeft, startTimer, stopTimer, timerView } from './model';

  let { config, onChange, clock, focus, intro }: LayoutProps = $props();

  let nowMs = $state(Date.now());
  const view = $derived(timerView(config.pomodoro, nowMs));
  $effect(() => {
    if (view.state !== 'running') return;
    let timer = 0;
    const tick = () => {
      nowMs = Date.now();
      clearTimeout(timer);
      if (document.visibilityState === 'visible') timer = window.setTimeout(tick, 1000 - (Date.now() % 1000) + 10);
    };
    tick();
    document.addEventListener('visibilitychange', tick);
    return () => {
      clearTimeout(timer);
      document.removeEventListener('visibilitychange', tick);
    };
  });

  const start = (phase: 'focus' | 'break') => {
    nowMs = Date.now();
    onChange({ pomodoro: startTimer(config.pomodoro, phase, nowMs) });
  };
  const stop = () => onChange({ pomodoro: stopTimer() });

  const R = 20;
  const C = 2 * Math.PI * R;
</script>

<h1 class="sr-only">Focus</h1>
{@render clock(config.clock.size, false)}
{@render focus()}

<div class="timer" data-state={view.state} data-phase={view.phase} role="group" aria-label="Focus timer">
  {#if view.state === 'running'}
    <svg class="ring" viewBox="0 0 48 48" aria-hidden="true">
      <circle cx="24" cy="24" r={R} class="track" />
      <circle cx="24" cy="24" r={R} class="bar" stroke-dasharray={C} stroke-dashoffset={C * view.progress} />
    </svg>
    <span class="left" role="timer" aria-live="off">{formatLeft(view.left)}</span>
    <span class="what">{view.phase === 'break' ? 'Break' : 'Focus'}</span>
    <button type="button" class="ghost" onclick={stop}>Stop</button>
  {:else if view.state === 'done'}
    <span class="what done" role="status">{view.phase === 'break' ? 'Break is over.' : 'Focus session done.'}</span>
    {#if view.phase === 'focus'}
      <button type="button" class="go" onclick={() => start('break')}>Take a {config.pomodoro.breakMinutes} min break</button>
    {:else}
      <button type="button" class="go" onclick={() => start('focus')}>Focus {config.pomodoro.minutes} min</button>
    {/if}
    <button type="button" class="ghost" onclick={stop}>Done</button>
  {:else}
    <button type="button" class="go" onclick={() => start('focus')}>
      <svg viewBox="0 0 16 16" width="12" height="12" aria-hidden="true"><path d="M4.5 3.2v9.6L12.6 8z" /></svg>
      Start focus · {config.pomodoro.minutes} min
    </button>
    <button type="button" class="ghost" onclick={() => start('break')}>Break {config.pomodoro.breakMinutes} min</button>
  {/if}
</div>

{@render intro()}

<style>
  /* One calm column in the middle of the window: clock, the day's line, the timer pill. */
  :global(.page .stage.style-pomodoro) {
    justify-content: center;
    gap: var(--space-5);
    padding-top: 0;
  }
  .timer {
    display: inline-flex;
    align-items: center;
    gap: var(--space-3);
    min-height: 52px;
    padding: 6px 8px 6px 10px;
    border-radius: var(--radius-full);
    background: var(--field-bg);
    box-shadow:
      inset 0 0 0 var(--border-w) var(--field-border),
      0 10px 30px -14px rgb(0 0 0 / 0.4);
    backdrop-filter: blur(18px) saturate(1.4);
    color: var(--ink);
    animation: rise var(--motion-emphasis) var(--ease-out) both;
  }
  .timer[data-state='idle'] {
    padding-inline: 6px;
  }
  .ring {
    width: 40px;
    height: 40px;
    rotate: -90deg;
    fill: none;
    stroke-width: 3.5;
    stroke-linecap: round;
  }
  .track {
    stroke: color-mix(in oklab, currentColor 18%, transparent);
  }
  .bar {
    stroke: var(--ring);
    transition: stroke-dashoffset 0.9s linear;
  }
  [data-phase='break'] .bar {
    stroke: #6fcf97;
  }
  .left {
    min-width: 3.4ch;
    font-size: var(--text-2xl, 24px);
    font-weight: 500;
    font-variant-numeric: tabular-nums;
    letter-spacing: -0.02em;
  }
  .what {
    color: var(--ink-2);
    font-size: var(--text-sm);
    font-weight: var(--weight-medium);
  }
  .what.done {
    padding-inline-start: var(--space-2);
    color: var(--ink);
    font-size: var(--text-md);
  }
  button {
    display: inline-flex;
    align-items: center;
    gap: 8px;
    height: 38px;
    padding: 0 var(--space-4);
    border: 0;
    border-radius: var(--radius-full);
    font: inherit;
    font-size: var(--text-md);
    font-weight: var(--weight-medium);
    cursor: pointer;
    transition:
      background-color var(--t),
      scale var(--s);
  }
  button:active {
    scale: 0.97;
  }
  button:focus-visible {
    outline: 2px solid var(--ring);
    outline-offset: 2px;
  }
  .go {
    background: var(--ink);
    color: var(--ink-on, var(--bg));
  }
  .go svg {
    fill: currentColor;
  }
  .go:hover {
    background: color-mix(in oklab, var(--ink) 88%, transparent);
  }
  .ghost {
    background: none;
    color: var(--ink-2);
  }
  .ghost:hover {
    background: var(--tile-hover);
    color: var(--ink);
  }
  @keyframes rise {
    from {
      opacity: 0;
      translate: 0 6px;
    }
  }
  @media (prefers-reduced-motion: reduce) {
    .timer {
      animation: none;
    }
    .bar {
      transition: none;
    }
  }
</style>
