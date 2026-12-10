<script lang="ts">
  // An empty dashboard (WRK-005): three ready-made layouts drawn as small maps of their widgets, each naming the web
  // services it would talk to, or start from scratch with "Add a widget".
  import WIcon from './WIcon.svelte';
  import './icons-more';
  import KIcon from './KIcon.svelte';
  import { SPECS, type Widget } from './model';
  import { starterHosts, starters, starterWidgets } from './starters';

  let { onpick, onadd }: { onpick: (widgets: Widget[]) => void; onadd: () => void } = $props();
  const list = starters();
  const rows = (s: (typeof list)[number]) => s.widgets.reduce((m, w) => Math.max(m, w.y + w.h), 0);
</script>

<section class="empty" aria-labelledby="starters-title">
  <div class="intro">
    <span class="mark"><WIcon name="layout" size={26} /></span>
    <h2 id="starters-title">Make this dashboard yours</h2>
    <p>Start from a layout and change anything, or add widgets one by one.</p>
  </div>
  <div class="layouts">
    {#each list as s (s.id)}
      {@const hosts = starterHosts(s)}
      <button type="button" class="layout" data-starter={s.id} onclick={() => onpick(starterWidgets(s))}>
        <span class="map" aria-hidden="true" style:--rows={rows(s)}>
          {#each s.widgets as w, i (i)}
            <span class="tile" style:grid-column="{w.x + 1} / span {w.w}" style:grid-row="{w.y + 1} / span {w.h}">
              <KIcon name={w.type} size={14} />
            </span>
          {/each}
        </span>
        <span class="text">
          <strong>{s.name}</strong>
          <span>{s.blurb}</span>
          <small>{s.widgets.map((w) => SPECS[w.type].name).filter((n, i, a) => a.indexOf(n) === i).join(' · ')}</small>
          {#if hosts.length}<small class="hosts">Connects to {hosts.join(', ')}</small>{/if}
        </span>
      </button>
    {/each}
  </div>
  <button type="button" class="button" onclick={onadd}><WIcon name="plus" size={16} /> Add a widget</button>
</section>

<style>
  .empty {
    display: grid;
    justify-items: center;
    gap: 22px;
    margin: 4vh auto 0;
    max-width: 1040px;
  }
  .intro {
    display: grid;
    justify-items: center;
    gap: 6px;
    text-align: center;
  }
  .mark {
    display: grid;
    place-items: center;
    width: 54px;
    height: 54px;
    margin-bottom: 6px;
    border-radius: 16px;
    background: color-mix(in oklab, var(--accent) 13%, transparent);
    color: var(--accent);
  }
  h2 {
    margin: 0;
    font-size: var(--text-2xl);
    font-weight: var(--weight-semibold);
    letter-spacing: -0.015em;
  }
  p {
    margin: 0;
    color: var(--text-secondary);
  }
  .layouts {
    display: grid;
    grid-template-columns: repeat(auto-fit, minmax(270px, 1fr));
    gap: 16px;
    width: 100%;
  }
  .layout {
    display: grid;
    gap: 14px;
    padding: 14px;
    border: 0;
    border-radius: var(--radius-xl);
    background: var(--surface);
    box-shadow:
      var(--rim),
      inset 0 0 0 var(--border-w) var(--border),
      0 1px 2px light-dark(rgb(19 18 26 / 0.04), rgb(0 0 0 / 0.2));
    color: inherit;
    text-align: start;
    cursor: pointer;
    transition:
      box-shadow var(--motion-standard) var(--ease-standard),
      translate var(--motion-standard) var(--ease-spring);
  }
  .layout:hover {
    translate: 0 -2px;
    box-shadow:
      var(--rim),
      inset 0 0 0 var(--border-w) color-mix(in oklab, var(--accent) 45%, var(--border)),
      var(--shadow-popover);
  }
  .map {
    display: grid;
    grid-template-columns: repeat(12, 1fr);
    grid-template-rows: repeat(var(--rows), 14px);
    gap: 4px;
    padding: 10px;
    border-radius: var(--radius-lg);
    background: linear-gradient(160deg, color-mix(in oklab, var(--accent) 10%, var(--bg)), var(--bg));
  }
  .tile {
    display: grid;
    place-items: center;
    border-radius: 5px;
    background: var(--surface-raised);
    box-shadow: inset 0 0 0 var(--border-w) var(--border);
    color: color-mix(in oklab, var(--accent) 80%, var(--text-secondary));
  }
  .text {
    display: grid;
    gap: 3px;
  }
  strong {
    font-size: var(--text-lg);
    font-weight: var(--weight-semibold);
  }
  .text span {
    color: var(--text-secondary);
    font-size: var(--text-sm);
  }
  small {
    color: var(--text-tertiary);
    font-size: var(--text-xs);
  }
</style>
