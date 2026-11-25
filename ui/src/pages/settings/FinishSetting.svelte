<script lang="ts">
  // Settings > Appearance > Finish (THM-013): six finishes, combined with the theme, and the adjustments of the
  // selected one (FinishControls.svelte). One row of the Appearance card (AppearanceSection.svelte; row markup from
  // settings.css). Each choice previews its finish with its own stored parameters, drawn by public/finish.css
  // itself (the .fx-pv markup below carries data-finish and data-fx-*), so a preview is exactly what the finish
  // looks like in the current theme; the selected one follows the sliders while they move.
  import { prefs } from './prefs.svelte';
  import { applyFinish, FINISHES, isFinishName, type FinishName, type FinishParams } from '../../lib/theme';
  import { FINISH_INFO, previewAttrs } from './finishes';
  import { paramValues } from './finishValues';
  import FinishControls from './FinishControls.svelte';

  const pref = $derived(prefs.get('appearance.finish'));
  const value = $derived<FinishName>(isFinishName(pref?.value) ? pref.value : 'matte');
  // The selected finish's values while a slider moves, before they are stored.
  let live = $state<FinishParams | null>(null);
  const shown = (f: FinishName): FinishParams => (f === value && live ? live : paramValues(prefs.all, f));
  // data-fx-* on a preview (plain setAttribute: attribute spreading would pull a large runtime into the pages).
  const fx = (params: FinishParams) => (el: Element) => {
    for (const [name, value] of Object.entries(previewAttrs(params))) el.setAttribute(name, value);
  };

  function choose(finish: FinishName): void {
    live = null;
    // Right away here; the browser applies it to every other window and page.
    applyFinish(finish, paramValues(prefs.all, finish));
    void prefs.set('appearance.finish', finish);
  }
</script>

{#if pref}
  <div class="row column" id="finish">
    <div class="text">
      <span class="label" id="finish-label">Finish</span>
      <span class="hint">How surfaces look in either theme: the sidebar, the window frame and Veyra's own pages.</span>
    </div>
    <div class="finishes" role="radiogroup" aria-labelledby="finish-label">
      {#each FINISHES as f (f)}
        <label class="option" class:selected={value === f}>
          <input type="radio" name="finish" value={f} checked={value === f} disabled={!pref.editable} onchange={() => choose(f)} />
          <span class="fx-pv" data-finish={f} {@attach fx(shown(f))} aria-hidden="true">
            <span class="fx-pv-side"><i class="pv-well"></i><i class="pv-tab"></i><i class="pv-tab pv-on"></i><i class="pv-tab"></i></span>
            <span class="fx-pv-main">
              <span class="fx-pv-card"><i></i><i></i><b></b></span>
              <span class="fx-pv-pop"><i></i><i></i><i></i></span>
            </span>
          </span>
          <span class="name">{FINISH_INFO[f].label}</span>
          <span class="desc">{FINISH_INFO[f].desc}</span>
        </label>
      {/each}
    </div>
    <FinishControls finish={value} onLive={(p) => (live = p)} />
  </div>
{/if}

<style>
  .finishes {
    display: grid;
    grid-template-columns: repeat(3, minmax(0, 1fr));
    gap: var(--space-3);
  }
  .option {
    position: relative;
    display: grid;
    grid-template-columns: 1fr;
    gap: 2px;
    padding: var(--space-2) var(--space-2) var(--space-3);
    border-radius: var(--st-radius-inner, var(--radius-lg));
    box-shadow: inset 0 0 0 var(--border-w) var(--border-strong);
    text-align: center;
    cursor: pointer;
    transition:
      background-color var(--motion-micro) var(--ease-standard),
      box-shadow var(--motion-micro) var(--ease-standard);
  }
  .option:hover {
    background: var(--surface-hover);
  }
  .option.selected {
    box-shadow: inset 0 0 0 var(--focus-w) var(--accent);
  }
  .option.selected .name {
    color: var(--accent);
    font-weight: var(--weight-semibold);
  }
  .option:has(:focus-visible) {
    outline: var(--focus-w) solid var(--focus-ring);
    outline-offset: 2px;
  }
  .option input {
    position: absolute;
    opacity: 0;
    pointer-events: none;
  }
  .name {
    margin-top: var(--space-1);
    font-size: var(--text-md);
  }
  .desc {
    color: var(--text-secondary);
    font-size: var(--text-sm);
  }
  @media (max-width: 640px) {
    .finishes {
      grid-template-columns: repeat(2, minmax(0, 1fr));
    }
  }
  @media (forced-colors: active) {
    .option.selected {
      outline: 2px solid Highlight;
    }
  }
</style>
