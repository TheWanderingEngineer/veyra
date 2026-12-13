<script lang="ts">
  // Clock faces (NTP-009), drawn with CSS and SVG only (no images: sharp at any DPI). Five digital faces besides the
  // page's own "default" (Clock.svelte): Stacked, Bold, Flip, Terminal, Soft; five analog ones: Minimal, Classic,
  // Railway, Neon ring, Glass.
  //
  // Cost (the page may stay open for hours): Clock.svelte redraws once a minute (once a second only for seconds on a
  // digital face). Analog hands are separate layers turned with the CSS rotate property: the hour and minute hands
  // move once a minute, the sweeping second hand is a CSS animation (60 s, or the railway clock's 58.5 s sweep and
  // 1.5 s stop at 12) that the compositor runs without the page's script. Flip cards and the terminal cursor animate
  // transforms or opacity only, the sweep in ten steps a second, the cursor for a few seconds after each minute. While the page is hidden the animations are paused; on return the sweep restarts in
  // step with the wall clock. Reduced motion: the second hand steps once a second, cards change without flipping, the
  // cursor stays lit. |still| (Customize thumbnails): no animation at all.
  import { onMount } from 'svelte';
  import { ANALOG_FACES, type ClockFace } from '../config';
  import Flip from './Flip.svelte';
  import { forward, handAngles, sweepOffset, timeParts } from './model';

  let {
    face,
    now,
    h24,
    seconds,
    size = 'large',
    still = false,
  }: {
    face: ClockFace;
    now: Date;
    h24: boolean;
    seconds: boolean;
    size?: 'small' | 'medium' | 'large' | 'thumb';
    still?: boolean;
  } = $props();

  const reducedQuery = matchMedia('(prefers-reduced-motion: reduce)');
  let reduced = $state(reducedQuery.matches);
  let hidden = $state(document.visibilityState === 'hidden');
  // Bumped when the page comes back: the sweep restarts in step with the wall clock.
  let epoch = $state(0);
  onMount(() => {
    const onReduced = () => (reduced = reducedQuery.matches);
    const onVisibility = () => {
      hidden = document.visibilityState === 'hidden';
      if (!hidden) epoch++;
    };
    reducedQuery.addEventListener('change', onReduced);
    document.addEventListener('visibilitychange', onVisibility);
    return () => {
      reducedQuery.removeEventListener('change', onReduced);
      document.removeEventListener('visibilitychange', onVisibility);
    };
  });

  const motion = $derived(!still && !reduced);
  const analog = $derived((ANALOG_FACES as readonly string[]).includes(face));
  const p = $derived(timeParts(now, h24, face === 'flip' || face === 'terminal'));
  const label = $derived(`${p.hh}:${p.mm}${seconds ? `:${p.ss}` : ''}${p.period ? ` ${p.period}` : ''}`);

  // Hands turn forward only (59 -> 0 is 6 degrees on, not 354 back); a jump (back from a hidden page, a clock change)
  // is not animated.
  let lastHour = 0;
  let lastMinute = 0;
  let placed = false;
  const hands = $derived.by(() => {
    const a = handAngles(now);
    const hour = placed ? forward(lastHour, a.hour) : a.hour;
    const minute = placed ? forward(lastMinute, a.minute) : a.minute;
    const smooth = placed && minute - lastMinute <= 6;
    lastHour = hour;
    lastMinute = minute;
    placed = true;
    return { hour, minute, second: a.second, smooth };
  });
  const sweep = $derived(seconds && motion);
</script>

