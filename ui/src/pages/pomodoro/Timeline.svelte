<script lang="ts">
  // Today's sessions on a day strip (WRK-006): one block per session (focus in the mood's warm tone, breaks in its
  // calm one, skipped or reset ones lighter), the running one growing live, hour marks and a "now" line, the day's
  // totals above. Hovering or focusing a block names it.
  import { fmt, fmtSpan, PHASE_LABEL, type DayTotals, type Strip } from './model';

  interface Props {
    strip: Strip;
    sums: DayTotals;
  }
  let { strip, sums }: Props = $props();

  const clock = (ms: number) => new Date(ms).toLocaleTimeString([], { hour: 'numeric', minute: '2-digit' });
  const hourLabel = (ms: number) => new Date(ms).toLocaleTimeString([], { hour: 'numeric' });
  // Labels on every hour while they fit, else every 2nd or 3rd.
  const every = $derived(strip.hours.length > 13 ? 3 : strip.hours.length > 8 ? 2 : 1);
  const inline = (left: number, width?: number) => `inset-inline-start:${(left * 100).toFixed(3)}%${width === undefined ? '' : `;width:${(width * 100).toFixed(3)}%`}`;
</script>

<section class="timeline" aria-labelledby="today-heading">
  <div class="head">
    <h2 id="today-heading">Today</h2>
    <p class="sums">
      <span><b>{fmtSpan(sums.focusMs)}</b> focus</span>
      <span><b>{sums.sessions}</b> {sums.sessions === 1 ? 'session' : 'sessions'}</span>
      {#if sums.breakMs >= 60_000}<span><b>{fmtSpan(sums.breakMs)}</b> breaks</span>{/if}
    </p>
  </div>
  <div class="strip" role="list" aria-label="Sessions today">
    {#each strip.hours as [ms, at], i (ms)}
      <span class="hour" use:place={inline(at)} aria-hidden="true">
        {#if i % every === 0 && i < strip.hours.length - 1}<span class="label">{hourLabel(ms)}</span>{/if}
      </span>
    {/each}
    {#each strip.blocks as b (b.s ? `${b.s.start}:${b.s.kind}` : 'live')}
      <span
        class="block {b.kind}"
        class:partial={b.s && !b.s.full}
        class:live={!b.s}
        data-pomo-block={b.kind}
        role="listitem"
        tabindex="-1"
        use:place={inline(b.left, b.width)}
        title={b.s
          ? `${PHASE_LABEL[b.kind]} · ${clock(b.s.start)}–${clock(b.s.end)} · ${fmt(b.s.ms)}${b.s.task ? ` · ${b.s.task}` : ''}${b.s.full ? '' : ' (stopped early)'}`
          : `${PHASE_LABEL[b.kind]} · now`}
        aria-label={b.s ? `${PHASE_LABEL[b.kind]} from ${clock(b.s.start)} to ${clock(b.s.end)}${b.s.task ? `, ${b.s.task}` : ''}` : `${PHASE_LABEL[b.kind]}, running`}
      ></span>
    {/each}
    {#if strip.now >= 0}<span class="now" use:place={inline(strip.now)} aria-hidden="true"></span>{/if}
  </div>
</section>

<script module lang="ts">
  /** Positions through the CSSOM (the CSP has no 'unsafe-inline' for style attributes). */
  function place(node: HTMLElement, css: string) {
    const apply = (c: string) => {
      for (const part of c.split(';')) {
        const [k, v] = part.split(':');
        if (k && v) node.style.setProperty(k, v);
      }
    };
    apply(css);
    return { update: apply };
  }
</script>

<style>
  .timeline {
    align-self: stretch;
    margin-top: auto;
    padding: 14px 16px 30px;
    border-radius: var(--radius-xl);
    background: color-mix(in oklab, var(--surface) 78%, transparent);
    box-shadow:
      inset 0 0 0 1px var(--border),
      var(--rim);
  }
  .head {
    display: flex;
    align-items: baseline;
    justify-content: space-between;
    gap: var(--space-3);
    margin-bottom: 12px;
  }
  h2 {
    margin: 0;
    font-size: var(--text-md);
    font-weight: var(--weight-semibold);
  }
  .sums {
    display: flex;
    gap: 14px;
    margin: 0;
    color: var(--text-secondary);
    font-size: var(--text-sm);
  }
  .sums b {
    color: var(--text-primary);
    font-weight: var(--weight-semibold);
    font-variant-numeric: tabular-nums;
  }
  .strip {
    position: relative;
    height: 26px;
    border-radius: var(--radius-md);
    background: color-mix(in oklab, var(--text-tertiary) 9%, transparent);
  }
  .hour {
    position: absolute;
    top: 0;
    bottom: 0;
    width: 0;
    border-inline-start: 1px solid color-mix(in oklab, var(--text-tertiary) 22%, transparent);
  }
  .label {
    position: absolute;
    top: calc(100% + 5px);
    inset-inline-start: 0;
    translate: -50% 0;
    color: var(--text-tertiary);
    font-size: var(--text-2xs);
    white-space: nowrap;
    font-variant-numeric: tabular-nums;
  }
  .hour:first-child .label {
    translate: 0 0;
  }
  .block {
    position: absolute;
    top: 3px;
    bottom: 3px;
    min-width: 3px;
    border-radius: 4px;
    background: var(--focus-tone);
    transition:
      filter var(--motion-micro) var(--ease-standard),
      scale var(--motion-standard) var(--ease-spring);
  }
  .block.short,
  .block.long {
    background: var(--break-tone);
    top: 8px;
    bottom: 8px;
  }
  .block.partial {
    opacity: 0.45;
  }
  .block.live {
    background-image: linear-gradient(90deg, transparent, rgb(255 255 255 / 0.25));
  }
  .block:hover {
    filter: brightness(1.12);
    scale: 1 1.12;
  }
  .now {
    position: absolute;
    top: -4px;
    bottom: -4px;
    width: 2px;
    margin-inline-start: -1px;
    border-radius: 1px;
    background: var(--text-primary);
    opacity: 0.55;
  }
  @media (prefers-reduced-motion: reduce) {
    .hour:first-child .label {
    translate: 0 0;
  }
  .block {
      transition: none;
    }
  }
</style>
