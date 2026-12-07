<script lang="ts">
  // Settings > Appearance > Colors (THM-014): Veyra's color palette. Twelve presets (light and dark accents, three
  // with a gradient) or a custom one: an accent color, an optional gradient of 2-3 stops with an angle (on accents
  // and/or as a light wash over the backgrounds) and how much of the hue the neutral surfaces take. Every color is
  // derived in lib/palette.ts (OKLCH, AA checked; this page says when it moved a color so text stays readable) and
  // stored as one string pref, appearance.palette, which the browser checks, syncs and serves every veyra:// page
  // with (public/palette.css). Part of the Appearance section's lazy chunk, out of the page's startup bundle.
  import { prefs } from './prefs.svelte';
  import Slider from '../../lib/controls/Slider.svelte';
  import Switch from '../../lib/controls/Switch.svelte';
  import {
    customSource,
    decodePalette,
    DEFAULT_ID,
    derivePalette,
    encodePalette,
    gradientCss,
    hexToOklch,
    oklchToHex,
    PRESETS,
    presetSource,
    type PaletteSource,
  } from '../../lib/palette';
  import './choice.css';

  const KEY = 'appearance.palette';
  const pref = $derived(prefs.get(KEY));
  const editable = $derived(!!pref?.editable);
  const source = $derived<PaletteSource>(decodePalette(pref?.value) ?? presetSource(PRESETS[0]));
  const isCustom = $derived(source.id === 'custom');
  const result = $derived(derivePalette(source));
  const adjusted = $derived(result.adjusted.light || result.adjusted.dark);

  // Each preset's faces: its window, sheet and accent in either theme (fixed colors: a face shows its palette
  // whatever the current one is).
  const faces = PRESETS.map((p) => {
    const src = presetSource(p);
    const a = derivePalette(src).attrs;
    const grad = (dark: boolean) => gradientCss(['a', 'b', 'c'].map((k) => a[`pg${dark ? 'd' : 'l'}${k}`]).filter(Boolean) as string[], src.angle);
    return {
      p,
      light: { bg: a.pbl, sheet: a.psl, accent: grad(false) || a.pal },
      dark: { bg: a.pbd, sheet: a.psd, accent: grad(true) || a.pad },
    };
  });

  // Writes: the page shows a change at once (crossfading when it is a click), the browser gets it after a short
  // pause (a slider drag sends one value, not hundreds).
  let timer: ReturnType<typeof setTimeout> | undefined;
  function use(src: PaletteSource, fade: boolean): void {
    const spec = encodePalette(src);
    const show = () => prefs.apply(KEY, spec);
    const doc = document as Document & { startViewTransition?: (cb: () => void) => unknown };
    if (fade && doc.startViewTransition && !matchMedia('(prefers-reduced-motion: reduce)').matches) doc.startViewTransition(show);
    else show();
    clearTimeout(timer);
    timer = setTimeout(() => {
      timer = undefined;
      void prefs.set(KEY, spec);
    }, fade ? 0 : 250);
  }
  $effect(() => () => {
    // Leaving the section: what is pending goes now.
    if (timer !== undefined) {
      clearTimeout(timer);
      void prefs.set(KEY, String(prefs.get(KEY)?.value ?? ''));
    }
  });

  const custom = (patch: Partial<PaletteSource>, fade = false) =>
    use({ ...source, id: 'custom', ...patch, ...(patch.light ? { dark: customSource(patch.light).dark } : {}) }, fade);
  function chooseCustom(): void {
    if (isCustom) return;
    use(customSource(source.light, { stops: source.stops, angle: source.angle, accentGradient: source.accentGradient, surfaceGradient: source.surfaceGradient, intensity: source.intensity }), true);
  }
  // A second stop for a new gradient: the accent's hue turned by 60 degrees.
  function shifted(hex: string, deg: number): string {
    const o = hexToOklch(hex);
    return o ? oklchToHex({ ...o, h: (o.h + deg) % 360 }) : hex;
  }
  function setGradient(on: boolean): void {
    custom(on ? { stops: [source.light, shifted(source.light, 60)], accentGradient: true, surfaceGradient: true } : { stops: [], accentGradient: false, surfaceGradient: false }, true);
  }
  function setStop(i: number, hex: string): void {
    const stops = [...source.stops];
    stops[i] = hex;
    custom({ stops });
  }
  const preview = $derived(gradientCss(source.stops, source.angle));
  const value = (e: Event) => (e.currentTarget as HTMLInputElement).value;
