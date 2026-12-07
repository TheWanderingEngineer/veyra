<script lang="ts">
  // Live usage meters (MEM-008; docs/bridge/meters.md): Veyra's own CPU, memory and network down / up (all its
  // processes) with soft sparklines of the last minute. Samples once a second while mounted and the page is visible
  // (meters.ts startSampler); nothing runs otherwise. Used by Settings > Memory and the new tab widget (both lazy).
  import { onMount } from 'svelte';
  import { formatBytes, formatPercent, formatRate, ofTotal, pushValue, sparkPoints, startSampler, type Reading } from './meters';

  let { sample, compact = false }: { sample: () => Promise<unknown>; compact?: boolean } = $props();

  let r = $state.raw<Reading | null>(null);
  let cpu = $state.raw<number[]>([]);
  let mem = $state.raw<number[]>([]);
  let down = $state.raw<number[]>([]);
  let up = $state.raw<number[]>([]);

  onMount(() =>
    startSampler(sample, (reading) => {
      r = reading;
      mem = pushValue(mem, reading.mem);
      if (!reading.hasRates) return;
      cpu = pushValue(cpu, reading.cpu);
      down = pushValue(down, reading.down);
      up = pushValue(up, reading.up);
    }),
  );

  const W = 120;
  const H = 24;
  // One scale for both directions of the network, so their lines compare.
  const netMax = $derived(Math.max(1024, ...down, ...up));
  const cells = $derived(
    r
      ? [
          { id: 'cpu', label: 'CPU', value: r.hasRates ? formatPercent(r.cpu) : '–', sub: compact ? '' : `${r.cores} cores`, line: sparkPoints(cpu, W, H, 5) },
          { id: 'mem', label: 'Memory', value: formatBytes(r.mem), sub: ofTotal(r.totalMem), line: sparkPoints(mem, W, H) },
          { id: 'down', label: 'Download', value: r.hasRates ? formatRate(r.down) : '–', sub: '', line: sparkPoints(down, W, H, netMax) },
          { id: 'up', label: 'Upload', value: r.hasRates ? formatRate(r.up) : '–', sub: '', line: sparkPoints(up, W, H, netMax) },
        ]
      : [],
  );
</script>

<div class="meters" class:compact role="group" aria-label="Veyra's own usage, live">
  {#each cells as c (c.id)}
    <div class="cell" data-meter={c.id}>
      <span class="label">{c.label}</span>
      <span class="value">{c.value}{#if c.sub}<span class="sub">{c.sub}</span>{/if}</span>
      <svg viewBox="0 0 {W} {H}" preserveAspectRatio="none" aria-hidden="true">
        {#if c.line}<polyline points={c.line} />{/if}
      </svg>
    </div>
  {:else}
    <span class="sub">Measuring…</span>
  {/each}
</div>

<style>
  .meters {
    display: grid;
    grid-template-columns: repeat(4, minmax(0, 1fr));
    gap: var(--space-3);
  }
  .cell {
    display: flex;
    flex-direction: column;
    gap: 2px;
    min-width: 0;
  }
  .label,
  .sub {
    color: var(--ink-2, var(--text-secondary));
    font-size: var(--text-sm);
    font-weight: normal;
  }
  .value .sub {
    margin-left: 0.4em;
  }
  .value {
    font-size: var(--text-lg, 1.125rem);
    font-weight: var(--weight-medium);
    font-variant-numeric: tabular-nums;
    white-space: nowrap;
  }
  .compact .value {
    font-size: var(--text-md);
  }
  svg {
    width: 100%;
    height: 24px;
    margin-top: 2px;
    overflow: visible;
  }
  polyline {
    fill: none;
    stroke: currentColor;
    stroke-width: 1.5;
    stroke-linejoin: round;
    stroke-linecap: round;
    vector-effect: non-scaling-stroke;
    opacity: 0.45;
  }
  @media (max-width: 520px) {
    .meters {
      grid-template-columns: repeat(2, minmax(0, 1fr));
    }
  }
</style>
