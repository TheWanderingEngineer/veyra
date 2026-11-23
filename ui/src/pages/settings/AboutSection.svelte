<script lang="ts">
  // About section of veyra://settings/#about (veyra://about): the versions of Veyra, Chromium and CEF. A lazy chunk
  // (sections.ts). Contract: docs/bridge/about.md.
  import { onMount } from 'svelte';
  import { api, type Version } from './api';
  import StatePanel from '../../components/feedback/StatePanel.svelte';

  let version: Version | null = $state(null);
  let failed = $state(false);
  const load = () =>
    api.version().then(
      (v) => ((version = v), (failed = false)),
      () => (failed = true),
    );
  onMount(() => void load());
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
</style>