</script>

{#if pref}
  <h3>Colors</h3>
  <div class="card">
    <div class="row column" id="palette">
      <div class="text">
        <span class="label" id="palette-label">Color palette</span>
        <span class="hint">The accent and the tint of the sidebar, the window frame, menus and Veyra's pages, in both themes.</span>
      </div>
      <div class="palettes" role="radiogroup" aria-labelledby="palette-label">
        {#each faces as f (f.p.id)}
          <label class="opt" class:selected={source.id === f.p.id}>
            <input
              type="radio"
              name="palette"
              value={f.p.id}
              checked={source.id === f.p.id}
              disabled={!editable}
              onchange={() => use(presetSource(f.p), true)}
            />
            <span class="opt-face pal-face" aria-hidden="true">
              {#each [f.light, f.dark] as t, i (i)}
                <span class="half" style:background={t.bg}>
                  <span class="sheet" style:background={t.sheet}><i style:background={t.accent}></i><b></b></span>
                </span>
              {/each}
            </span>
            <span class="opt-name">{f.p.name}</span>
          </label>
        {/each}
        <label class="opt" class:selected={isCustom}>
          <input type="radio" name="palette" value="custom" checked={isCustom} disabled={!editable} onchange={chooseCustom} />
          <span class="opt-face pal-face custom-face" aria-hidden="true" style:--sw={isCustom ? preview || source.light : ''}></span>
          <span class="opt-name">Custom</span>
        </label>
      </div>

      {#if isCustom}
        <div class="custom" role="group" aria-label="Custom palette">
          <div class="line">
            <label for="pal-accent">Accent</label>
            <input id="pal-accent" class="swatch" type="color" value={source.light} disabled={!editable} oninput={(e) => custom({ light: value(e) })} />
            <span class="note">The dark theme uses a lighter step of the same hue.</span>
          </div>
          <div class="line">
            <label for="pal-gradient">Gradient</label>
            <Switch id="pal-gradient" checked={source.stops.length >= 2} disabled={!editable} onchange={(e) => setGradient(e.currentTarget.checked)} />
            {#if preview}<span class="bar" style:background={preview} aria-hidden="true"></span>{/if}
          </div>
          {#if source.stops.length >= 2}
            <div class="line">
              <span class="lab" id="pal-stops">Stops</span>
              <span class="stops" role="group" aria-labelledby="pal-stops">
                {#each source.stops as stop, i (i)}
                  <input class="swatch" type="color" value={stop} aria-label={`Stop ${i + 1}`} disabled={!editable} oninput={(e) => setStop(i, value(e))} />
                {/each}
                {#if source.stops.length < 3}
                  <button type="button" class="button" disabled={!editable} onclick={() => custom({ stops: [...source.stops, shifted(source.stops.at(-1)!, 50)] }, true)}>Add a stop</button>
                {:else}
                  <button type="button" class="button" disabled={!editable} onclick={() => custom({ stops: source.stops.slice(0, 2) }, true)}>Remove the third</button>
                {/if}
              </span>
            </div>
            <div class="line">
              <label for="pal-angle">Angle</label>
              <Slider id="pal-angle" class="pal-slider" min={0} max={360} step={5} value={source.angle} valuetext={`${source.angle} degrees`} disabled={!editable} oninput={(e) => custom({ angle: e.currentTarget.valueAsNumber })} />
              <output for="pal-angle">{source.angle}°</output>
            </div>
            <div class="line">
              <span class="lab">Use it on</span>
              <span class="toggles">
                <label><Switch checked={source.accentGradient} disabled={!editable} onchange={(e) => custom({ accentGradient: e.currentTarget.checked }, true)} /> Accents</label>
                <label><Switch checked={source.surfaceGradient} disabled={!editable} onchange={(e) => custom({ surfaceGradient: e.currentTarget.checked }, true)} /> Backgrounds</label>
              </span>
            </div>
          {/if}
        </div>
      {/if}

      <div class="line intensity">
        <label for="pal-intensity">Tint</label>
        <span class="end" aria-hidden="true">Gray</span>
        <Slider
          id="pal-intensity"
          class="pal-slider"
          value={source.intensity}
          valuetext={`${source.intensity} of 100`}
          disabled={!editable}
          oninput={(e) => custom({ intensity: e.currentTarget.valueAsNumber })}
        />
        <span class="end" aria-hidden="true">Colorful</span>
        <output for="pal-intensity">{source.intensity}</output>
      </div>
      <p class="status" aria-live="polite">
        {#if adjusted}
          Adjusted for readability: a color was made {result.adjusted.light && result.adjusted.dark ? 'darker in the light theme and lighter in the dark theme' : result.adjusted.light ? 'a little darker in the light theme' : 'a little lighter in the dark theme'} so text on it meets WCAG AA (4.5:1).
        {:else}
          Every color meets WCAG AA contrast for text.
        {/if}
      </p>
      <div class="foot">
        <button type="button" class="button" disabled={!editable || source.id === DEFAULT_ID} onclick={() => use(presetSource(PRESETS[0]), true)}>Reset to Indigo</button>
      </div>
    </div>
  </div>
{/if}

<style>
  .palettes {
    display: grid;
    grid-template-columns: repeat(auto-fill, minmax(104px, 1fr));
    gap: var(--space-4) var(--space-3);
  }
  .pal-face {
    position: relative;
    display: flex;
    height: 58px;
    overflow: hidden;
  }
  .half {
    display: flex;
    flex: 1;
    align-items: center;
    justify-content: center;
    padding: 8px 6px;
  }
  .sheet {
    display: grid;
    width: 100%;
    gap: 5px;
    padding: 6px;
    border-radius: 6px;
  }
  .sheet i {
    height: 8px;
    border-radius: 4px;
  }
  .sheet b {
    width: 70%;
    height: 4px;
    border-radius: 2px;
    background: currentColor;
    opacity: 0.18;
  }
  .half + .half .sheet b {
    color: #fff;
  }
  .custom-face {
    background: var(--sw, conic-gradient(from 200deg, #e5484d, #f5a524, #30a46c, #0b63b6, #8a3fb8, #e5484d));
  }
  .custom {
    display: grid;
    gap: var(--space-2);
    margin-top: var(--space-3);
    padding: var(--space-3) var(--space-4);
    border-radius: var(--st-radius-inner, var(--radius-lg));
    background: var(--st-inset);
  }
  .line {
    display: flex;
    flex-wrap: wrap;
    align-items: center;
    gap: var(--space-3);
    min-height: 32px;
  }
  .line > label:first-child,
  .lab {
    width: 6.5em;
    font-weight: var(--weight-medium);
  }
  .swatch {
    width: 36px;
    height: 26px;
    padding: 0;
    border: var(--border-w) solid var(--border-strong);
    border-radius: var(--radius-sm);
    background: none;
    cursor: pointer;
  }
  .note,
  .end,
  .status {
    color: var(--text-secondary);
    font-size: var(--text-sm);
  }
  .bar {
    flex: 1;
    min-width: 80px;
    height: 10px;
    border-radius: 5px;
  }
  .stops,
  .toggles {
    display: flex;
    flex-wrap: wrap;
    align-items: center;
    gap: var(--space-2) var(--space-4);
  }
  .toggles label {
    display: inline-flex;
    align-items: center;
    gap: var(--space-2);
  }
  .line :global(.pal-slider) {
    flex: 1;
    min-width: 80px;
  }
  .intensity {
    margin-top: var(--space-3);
  }
  output {
    min-width: 2.5em;
    color: var(--text-secondary);
    font-variant-numeric: tabular-nums;
    text-align: right;
  }
  .status {
    margin: var(--space-2) 0 0;
  }
  .foot {
    display: flex;
    justify-content: flex-end;
  }
</style>