{#snippet shape(kind: string)}
  {#if kind === 'second'}
    {#if face === 'railway'}
      <line y1="30" y2="-60" class="s" /><circle cy="-60" r="9.5" class="s-tip" />
    {:else if face === 'ring'}
      <circle cy="-92" r="3.6" class="s-tip" />
    {:else}
      <line y1="18" y2="-84" class="s" /><circle cy="13" r="3.2" class="s-tip" />
    {/if}
  {:else if face === 'minimal' || face === 'ring'}
    {#if kind === 'hour'}<line y1="8" y2={face === 'ring' ? -44 : -46} class="h" />{:else}<line y1="10" y2={face === 'ring' ? -70 : -74} class="m" />{/if}
  {:else if face === 'classic'}
    {#if kind === 'hour'}<path d="M-3.8 11L-2.2-44 0-51 2.2-44 3.8 11Z" class="h" />{:else}<path d="M-2.8 13L-1.4-73 0-80 1.4-73 2.8 13Z" class="m" />{/if}
  {:else if face === 'railway'}
    {#if kind === 'hour'}<path d="M-5.2 21L-4.2-62 4.2-62 5.2 21Z" class="h" />{:else}<path d="M-4.2 23L-3-89 3-89 4.2 23Z" class="m" />{/if}
  {:else if kind === 'hour'}
    <path d="M-5 9V-39L0-48 5-39V9Z M0-36V2" class="h" />
  {:else}
    <path d="M-3.6 11V-69L0-79 3.6-69V11Z M0-64V4" class="m" />
  {/if}
{/snippet}

{#snippet hand(kind: string, deg: number, smooth: boolean)}
  <div class="hand {kind}" class:smooth style:rotate="{deg}deg">
    <svg viewBox="-100 -100 200 200" aria-hidden="true">{@render shape(kind)}</svg>
  </div>
{/snippet}

<div
  class="face face-{face} z-{size}"
  class:analog
  class:paused={hidden}
  class:motion
  role="img"
  aria-label={label}
>
  {#if face === 'stack'}
    <span class="hh">{p.hh}</span><span class="mm">{p.mm}</span>
    {#if seconds || p.period}<span class="sub">{seconds ? p.ss : ''}{p.period ? ` ${p.period}` : ''}</span>{/if}
  {:else if face === 'bold'}
    <span class="hh">{p.hh}</span><span class="colon"></span><span class="mm">{p.mm}</span>
    {#if seconds}<span class="ss">{p.ss}</span>{/if}
    {#if p.period}<span class="ap">{p.period}</span>{/if}
  {:else if face === 'flip'}
    <Flip value={p.hh} animate={motion} /><Flip value={p.mm} animate={motion} />
    {#if seconds}<span class="secs"><Flip value={p.ss} animate={motion} /></span>{/if}
    {#if p.period}<span class="ap">{p.period}</span>{/if}
  {:else if face === 'terminal'}
    <span class="prompt">veyra ~ % time</span>
    <span class="line">{p.hh}:{p.mm}{#if seconds}<span class="ss">:{p.ss}</span>{/if}{#if p.period}<span class="ap">{p.period}</span>{/if}{#key p.mm}<span class="cursor"></span>{/key}</span>
  {:else if face === 'soft'}
    <span class="pill">{p.hh}</span><span class="dots"><i></i><i></i></span><span class="pill">{p.mm}</span>
    {#if seconds}<span class="pill small">{p.ss}</span>{/if}
    {#if p.period}<span class="ap">{p.period}</span>{/if}
  {:else}
    <!-- Analog: the dial, then one layer per hand (turned, never redrawn), then the cap. -->
    {#if face === 'glass'}<span class="disc"></span>{/if}
    <svg class="dial" viewBox="-100 -100 200 200" aria-hidden="true">
      {#if face === 'minimal'}
        <circle r="96" class="ring" />
        {#each { length: 12 } as _, i (i)}
          <circle cx="0" cy="-84" r={i % 3 ? 2.1 : 3.4} transform="rotate({i * 30})" class="dot" />
        {/each}
      {:else if face === 'classic'}
        <circle r="97" class="plate" />
        {#each { length: 60 } as _, i (i)}
          <line y1={i % 5 ? -88 : -83} y2="-93" transform="rotate({i * 6})" class="tick" class:major={i % 5 === 0} />
        {/each}
        {#each { length: 12 } as _, i (i)}
          {@const a = ((i + 1) * Math.PI) / 6}
          <text x={Math.sin(a) * 69} y={-Math.cos(a) * 69} class="num">{i + 1}</text>
        {/each}
      {:else if face === 'railway'}
        <circle r="98" class="plate" />
        {#each { length: 60 } as _, i (i)}
          {#if i % 5}
            <rect x="-1.1" y="-93" width="2.2" height="7.5" transform="rotate({i * 6})" class="mark" />
          {:else}
            <rect x="-3.2" y="-93" width="6.4" height="24" transform="rotate({i * 6})" class="mark" />
          {/if}
        {/each}
      {:else if face === 'ring'}
        <circle r="92" class="neon" />
        <circle r="83" class="faint" />
        {#each { length: 60 } as _, i (i)}
          <circle cx="0" cy="-87.5" r={i % 15 ? (i % 5 ? 0.8 : 1.5) : 2.6} transform="rotate({i * 6})" class="spark" />
        {/each}
      {:else}
        <circle r="90" class="rim" />
        <circle r="62" class="gear" />
        <circle r="34" class="rim thin" />
        {#each { length: 12 } as _, i (i)}
          <line y1="-79" y2="-89" transform="rotate({i * 30})" class="tick" class:major={i % 3 === 0} />
        {/each}
      {/if}
    </svg>
    {@render hand('hour', hands.hour, hands.smooth)}
    {@render hand('minute', hands.minute, hands.smooth)}
    {#if seconds}
      {#if sweep}
        {#key epoch}
          <div class="hand second sweep" style:animation-delay="-{sweepOffset(new Date())}s">
            <svg viewBox="-100 -100 200 200" aria-hidden="true">{@render shape('second')}</svg>
          </div>
        {/key}
      {:else}
        {@render hand('second', hands.second, false)}
      {/if}
    {/if}
    <svg class="cap" viewBox="-100 -100 200 200" aria-hidden="true">
      {#if face === 'railway'}
        <circle r="3" class="c-red" />
      {:else if face === 'glass'}
        <circle r="5.5" class="c-ring" /><circle r="2" class="c-dot" />
      {:else}
        <circle r={face === 'ring' ? 3.6 : 4.6} class="c" />
      {/if}
    </svg>
  {/if}
</div>

<style>
  /* Shared: the page's ink (light over dark backgrounds, dark over light ones; NewTab.svelte), the display voice
     with tabular figures. Digital faces size from --clock-size (Clock.svelte's S/M/L), analog ones from --dial. */
  .face {
    --accent-ink: light-dark(#4b3fd1, #b4acff);
    position: relative;
    display: inline-flex;
    align-items: center;
    justify-content: center;
    color: var(--ink, var(--text-primary));
    font-size: var(--clock-size, 96px);
    font-feature-settings: var(--font-display-features);
    font-variant-numeric: tabular-nums;
    line-height: 1;
    text-shadow: var(--ink-shadow, none);
  }
  :global(.ink-light) .face {
    --accent-ink: #c9c3ff;
  }
  :global(.ink-dark) .face {
    --accent-ink: #4b3fd1;
  }
  .z-thumb {
    --clock-size: 22px;
    --dial: 58px;
  }
  .ap {
    margin-inline-start: 0.12em;
    align-self: flex-end;
    margin-bottom: 0.14em;
    color: var(--ink-2, var(--text-secondary));
    font-size: 0.22em;
    font-weight: var(--weight-medium);
    letter-spacing: 0.02em;
  }

  /* Stacked: hours over minutes, airy and thin; the minutes in the accent's light. */
  .face-stack {
    display: inline-grid;
    grid-template-columns: auto auto;
    column-gap: 0.12em;
    font-size: calc(var(--clock-size, 96px) * 1.12);
    font-weight: 200;
    letter-spacing: -0.035em;
    line-height: 0.84;
  }
  .face-stack .hh,
  .face-stack .mm {
    grid-column: 1;
  }
  .face-stack .mm {
    color: color-mix(in oklab, var(--accent-ink) 70%, var(--ink, var(--text-primary)));
  }
  .face-stack .sub {
    grid-column: 2;
    grid-row: 2;
    align-self: end;
    margin-bottom: 0.08em;
    color: var(--ink-2, var(--text-secondary));
    font-size: 0.18em;
    font-weight: var(--weight-medium);
    letter-spacing: 0.04em;
    line-height: 1.2;
    writing-mode: vertical-rl;
  }

  /* Bold: heavy hours, outlined minutes, an accent dot for a colon. */
  .face-bold {
    font-size: calc(var(--clock-size, 96px) * 1.08);
    font-weight: 820;
    letter-spacing: -0.06em;
  }
  .face-bold .mm,
  .face-bold .ss {
    color: transparent;
    -webkit-text-stroke: 0.028em var(--ink, var(--text-primary));
  }
  .face-bold .colon {
    width: 0.14em;
    height: 0.14em;
    margin: 0.2em 0.1em 0 0.14em;
    border-radius: 50%;
    background: var(--accent-ink);
    box-shadow: 0 0 0.12em color-mix(in oklab, var(--accent-ink) 60%, transparent);
  }
  .face-bold .ss {
    align-self: flex-start;
    margin-inline-start: 0.12em;
    font-size: 0.32em;
    letter-spacing: -0.02em;
  }

  /* Flip: dark split cards on any background. */
  .face-flip {
    gap: 0.1em;
    font-size: calc(var(--clock-size, 96px) * 0.88);
    font-weight: 560;
    letter-spacing: -0.02em;
    text-shadow: none;
  }
  .face-flip .secs {
    display: inline-flex;
    margin-inline-start: 0.04em;
    font-size: 0.42em;
    align-self: flex-end;
  }
  .face-flip .ap {
    color: var(--ink, var(--text-primary));
    text-shadow: var(--ink-shadow, none);
  }

  /* Terminal: a monospace line with a neon glow and a block cursor. */
  .face-terminal {
    --neon: light-dark(#4b3fd1, #c4bdff);
    --glow: light-dark(rgb(75 63 209 / 0.22), rgb(150 138 255 / 0.75));
    flex-direction: column;
    align-items: flex-start;
    gap: 0.16em;
    font-family: var(--font-mono);
    font-feature-settings: normal;
    text-shadow: none;
  }
  :global(.ink-light) .face-terminal {
    --neon: #d4cfff;
    --glow: rgb(150 138 255 / 0.8);
  }
  :global(.ink-dark) .face-terminal {
    --neon: #3f33c7;
    --glow: rgb(75 63 209 / 0.25);
  }
  .z-thumb .prompt {
    display: none;
  }
  .face-terminal .prompt {
    color: var(--ink-2, var(--text-secondary));
    font-size: 0.17em;
    letter-spacing: 0.02em;
  }
  .face-terminal .line {
    display: inline-flex;
    align-items: center;
    color: var(--neon);
    font-size: 0.86em;
    font-weight: 500;
    letter-spacing: -0.03em;
    text-shadow:
      0 0 0.06em var(--glow),
      0 0 0.3em var(--glow);
  }
  .face-terminal .ss {
    opacity: 0.7;
  }
  .face-terminal .ap {
    align-self: center;
    margin: 0 0 0 0.25em;
    color: inherit;
    font-size: 0.32em;
  }
  .cursor {
    width: 0.5em;
    height: 0.86em;
    margin-inline-start: 0.12em;
    background: var(--neon);
    box-shadow: 0 0 0.3em var(--glow);
  }
  /* Blinks for about 11 s after each new minute, then rests lit (a cursor blinking for hours costs a few percent of
     a core in the GPU process: measured). */
  .motion .cursor {
    animation: blink 1.1s steps(1) 10;
  }
  @keyframes blink {
    50% {
      opacity: 0;
    }
  }

  /* Soft: the digits in rounded frosted capsules, two soft dots between them. */
  .face-soft {
    gap: 0.14em;
    font-size: calc(var(--clock-size, 96px) * 0.84);
    font-weight: 500;
    letter-spacing: -0.03em;
  }
  .pill {
    padding: 0.12em 0.2em 0.1em;
    border-radius: 0.36em;
    background: var(--field-bg, var(--surface));
    box-shadow:
      inset 0 0 0 1px var(--field-border, var(--border)),
      inset 0 1px 0 rgb(255 255 255 / 0.12),
      0 0.12em 0.4em -0.16em rgb(0 0 0 / 0.35);
    backdrop-filter: blur(16px) saturate(1.3);
  }
  .pill.small {
    align-self: flex-end;
    margin-inline-start: 0.06em;
    font-size: 0.4em;
  }
  .dots {
    display: grid;
    gap: 0.16em;
  }
  .dots i {
    width: 0.11em;
    height: 0.11em;
    border-radius: 50%;
    background: var(--accent-ink);
  }

  /* Analog: a square of --dial; every layer fills it. */
  .analog {
    --dial: clamp(180px, 24vw, 300px);
    width: var(--dial);
    height: var(--dial);
    text-shadow: none;
  }
  .z-small.analog {
    --dial: clamp(118px, 14vw, 168px);
  }
  .z-medium.analog {
    --dial: clamp(150px, 19vw, 232px);
  }
  .z-thumb.analog {
    --dial: 58px;
  }
  .dial,
  .cap,
  .hand,
  .disc {
    position: absolute;
    inset: 0;
    width: 100%;
    height: 100%;
  }
  .hand {
    will-change: rotate;
  }
  .hand svg {
    width: 100%;
    height: 100%;
    overflow: visible;
  }
  .hand.smooth {
    transition: rotate 0.45s cubic-bezier(0.3, 1.5, 0.5, 1);
  }
  /* Ten steps a second: the tip moves under 2 px a step (it reads as a sweep), and the compositor draws 10 frames a
     second instead of 60 (measured: GPU process about 18 % of a core with a linear sweep, see the e2e CPU lines). */
  .sweep {
    animation: sweep 60s steps(600, end) infinite both;
  }
  .paused .sweep,
  .paused .cursor {
    animation-play-state: paused;
  }
  @keyframes sweep {
    from {
      rotate: 0deg;
    }
    to {
      rotate: 360deg;
    }
  }
  .dial {
    overflow: visible;
  }
  .dial :global(text) {
    fill: currentColor;
    font-size: 15px;
    font-weight: 500;
    text-anchor: middle;
    dominant-baseline: central;
  }
  /* Ink-colored drawing: hands and marks in the page's text color. */
  .hand :global(.h),
  .hand :global(.m) {
    fill: currentColor;
    stroke: currentColor;
    stroke-linecap: round;
  }
  .hand :global(line.h) {
    stroke-width: 6;
  }
  .hand :global(line.m) {
    stroke-width: 3.6;
  }
  .hand :global(.s) {
    stroke: var(--accent-ink);
    stroke-width: 1.3;
    stroke-linecap: round;
  }
  .hand :global(.s-tip) {
    fill: var(--accent-ink);
  }
  .c {
    fill: currentColor;
  }
  .analog:not(.face-railway) {
    filter: drop-shadow(var(--ink-drop, 0 0 0 transparent));
  }
  :global(.busy) .analog:not(.face-railway) {
    --ink-drop: 0 2px 10px rgb(0 0 0 / 0.35);
  }
  :global(.busy.ink-dark) .analog:not(.face-railway) {
    --ink-drop: 0 0 12px rgb(255 255 255 / 0.45);
  }

  .face-minimal .ring {
    fill: none;
    stroke: currentColor;
    stroke-opacity: 0.22;
    stroke-width: 1.2;
  }
  .face-minimal .dot {
    fill: currentColor;
    fill-opacity: 0.8;
  }

  .face-classic .plate {
    fill: color-mix(in oklab, currentColor 7%, transparent);
    stroke: currentColor;
    stroke-opacity: 0.35;
    stroke-width: 1.4;
  }
  .face-classic .tick {
    stroke: currentColor;
    stroke-opacity: 0.55;
    stroke-width: 0.9;
  }
  .face-classic .tick.major {
    stroke-opacity: 0.95;
    stroke-width: 2.6;
  }

  /* Railway: the white station dial, black bars, the red second hand with its disc. */
  .face-railway {
    color: #111114;
    filter: drop-shadow(0 6px 18px rgb(0 0 0 / 0.35));
  }
  .face-railway .plate {
    fill: #f8f8f6;
    stroke: rgb(0 0 0 / 0.14);
    stroke-width: 1;
  }
  .face-railway .mark {
    fill: #111114;
  }
  .face-railway .hand :global(.h),
  .face-railway .hand :global(.m) {
    stroke: none;
  }
  .face-railway .hand :global(.s) {
    stroke: #d4202a;
    stroke-width: 2.4;
    stroke-linecap: butt;
  }
  .face-railway .hand :global(.s-tip),
  .c-red {
    fill: #d4202a;
  }
  .face-railway .sweep {
    animation-name: railway;
    animation-timing-function: steps(585, end);
  }
  @keyframes railway {
    from {
      rotate: 0deg;
    }
    97.5% {
      rotate: 360deg;
    }
    to {
      rotate: 360deg;
    }
  }

  /* Neon ring: a glowing ring in the accent, a spark orbiting it for the seconds. */
  .face-ring {
    --neon: light-dark(#5b4ff0, #b9b1ff);
    color: var(--neon);
  }
  :global(.ink-light) .face-ring {
    --neon: #c7c0ff;
  }
  :global(.ink-dark) .face-ring {
    --neon: #4b3fd1;
  }
  .face-ring .dial,
  .face-ring .hand {
    filter: drop-shadow(0 0 3px color-mix(in oklab, var(--neon) 85%, transparent))
      drop-shadow(0 0 10px color-mix(in oklab, var(--neon) 55%, transparent));
  }
  .face-ring .neon {
    fill: none;
    stroke: currentColor;
    stroke-width: 2.4;
  }
  .face-ring .faint {
    fill: none;
    stroke: currentColor;
    stroke-opacity: 0.22;
    stroke-width: 0.8;
  }
  .face-ring .spark {
    fill: currentColor;
    fill-opacity: 0.75;
  }
  .face-ring .hand :global(line.h) {
    stroke-width: 4.6;
  }
  .face-ring .hand :global(line.m) {
    stroke-width: 2.8;
  }
  .face-ring .hand :global(.s-tip) {
    fill: #fff;
  }

  /* Glass: a frosted disc with the movement's rings showing, outlined (skeleton) hands. */
  .disc {
    border-radius: 50%;
    background: light-dark(rgb(255 255 255 / 0.34), rgb(255 255 255 / 0.07));
    box-shadow:
      inset 0 0 0 1px rgb(255 255 255 / 0.3),
      inset 0 1.5px 0 rgb(255 255 255 / 0.35),
      0 10px 30px -12px rgb(0 0 0 / 0.4);
    backdrop-filter: blur(14px) saturate(1.5);
  }
  .face-glass .rim {
    fill: none;
    stroke: currentColor;
    stroke-opacity: 0.4;
    stroke-width: 0.9;
  }
  .face-glass .rim.thin {
    stroke-opacity: 0.25;
  }
  .face-glass .gear {
    fill: none;
    stroke: currentColor;
    stroke-opacity: 0.35;
    stroke-width: 5;
    stroke-dasharray: 1.2 3.2;
  }
  .face-glass .tick {
    stroke: currentColor;
    stroke-opacity: 0.6;
    stroke-width: 1;
    stroke-linecap: round;
  }
  .face-glass .tick.major {
    stroke-opacity: 1;
    stroke-width: 2;
  }
  .face-glass .hand :global(.h),
  .face-glass .hand :global(.m) {
    fill: color-mix(in oklab, currentColor 10%, transparent);
    stroke-width: 1.5;
    stroke-linejoin: round;
  }
  .c-ring {
    fill: none;
    stroke: currentColor;
    stroke-width: 1.5;
  }
  .c-dot {
    fill: var(--accent-ink);
  }

  @media (prefers-reduced-motion: reduce) {
    .hand.smooth {
      transition: none;
    }
  }
</style>
