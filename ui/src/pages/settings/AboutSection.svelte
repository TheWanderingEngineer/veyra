<script lang="ts">
  // About section of veyra://settings/#about (veyra://about): the versions of Veyra, Chromium and CEF. A lazy chunk
  // (sections.ts). Contract: docs/bridge/about.md.
  import { onMount } from 'svelte';
  import { api, type Version } from './api';
  import { connectPage } from '../../lib/page-bridge';
  import StatePanel from '../../components/feedback/StatePanel.svelte';

  let version: Version | null = $state(null);
  let failed = $state(false);
  const load = () =>
    api.version().then(
      (v) => ((version = v), (failed = false)),
      () => (failed = true),
    );
  onMount(() => void load());

  // Live backgrounds of the new tab page (NTP-003): who made each clip and where it came from. The licences
  // (Pixabay Content License, Pexels License) ask for no credit; Veyra gives it anyway. Same order as
  // app/features/newtab/core/live_catalog_entries.inc. "AI" marks clips their uploader labeled as AI-made.
  const credits: ReadonlyArray<readonly [name: string, artist: string, site: 'Pixabay' | 'Pexels', ai?: boolean]> = [
    ['Pixel cabin in a storm', 'Jellahh', 'Pixabay'],
    ['Pixel snowy cabin', 'Jellahh', 'Pixabay'],
    ['Cat at a rainy window', 'Earth_to_Infinity', 'Pixabay', true],
    ['Rain on glass', 'Phil Desforges', 'Pexels'],
    ['Fireplace', 'IslandHopper X', 'Pexels'],
    ['Northern lights', 'T Honkamies', 'Pexels'],
    ['Night train', 'TuneZoro', 'Pixabay', true],
    ['Pixel waterfall village', 'Jellahh', 'Pixabay'],
    ['Rainy porch fireplace', 'Joe_hackney', 'Pixabay'],
    ['Rain on a garden window', 'Jose Gabriel Ortega Castro', 'Pexels'],
    ['Moonlit lake', 'Joe_hackney', 'Pixabay'],
    ['Cat by the fireplace', 'Earth_to_Infinity', 'Pixabay', true],
    ['Cat napping in the rain', 'Earth_to_Infinity', 'Pixabay', true],
    ['Rainy room by the lake', 'soundsrelaxing89', 'Pixabay', true],
    ['Reading on a rainy night', 'TuneZoro', 'Pixabay', true],
    ['Snowy cabin by the river', 'Pixabay user 41082021', 'Pixabay', true],
    ['Coffee at dusk', 'TuneZoro', 'Pixabay', true],
    ['Cat at sunrise', 'Earth_to_Infinity', 'Pixabay'],
    ['Sunny living room', 'Pixabay user 39034061', 'Pixabay', true],
    ['Coffee and daisies', 'ryllium_4', 'Pixabay', true],
    ['Sunlit cafe table', 'ryllium_4', 'Pixabay', true],
    ['Book by the morning window', 'DanielKapelrud', 'Pixabay', true],
    ['Book at golden hour', 'DanielKapelrud', 'Pixabay', true],
    ['Snowy coffee shop', 'DanielKapelrud', 'Pixabay', true],
    ['Rainy living room', 'DanielKapelrud', 'Pixabay', true],
    ['Pixel sunny town', 'Jellahh', 'Pixabay'],
    ['Lake pagoda at sunset', 'Qika_Nugroho', 'Pixabay'],
    ['Snowy cabin bedroom', 'soundsrelaxing89', 'Pixabay'],
    ['Rainy night bedroom', 'soundsrelaxing89', 'Pixabay'],
    ['Stone lodge fireplace', 'Monk_Vadim', 'Pixabay'],
  ];
</script>

<div class="card">
  <div class="row about" id="version">
    <!-- The Fold mark (branding/icon-fold-flat*.svg geometry, as newtab/FoldMark.svelte). -->
    <svg class="mark" width="40" height="40" viewBox="260.84 272.84 502.33 502.33" aria-hidden="true" focusable="false">
      <path class="back" d="M604 340L728 340L584.84 682.1L522.84 533.94Z" />
      <path class="front" d="M296 340L420 340L574 708L450 708Z" />
    </svg>
    <div class="text">
      {#if version}
        <span class="label big">Veyra {version.veyra}</span>
        <span class="hint">Chromium {version.chromium} · CEF {version.cef}</span>
      {:else if failed}
        <StatePanel compact kind="error" title="Version information is not available." action={{ label: 'Try again', run: load }} />
      {:else}
        <StatePanel compact kind="loading" />
      {/if}
    </div>
  </div>
  <div class="row">
    <div class="text">
      <span class="label">Updates</span>
      <span class="hint">Check for a new version and choose the update channel.</span>
    </div>
    <a class="button" href="#updates">Open Updates</a>
  </div>
  <div class="row" id="welcome-tour">
    <div class="text">
      <span class="label">Welcome tour</span>
      <span class="hint">The first-run steps again: import, theme, privacy at a glance and a few tips.</span>
    </div>
    <button type="button" class="button" onclick={() => void connectPage().call('welcome.open').catch(() => undefined)}>Show again</button>
  </div>
  <details class="row column credits" id="credits">
    <summary>
      <span class="text">
        <span class="label">Live background credits</span>
        <span class="hint">The videos behind the new tab page's live backgrounds and the people who made them.</span>
      </span>
    </summary>
    <ul>
      {#each credits as [name, artist, site, ai] (name)}
        <li><span class="name">{name}</span><span class="hint">{artist} · {site}{ai ? ' · AI-made' : ''}</span></li>
      {/each}
    </ul>
    <p class="hint">Used under the Pixabay Content License and the Pexels License, re-encoded for Veyra.</p>
  </details>
</div>

<style>
  .about {
    gap: var(--space-4);
    min-height: 72px;
  }
  .mark {
    flex: none;
  }
  .back {
    fill: var(--fold-back);
  }
  .front {
    fill: var(--fold-front);
  }
  .big {
    font-size: var(--text-xl);
  }
  .credits summary {
    display: flex;
    align-items: center;
    min-height: 32px;
    cursor: pointer;
    list-style: none;
  }
  .credits summary::-webkit-details-marker {
    display: none;
  }
  .credits summary::after {
    flex: none;
    margin-left: auto;
    color: var(--text-secondary);
    content: '▸';
    transition: rotate var(--motion-standard) var(--ease-standard);
  }
  .credits[open] summary::after {
    rotate: 90deg;
  }
  .credits summary:focus-visible {
    border-radius: var(--radius-md);
    outline: none;
    box-shadow: 0 0 0 var(--focus-w) var(--focus-ring);
  }
  .credits ul {
    display: grid;
    gap: var(--space-1);
    margin: 0;
    padding: 0;
    list-style: none;
  }
  .credits li {
    display: flex;
    justify-content: space-between;
    gap: var(--space-4);
    font-size: var(--text-sm);
  }
  .credits .name {
    color: var(--text-primary);
  }
  .credits p {
    margin: 0;
  }
</style>
