<script lang="ts">
  // Settings > Appearance > Theme and Accent (THM-007, THM-014, THM-003, THM-004). The theme: Veyra's own look or a
  // built-in one (lib/themes.ts: neutrals, ink, hairlines, its own accent), each with a light and a dark face, shown
  // as live previews drawn in its real colors. The accent: the theme's own, the system's (Windows / macOS accent,
  // derived again by the browser whenever the OS changes it), twelve presets (three with a gradient) or a custom one:
  // a color, an optional gradient of 2-3 stops with an angle (on accents and/or as a light wash over the backgrounds)
  // and, on Veyra's own theme, how much of the hue the neutral surfaces take. Every color is derived in lib/palette.ts
  // (OKLCH, AA checked; this page says when it moved a color so text stays readable) and stored as one string pref,
  // appearance.palette, which the browser checks, syncs and serves every veyra:// page with (public/palette.css).
  // Part of the Appearance section's lazy chunk, out of the page's startup bundle.
  import { prefs } from './prefs.svelte';
  import { api } from './api';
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
    systemSource,
    withTheme,
    type PaletteSource,
  } from '../../lib/palette';
  import { DEFAULT_THEME, THEMES, themeById } from '../../lib/themes';
  import './choice.css';

  const KEY = 'appearance.palette';
  const osName = /mac/i.test(navigator.platform) ? 'Mac' : 'Windows settings';
  const pref = $derived(prefs.get(KEY));
  const editable = $derived(!!pref?.editable);
  const source = $derived<PaletteSource>(decodePalette(pref?.value) ?? presetSource(PRESETS[0]!));
  const themeId = $derived(source.theme ?? DEFAULT_THEME);
  const theme = $derived(themeById(themeId)!);
  const isCustom = $derived(source.id === 'custom');
  const result = $derived(derivePalette(source));
  const adjusted = $derived(result.adjusted.light || result.adjusted.dark);

  // The previews show the face the page shows now (light or dark), and follow a switch.
  // An explicit Light or Dark (<html data-theme>) wins over the OS preference, as in styles/tokens.css.
  const root = document.documentElement;
  const darkQuery = matchMedia('(prefers-color-scheme: dark)');
  const isDark = () => root.dataset.theme === 'dark' || (root.dataset.theme !== 'light' && darkQuery.matches);
  let dark = $state(isDark());
  $effect(() => {
    const on = () => (dark = isDark());
    const mo = new MutationObserver(on);
    mo.observe(root, { attributes: true, attributeFilter: ['data-theme'] });
    darkQuery.addEventListener('change', on);
    return () => {
      mo.disconnect();
      darkQuery.removeEventListener('change', on);
    };
  });

  // THM-004: the OS accent, as the browser reads it (absent on systems without one).
  let systemAccent = $state<string | undefined>();
  void api.look().then(
    (r) => (systemAccent = typeof r?.systemAccent === 'string' && /^#[0-9a-f]{6}$/.test(r.systemAccent) ? r.systemAccent : undefined),
    () => {},
  );

  // Each accent's faces on the current theme: its window, sheet and accent in either face (fixed colors: a face shows
  // its accent whatever the current one is).
  function facesOf(src: PaletteSource) {
    const a = derivePalette(src).attrs;
    const grad = (d: boolean) => gradientCss(['a', 'b', 'c'].map((k) => a[`pg${d ? 'd' : 'l'}${k}`]).filter(Boolean) as string[], src.angle);
    return {
      light: { bg: a.pbl, sheet: a.psl, accent: (src.accentGradient && grad(false)) || a.pal },
      dark: { bg: a.pbd, sheet: a.psd, accent: (src.accentGradient && grad(true)) || a.pad },
    };
  }
  const themed = (src: PaletteSource): PaletteSource => (themeId === DEFAULT_THEME ? src : { ...src, theme: themeId });
  const accents = $derived([
    ...(themeId === DEFAULT_THEME ? [] : [{ id: 'theme', name: 'Theme', src: withTheme(presetSource(PRESETS[0]!), themeId) }]),
    ...(systemAccent ? [{ id: 'system', name: 'System', src: themed(systemSource(source, systemAccent)) }] : []),
    ...PRESETS.map((p) => ({ id: p.id, name: p.name, src: themed(presetSource(p)) })),
  ].map((o) => ({ ...o, faces: facesOf(o.src) })));
  // Veyra's own theme with Indigo is the same as "Theme" on it.
  const chosen = $derived(source.id === 'theme' && themeId === DEFAULT_THEME ? DEFAULT_ID : source.id);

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
    use(themed(customSource(source.light, { stops: source.stops, angle: source.angle, accentGradient: source.accentGradient, surfaceGradient: source.surfaceGradient, intensity: source.intensity })), true);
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
  <h3>Theme</h3>
  <div class="card">
    <div class="row column" id="color-theme">
      <div class="text">
        <span class="label" id="color-theme-label">Theme</span>
        <span class="hint">The colors of the sidebar, the window frame, menus and Veyra's pages. Each has a light and a dark face.</span>
      </div>
      <div class="themes" role="radiogroup" aria-labelledby="color-theme-label">
        {#each THEMES as t (t.id)}
          {@const c = dark ? t.dark : t.light}
          <label class="opt" class:selected={themeId === t.id}>
            <input type="radio" name="color-theme" value={t.id} checked={themeId === t.id} disabled={!editable} onchange={() => use(withTheme(source, t.id), true)} />
            <span class="opt-face tp" aria-hidden="true" style:--tb={c.bg} style:--ts={c.surface} style:--tt={c.tab} style:--tx={c.text} style:--ty={c.text2} style:--ta={c.accent}>
              <span class="tp-side"><i class="tp-tab"></i><i></i><i></i><i></i></span>
              <span class="tp-page"><b class="tp-h"></b><b></b><b class="tp-short"></b><b class="tp-btn"></b></span>
            </span>
            <span class="opt-name">{t.name}</span>
            <span class="opt-desc">{t.blurb}</span>
          </label>
        {/each}
      </div>
    </div>
  </div>

  <h3>Accent</h3>
  <div class="card">
    <div class="row column" id="palette">
      <div class="text">
        <span class="label" id="palette-label">Accent color</span>
        <span class="hint">Marks where you are, the keyboard focus and the main action of a view, in both faces of the theme.</span>
      </div>
      <div class="palettes" role="radiogroup" aria-labelledby="palette-label">
        {#each accents as f (f.id)}
          <label class="opt" class:selected={chosen === f.id}>
            <input type="radio" name="palette" value={f.id} checked={chosen === f.id} disabled={!editable} onchange={() => use(f.src, true)} />
            <span class="opt-face pal-face" aria-hidden="true">
              {#each [f.faces.light, f.faces.dark] as t, i (i)}
                <span class="half" style:background={t.bg}>
                  <span class="sheet" style:background={t.sheet}><i style:background={t.accent}></i><b></b></span>
                </span>
              {/each}
            </span>
            <span class="opt-name">{f.name}</span>
          </label>
        {/each}
        <label class="opt" class:selected={isCustom}>
          <input type="radio" name="palette" value="custom" checked={isCustom} disabled={!editable} onchange={chooseCustom} />
          <span class="opt-face pal-face custom-face" aria-hidden="true" style:--sw={isCustom ? preview || source.light : ''}></span>
          <span class="opt-name">Custom</span>
        </label>
      </div>
      {#if source.id === 'system'}
        <p class="note sys">Follows the accent color of your {osName}; Veyra adjusts it for readability on this theme.</p>
      {/if}

      {#if isCustom}
        <div class="custom" role="group" aria-label="Custom accent">
          <div class="line">
            <label for="pal-accent">Accent</label>
            <input id="pal-accent" class="swatch" type="color" value={source.light} disabled={!editable} oninput={(e) => custom({ light: value(e) })} />
            <span class="note">The dark face uses a lighter step of the same hue.</span>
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

      {#if themeId === DEFAULT_THEME}
        <!-- Veyra's own neutrals take a breath of the accent's hue; a built-in theme keeps its own. -->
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
      {/if}
      <p class="status" aria-live="polite">
        {#if adjusted}
          Adjusted for readability: a color was made {result.adjusted.light && result.adjusted.dark ? 'darker in the light face and lighter in the dark face' : result.adjusted.light ? 'a little darker in the light face' : 'a little lighter in the dark face'} so text on it meets WCAG AA (4.5:1).
        {:else}
          Every color meets WCAG AA contrast for text.
        {/if}
      </p>
      <div class="foot">
        <button type="button" class="button" disabled={!editable || chosen === (themeId === DEFAULT_THEME ? DEFAULT_ID : 'theme')} onclick={() => use(withTheme(presetSource(PRESETS[0]!), themeId), true)}>
          {themeId === DEFAULT_THEME ? 'Reset to Indigo' : `Use ${theme.name}'s accent`}
        </button>
      </div>
    </div>
  </div>
{/if}

<style>
  /* Theme cards: a small window in the theme's real colors (sidebar with the active tab's sheet and marker, a page
     with a title, text and the accent button). */
  .themes {
    display: grid;
    grid-template-columns: repeat(auto-fill, minmax(150px, 1fr));
    gap: var(--space-5) var(--space-4);
  }
  .themes .opt {
    align-content: start;
  }
  .tp {
    display: flex;
    height: 84px;
    overflow: hidden;
    background: var(--tb);
  }
  .tp-side {
    display: grid;
    align-content: start;
    gap: 4px;
    width: 34%;
    padding: 10px 6px;
  }
  .tp-side i {
    height: 9px;
    border-radius: 3px;
    background: color-mix(in srgb, var(--tx) 12%, transparent);
  }
  .tp-side i:nth-child(n + 3) {
    width: 78%;
  }
  .tp-side .tp-tab {
    height: 12px;
    background: var(--tt);
    box-shadow:
      inset 2px 0 0 var(--ta),
      0 0 0 0.5px color-mix(in srgb, var(--tx) 14%, transparent),
      0 1px 2px color-mix(in srgb, #000 12%, transparent);
  }
  .tp-page {
    display: grid;
    flex: 1;
    align-content: start;
    gap: 5px;
    margin: 6px 6px 6px 0;
    padding: 10px;
    border-radius: 6px;
    background: var(--ts);
    box-shadow: 0 0 0 0.5px color-mix(in srgb, var(--tx) 12%, transparent);
  }
  .tp-page b {
    height: 4px;
    border-radius: 2px;
    background: var(--ty);
    opacity: 0.7;
  }
  .tp-page .tp-h {
    width: 62%;
    height: 6px;
    margin-bottom: 2px;
    background: var(--tx);
    opacity: 1;
  }
  .tp-page .tp-short {
    width: 70%;
  }
  .tp-page .tp-btn {
    width: 40%;
    height: 10px;
    margin-top: 4px;
    border-radius: 5px;
    background: var(--ta);
    opacity: 1;
  }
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
  .sys {
    margin: var(--space-3) 0 0;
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
