<script lang="ts">
  // Customize panel (NTP-003 styles and tweaks, NTP-004 widgets). A modal side sheet with a clear backdrop so
  // every change shows live on the page behind it; each change is saved at once (newtab.setConfig).
  import { BACKGROUNDS, type Background, type Config, type ConfigPatch, type Style } from './api';
  import Glyph from './Glyph.svelte';

  let {
    config,
    onChange,
    onClose,
    widgets,
  }: {
    config: Config;
    onChange: (patch: ConfigPatch) => void;
    onClose: () => void;
    /** False when the session feature is missing: the widget toggle is hidden. */
    widgets: boolean;
  } = $props();

  let dialog: HTMLDialogElement | undefined = $state();
  $effect(() => {
    dialog?.showModal();
  });

  const STYLE_LABELS: Record<Style, string> = { search: 'Search', minimal: 'Minimal', clock: 'Clock' };
  const BG_LABELS: Record<Background, string> = {
    none: 'None',
    dusk: 'Dusk',
    ocean: 'Ocean',
    forest: 'Forest',
    ember: 'Ember',
    graphite: 'Graphite',
  };

  const style = $derived(config.style);
  const tiles = $derived(style === 'clock' ? config.clock : config.search);
  const background = $derived(config[style].background);

  const tweak = (patch: Record<string, unknown>) => onChange({ [style]: patch } as ConfigPatch);

  let nameTimer = 0;
  function nameInput(event: Event) {
    const value = (event.currentTarget as HTMLInputElement).value;
    clearTimeout(nameTimer);
    nameTimer = window.setTimeout(() => onChange({ greetingName: value.slice(0, 40) }), 400);
  }

  // A click on the backdrop (the <dialog> box itself, outside the panel) closes.
  function backdropClick(event: MouseEvent) {
    if (event.target === dialog) dialog?.close();
  }
</script>

<!-- svelte-ignore a11y_click_events_have_key_events, a11y_no_noninteractive_element_interactions -->
<dialog bind:this={dialog} class="panel nt-customize" aria-labelledby="customize-title" onclose={onClose} onclick={backdropClick}>
  <div class="body">
    <header>
      <h2 id="customize-title">Customize</h2>
      <button type="button" class="icon" aria-label="Close" onclick={() => dialog?.close()}><Glyph name="close" /></button>
    </header>

    <fieldset>
      <legend>Style</legend>
      <div class="styles">
        {#each Object.keys(STYLE_LABELS) as s (s)}
          {@const value = s as Style}
          <label class="style-card">
            <input type="radio" name="style" {value} checked={style === value} onchange={() => onChange({ style: value })} />
            <span class="preview p-{value}" aria-hidden="true"><i></i><i></i><i></i></span>
            <span>{STYLE_LABELS[value]}</span>
          </label>
        {/each}
      </div>
    </fieldset>

    <fieldset>
      <legend>Background</legend>
      <div class="swatches">
        {#each BACKGROUNDS as bg (bg)}
          <label class="swatch-label" title={BG_LABELS[bg]}>
            <input type="radio" name="background" value={bg} checked={background === bg} onchange={() => tweak({ background: bg })} />
            <span class="swatch bg-{bg}" aria-hidden="true"></span>
            <span class="sr-only">{BG_LABELS[bg]}</span>
          </label>
        {/each}
      </div>
    </fieldset>

    {#if style !== 'minimal'}
      <fieldset>
        <legend>Shortcuts</legend>
        <label class="check">
          <input type="checkbox" checked={tiles.shortcuts} onchange={(e) => tweak({ shortcuts: e.currentTarget.checked })} />
          Show shortcuts
        </label>
        <label class="check">
          <input
            type="checkbox"
            checked={tiles.topSites}
            disabled={!tiles.shortcuts}
            onchange={(e) => tweak({ topSites: e.currentTarget.checked })}
          />
          Fill with most visited sites
        </label>
        <div class="row" role="radiogroup" aria-label="Rows">
          <span class="row-label">Rows</span>
          <div class="segmented">
            {#each [1, 2, 3, 4] as n (n)}
              <label>
                <input type="radio" name="rows" value={n} checked={tiles.rows === n} disabled={!tiles.shortcuts} onchange={() => tweak({ rows: n })} />
                <span>{n}</span>
              </label>
            {/each}
          </div>
        </div>
        <div class="row" role="radiogroup" aria-label="Density">
          <span class="row-label">Density</span>
          <div class="segmented">
            {#each ['comfortable', 'compact'] as d (d)}
              <label>
                <input
                  type="radio"
                  name="density"
                  value={d}
                  checked={tiles.density === d}
                  disabled={!tiles.shortcuts}
                  onchange={() => tweak({ density: d })}
                />
                <span>{d === 'compact' ? 'Compact' : 'Comfortable'}</span>
              </label>
            {/each}
          </div>
        </div>
      </fieldset>
    {/if}

    {#if style === 'clock'}
      <fieldset>
        <legend>Clock</legend>
        <label class="check">
          <input type="checkbox" checked={config.clock24h} onchange={(e) => onChange({ clock24h: e.currentTarget.checked })} />
          24-hour time
        </label>
        <label class="check">
          <input type="checkbox" checked={config.clock.seconds} onchange={(e) => tweak({ seconds: e.currentTarget.checked })} />
          Show seconds
        </label>
        <label class="check">
          <input type="checkbox" checked={config.clock.greeting} onchange={(e) => tweak({ greeting: e.currentTarget.checked })} />
          Show greeting
        </label>
        <label class="text">
          <span>Your name (optional)</span>
          <input
            type="text"
            value={config.greetingName}
            maxlength="40"
            autocomplete="off"
            disabled={!config.clock.greeting}
            oninput={nameInput}
          />
        </label>
      </fieldset>
    {/if}

    {#if style !== 'minimal' && widgets}
      <fieldset>
        <legend>Widgets</legend>
        <label class="check">
          <input type="checkbox" checked={config.recentlyClosed} onchange={(e) => onChange({ recentlyClosed: e.currentTarget.checked })} />
          Recently closed
        </label>
      </fieldset>
    {/if}
  </div>
</dialog>

