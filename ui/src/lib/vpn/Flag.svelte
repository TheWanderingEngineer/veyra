<script lang="ts">
  // A country's flag, drawn locally (flags.ts), with a hairline edge so white flags show on light surfaces. A
  // country Veyra has no drawing for gets a quiet tile with its code; no country, a globe.
  import { flagShapes } from './flags';

  interface Props {
    /** ISO 3166-1 alpha-2 ("SE") or "". */
    code: string;
    /** Width in px (height is 2/3 of it). */
    size?: number;
    /** Accessible name; decorative (hidden) without one. */
    label?: string;
  }
  let { code, size = 20, label = '' }: Props = $props();
  const shapes = $derived(flagShapes(code));
</script>

<span
  class="vflag"
  class:blank={!shapes}
  style:width="{size}px"
  style:height="{Math.round((size * 2) / 3)}px"
  role={label ? 'img' : undefined}
  aria-label={label || undefined}
  aria-hidden={label ? undefined : 'true'}
>
  {#if shapes}
    <svg viewBox="0 0 30 20" preserveAspectRatio="none" focusable="false">
      {#each shapes as s, i (i)}
        <path
          d={s.d}
          fill={s.fill ?? 'none'}
          stroke={s.stroke}
          stroke-width={s.width}
          stroke-linejoin={s.stroke ? 'miter' : undefined}
        />
      {/each}
    </svg>
  {:else if code}
    <span class="code" style:font-size="{Math.max(7, Math.round(size * 0.36))}px">{code}</span>
  {:else}
    <svg viewBox="0 0 30 20" focusable="false" class="globe">
      <circle cx="15" cy="10" r="6.5" />
      <path d="M8.5 10h13M15 3.5c-2.2 2-2.2 11 0 13M15 3.5c2.2 2 2.2 11 0 13" />
    </svg>
  {/if}
</span>

<style>
  .vflag {
    position: relative;
    display: inline-grid;
    flex: none;
    place-items: center;
    overflow: hidden;
    border-radius: 3px;
    background: var(--surface-pressed, #e6e6ea);
    vertical-align: middle;
  }
  /* The hairline edge sits over the drawing (white flags on white surfaces). */
  .vflag::after {
    content: '';
    position: absolute;
    inset: 0;
    border-radius: inherit;
    box-shadow: inset 0 0 0 1px light-dark(rgb(0 0 0 / 0.12), rgb(255 255 255 / 0.14));
    pointer-events: none;
  }
  svg {
    display: block;
    width: 100%;
    height: 100%;
  }
  .code {
    color: var(--text-secondary);
    font-weight: var(--weight-semibold, 600);
    letter-spacing: 0.02em;
    line-height: 1;
  }
  .globe {
    fill: none;
    stroke: var(--text-secondary);
    stroke-width: 1.3;
  }
</style>
