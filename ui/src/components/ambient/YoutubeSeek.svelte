<script lang="ts">
  // The seek bar of a YouTube source that is part of the mix (AMB-006): where it is and how long it is; drag, or
  // keys (arrows 5 s, Page Up / Page Down 30 s, Home / End), to jump. A looped section is a band on the track and
  // keeps every seek inside it (clampSeek; the loop stays on: to hear the rest, change the section or the loop).
  // The position moves on from the last player state by itself (positionAt), redrawn four times a second only while
  // the source plays and the bar is shown: nothing is polled. Thinner and quieter than a volume slider (neutral
  // fill, no knob until hover, focus or drag). Shown in an unfolded source of the mini-player
  // (YoutubeSources.svelte) and of the settings (AmbientYoutube.svelte). Contract: ambient.seekYoutube in
  // docs/bridge/ambient.md.
  import Slider from '../../lib/controls/Slider.svelte';
  import { throttle, type YtSource, type YtStatus } from './model';
  import { clampSeek, errorText, formatTime, positionAt, sectionBand, seekKey } from './youtube';

  interface Props {
    source: YtSource;
    status: YtStatus;
    /** The ambient player plays (paused, the bar shows where the source will go on). */
    playing: boolean;
    call: (cmd: string, args: Record<string, unknown>) => Promise<unknown>;
    /** The command's answer: the new player state. */
    onstate?: (state: unknown) => void;
    onerror?: (message: string) => void;
  }
  let { source, status, playing, call, onstate, onerror }: Props = $props();

  let now = $state(Date.now());
  // While dragging: where the knob is. After a seek: where it went, until the player's state says so.
  let dragged: number | null = $state(null);
  let target: number | null = $state(null);
  let inflight = 0;

  const duration = $derived(status.duration || source.duration);
  const band = $derived(sectionBand(source.options, duration));
  const moving = $derived(playing && status.status === 'playing' && dragged === null && target === null);
  $effect(() => {
    if (!moving) return;
    now = Date.now();
    const timer = setInterval(() => (now = Date.now()), 250);
    return () => clearInterval(timer);
  });
  const at = $derived(Math.min(dragged ?? target ?? positionAt(status, now), duration));

  async function push(to: number): Promise<void> {
    inflight++;
    try {
      const state = await call('ambient.seekYoutube', { source: Number(source.id), position: Math.round(to * 10) / 10 });
      now = Date.now();
      onstate?.(state);
      onerror?.('');
    } catch (e) {
      onerror?.(errorText(e));
    } finally {
      if (--inflight === 0 && target === to) target = null;
    }
  }
  // A held arrow key repeats: one seek per 200 ms, the last one always.
  const send = throttle((to: number) => void push(to), 200);
  function seek(t: number): void {
    target = clampSeek(t, source.options, duration);
    send(target);
  }
  function key(e: KeyboardEvent): void {
    const t = seekKey(e.key, at);
    if (t === null) return;
    e.preventDefault();
    seek(t);
  }
</script>

{#if duration > 0}
  <div class="seek" class:drag={dragged !== null} class:band={!!band} style:--a={band?.a ?? 0} style:--b={band?.b ?? 0}>
    <span class="t" aria-hidden="true">{formatTime(at)}</span>
    <Slider
      class="pos"
      min={0}
      max={duration}
      step={0.1}
      value={at}
      label="Position in {source.name}"
      valuetext="{formatTime(at)} of {formatTime(duration)}"
      oninput={(e) => (dragged = e.currentTarget.valueAsNumber)}
      onchange={(e) => {
        const t = e.currentTarget.valueAsNumber;
        dragged = null;
        seek(t);
      }}
      onkeydown={key}
    />
    <span class="t" aria-hidden="true">{formatTime(duration)}</span>
  </div>
{/if}

<style>
  /* Time, track, length on one line. */
  .seek {
    --fill: var(--text-secondary);
    display: flex;
    align-items: center;
    gap: var(--space-2);
    min-width: 0;
  }
  .t {
    flex: none;
    min-width: 30px;
    color: var(--text-secondary);
    font-size: var(--text-2xs);
    font-variant-numeric: tabular-nums;
  }
  .t:last-child {
    text-align: right;
  }
  /* Unlike the volume slider: a hairline track with a neutral fill, the section as a tinted band, and a small knob
     only while it is pointed at, focused or dragged. */
  .seek :global(.pos) {
    height: 14px;
  }
  .seek :global(.pos)::-webkit-slider-runnable-track {
    height: 3px;
    background:
      linear-gradient(to right, var(--fill) calc(var(--v, 0) * 100%), transparent 0),
      light-dark(rgb(19 18 26 / 0.12), rgb(247 247 250 / 0.14));
  }
  .seek.band :global(.pos)::-webkit-slider-runnable-track {
    background:
      linear-gradient(to right, var(--fill) calc(var(--v, 0) * 100%), transparent 0),
      linear-gradient(
        to right,
        transparent calc(var(--a) * 100%),
        color-mix(in srgb, var(--accent) 38%, transparent) 0 calc(var(--b) * 100%),
        transparent 0
      ),
      light-dark(rgb(19 18 26 / 0.12), rgb(247 247 250 / 0.14));
  }
  .seek :global(.pos)::-webkit-slider-thumb {
    width: 11px;
    height: 11px;
    margin-top: -4px;
    transform: scale(0);
  }
  .seek:hover :global(.pos)::-webkit-slider-thumb,
  .seek.drag :global(.pos)::-webkit-slider-thumb,
  .seek :global(.pos:focus-visible)::-webkit-slider-thumb {
    transform: scale(1);
  }
  .seek:hover,
  .seek.drag {
    --fill: var(--text-primary);
  }
  @media (forced-colors: active) {
    .seek :global(.pos)::-webkit-slider-thumb {
      transform: none;
    }
  }
</style>
