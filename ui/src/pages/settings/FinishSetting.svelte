<script lang="ts">
  // Settings > Appearance > Finish (THM-013): Matte or Glossy, combined with the theme. A self-contained row (its
  // own styles; Settings.svelte only places it, as a lazy chunk). Each choice previews its finish in the current
  // theme; the previews are drawn here with the color tokens, so Glossy shows its sheen while Matte is on.
  import type { Pref, PrefValue } from './api';
  import { applyFinish, FINISHES, type FinishName } from '../../lib/theme';

  let { pref, setPref }: { pref: Pref | undefined; setPref: (key: string, value: PrefValue) => Promise<void> } = $props();

  const value = $derived(pref?.value === 'glossy' ? 'glossy' : 'matte');
  const LABELS: Record<FinishName, [string, string]> = {
    matte: ['Matte', 'Flat and calm'],
    glossy: ['Glossy', 'Glass, depth and sheen'],
  };

  function choose(finish: FinishName): void {
    applyFinish(finish); // Right away here; the browser applies it to every other window and page.
    void setPref('appearance.finish', finish);
  }
</script>

{#if pref}
  <div class="row" id="finish">
    <div class="text">
      <span class="label" id="finish-label">Finish</span>
      <span class="hint">How surfaces look in either theme: the sidebar, the window frame and Veyra's own pages.</span>
    </div>
    <div class="finishes" role="radiogroup" aria-labelledby="finish-label">
      {#each FINISHES as f (f)}
        <label class="option" class:selected={value === f}>
          <input type="radio" name="finish" value={f} checked={value === f} disabled={!pref.editable} onchange={() => choose(f)} />
          <span class="pv pv-{f}" aria-hidden="true">
            <span class="side"><i></i><i class="on"></i><i></i></span>
            <span class="main"><span class="sheet"><i></i><i></i></span></span>
          </span>
          <span class="name">{LABELS[f][0]}</span>
          <span class="desc">{LABELS[f][1]}</span>
        </label>
      {/each}
    </div>
  </div>
{/if}

<style>
  /* Same geometry as the other rows of the Appearance card (Settings.svelte .row.column). */
  .row {
    display: flex;
    flex-direction: column;
    gap: var(--space-3);
    min-height: 52px;
    padding: var(--space-3) var(--space-4);
    scroll-margin-top: 76px;
  }
  /* The card's row separators (Settings.svelte's .row + .row does not reach across components). */
  .row:not(:first-child) {
    border-top: var(--border-w) solid var(--border);
  }
  .row:not(:last-child) {
    border-bottom: var(--border-w) solid var(--border);
  }
  .text {
    display: flex;
    flex-direction: column;
    gap: 2px;
  }
  .label {
    font-weight: var(--weight-medium);
  }
  .finishes {
    display: grid;
    grid-template-columns: repeat(2, minmax(0, 1fr));
    gap: var(--space-3);
  }
  .option {
    display: grid;
    grid-template-columns: 1fr;
    gap: 2px;
    padding: var(--space-2) var(--space-2) var(--space-3);
    border-radius: var(--radius-lg);
    box-shadow: inset 0 0 0 var(--border-w) var(--border-strong);
    text-align: center;
  }
  .option:hover {
    background: var(--surface-hover);
  }
  .option.selected {
    box-shadow: inset 0 0 0 var(--focus-w) var(--accent);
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
    font-weight: var(--weight-medium);
  }
  .desc {
    color: var(--text-secondary);
    font-size: var(--text-sm);
  }

  /* Previews: a sidebar (three tabs, the middle one active) and a page with a card, in the current theme. */
  .pv {
    position: relative;
    display: flex;
    height: 72px;
    overflow: hidden;
    border-radius: var(--radius-md);
    background: var(--bg);
    box-shadow: inset 0 0 0 var(--border-w) var(--border);
  }
  .side {
    display: flex;
    flex-direction: column;
    gap: 5px;
    width: 32%;
    padding: 10px 8px;
    box-shadow: inset -1px 0 var(--border);
  }
  .side i {
    height: 9px;
    border-radius: 3px;
  }
  .side i:not(.on) {
    width: 80%;
    background: var(--surface-pressed);
  }
  .side .on {
    background: var(--tab-active);
    box-shadow: inset 2px 0 var(--accent);
  }
  .main {
    flex: 1;
    padding: 10px;
  }
  .sheet {
    display: flex;
    flex-direction: column;
    gap: 6px;
    height: 100%;
    padding: 9px 10px;
    border-radius: 5px;
    background: var(--surface);
    box-shadow: inset 0 0 0 var(--border-w) var(--border);
  }
  .sheet i {
    height: 6px;
    border-radius: 3px;
    background: var(--accent);
  }
  .sheet i + i {
    width: 60%;
    background: var(--border-strong);
  }

  /* Glossy: light from above, a glass sheet with a top highlight and a soft shadow, a glowing active tab. */
  .pv-glossy {
    background:
      radial-gradient(120% 60% at 0 0, color-mix(in oklab, var(--accent) 16%, transparent), transparent 70%),
      linear-gradient(
        180deg,
        light-dark(color-mix(in oklab, var(--bg), #fff 75%), color-mix(in oklab, var(--bg) 88%, var(--accent))),
        var(--bg) 85%
      );
  }
  .pv-glossy .side .on {
    background-image: linear-gradient(180deg, light-dark(rgb(255 255 255 / 0.7), rgb(255 255 255 / 0.14)), transparent);
    box-shadow:
      inset 2px 0 var(--accent),
      inset 0 0 0 1px color-mix(in oklab, var(--accent) 30%, transparent),
      0 0 8px color-mix(in oklab, var(--accent) 35%, transparent);
  }
  .pv-glossy .sheet {
    background-color: color-mix(in oklab, var(--surface) 78%, transparent);
    background-image: linear-gradient(
      180deg,
      light-dark(rgb(255 255 255 / 0.9), rgb(255 255 255 / 0.08)),
      transparent 55%,
      light-dark(rgb(19 18 26 / 0.04), rgb(0 0 0 / 0.14))
    );
    box-shadow:
      inset 0 1px 0 light-dark(#fff, rgb(255 255 255 / 0.12)),
      inset 0 0 0 1px light-dark(rgb(19 18 26 / 0.08), rgb(255 255 255 / 0.07)),
      0 6px 14px -6px light-dark(rgb(19 18 26 / 0.3), rgb(0 0 0 / 0.7));
  }

  @media (max-width: 480px) {
    .finishes {
      grid-template-columns: 1fr;
    }
  }
  @media (forced-colors: active) {
    .option.selected {
      outline: 2px solid Highlight;
    }
  }
</style>
