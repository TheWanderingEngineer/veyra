<script lang="ts">
  // Customize panel (NTP-003 styles and tweaks, NTP-004 widgets). A modal side sheet with a clear backdrop so every
  // change shows live on the page behind it; each change is saved at once (newtab.setConfig), sliders on release
  // (they preview while dragging). Loaded on first use with its own stylesheet; the animated thumbnails come from
  // the scenes chunk (one small WebGL context draws them all; the hovered one animates). The live backgrounds row
  // (live/LiveSection.svelte) shows the clip in use and opens the library of downloadable video loops (NTP-006).
  import {
    ANALOG_FACES,
    ANIMATED_BACKGROUNDS,
    BLUR_MAX,
    BRIGHTNESS_MAX,
    BRIGHTNESS_MIN,
    DIGITAL_FACES,
    DIM_MAX,
    STATIC_BACKGROUNDS,
    STYLES,
    defaultConfig,
    isAnimated,
    isLive,
    type AnimatedBackground,
    type Background,
    type ClockFace,
    type Config,
    type ConfigPatch,
    type Style,
  } from './config';
  import Face from './clock/Face.svelte';
  import { previewTime } from './clock/model';
  import Glyph from './Glyph.svelte';
  import Segmented from '../../lib/controls/Segmented.svelte';
  import Slider from '../../lib/controls/Slider.svelte';
  import Switch from '../../lib/controls/Switch.svelte';
  import LiveSection from './live/LiveSection.svelte';
  import type { ThumbRenderer } from './scenes/runner';

  let {
    config,
    wallpaper,
    isPrivate,
    onChange,
    onPreview,
    onWallpaper,
    onClose,
    widgets,
  }: {
    config: Config;
    /** The stored image (data: URL), if any. */
    wallpaper: string | null;
    isPrivate: boolean;
    onChange: (patch: ConfigPatch) => void;
    /** Applies a patch locally without saving (slider drag). */
    onPreview: (patch: ConfigPatch) => void;
    onWallpaper: (image: string | null) => void;
    onClose: () => void;
    /** False when the session feature is missing: the recently closed toggle is hidden. */
    widgets: boolean;
  } = $props();

  let dialog: HTMLDialogElement | undefined = $state();
  $effect(() => {
    dialog?.showModal();
  });

  const STYLE_LABELS: Record<Style, string> = {
    search: 'Search',
    minimal: 'Minimal',
    clock: 'Clock',
    pomodoro: 'Focus',
    dashboard: 'Dashboard',
    zen: 'Zen',
    split: 'Split',
    agenda: 'Agenda',
    cinema: 'Cinema',
  };
  // Pieces of each layout's little drawing (CSS below).
  const PREVIEW_PARTS: Record<Style, number> = { search: 3, minimal: 3, clock: 3, pomodoro: 3, dashboard: 4, zen: 2, split: 4, agenda: 4, cinema: 1 };
  const FACE_LABELS: Record<ClockFace, string> = {
    default: 'Classic',
    stack: 'Stacked',
    bold: 'Bold',
    flip: 'Flip',
    terminal: 'Terminal',
    soft: 'Soft',
    minimal: 'Minimal',
    classic: 'Numerals',
    railway: 'Railway',
    ring: 'Neon ring',
    glass: 'Glass',
  };
  const sample = previewTime();
  const LABELS: Record<Exclude<Background, 'image'>, string> = {
    none: 'None',
    dusk: 'Dusk',
    ocean: 'Ocean',
    forest: 'Forest',
    ember: 'Ember',
    graphite: 'Graphite',
    mist: 'Mist',
    dune: 'Dune',
    midnight: 'Midnight',
    linen: 'Linen',
    aurora: 'Aurora',
    flow: 'Pastel flow',
    bokeh: 'Soft lights',
    night: 'Night sky',
    rain: 'Rain on glass',
    snow: 'Snowfall',
    fireflies: 'Fireflies',
    clouds: 'Dusk clouds',
    lava: 'Lava lamp',
    waves: 'Waves',
    embers: 'Campfire',
    lagoon: 'Lagoon',
    sage: 'Sage',
    plum: 'Plum',
  };

  const style = $derived(config.style);
  // Layouts with the full set of tile tweaks; the Dashboard has the two switches only.
  const fullTiles = $derived(style === 'search' || style === 'clock' || style === 'split');
  const tiles = $derived(
    style === 'clock' || style === 'split'
      ? config[style]
      : style === 'dashboard'
        ? { ...config.search, shortcuts: config.dashboard.shortcuts, topSites: config.dashboard.topSites }
        : config.search,
  );
  const showsTiles = $derived(fullTiles || style === 'dashboard');
  // Layouts that show a clock, the ones whose clock size can change, the ones with a greeting, the ones with widgets.
  const hasClock = $derived(
    style === 'clock' || style === 'pomodoro' || style === 'dashboard' || style === 'split' || (style === 'zen' && config.zen.time),
  );
  const sized = $derived(style === 'clock' || style === 'pomodoro' || style === 'split');
  const greetingOf = $derived(style === 'clock' || style === 'dashboard' || style === 'split' ? config[style].greeting : null);
  const widgetsOn = $derived(style !== 'minimal' && style !== 'pomodoro' && style !== 'zen' && style !== 'cinema');
  const background = $derived(config[style].background);
  // Scenes and live videos (both move: blur and motion apply).
  const animated = $derived(isAnimated(background) || isLive(background));
  const detailed = $derived(animated || background === 'image');

  const tweak = (patch: Record<string, unknown>) => onChange({ [style]: patch } as ConfigPatch);
  const pick = (bg: Background) => tweak({ background: bg });
  // The reading list and meters widgets (Extras.svelte, their own chunk) take a switch at once.
  const extra = (w: { readingList?: boolean; meters?: boolean }) => {
    onChange({ widgets: w });
    dispatchEvent(new CustomEvent('veyra:widgets', { detail: w }));
  };
  // A live clip may be chosen later (once downloaded): the change is made now, for the style shown now.
  function pickFor(bg: Background) {
    const patch = { [style]: { background: bg } } as ConfigPatch;
    const change = onChange;
    return () => change(patch);
  }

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

  const reducedMotion = matchMedia('(prefers-reduced-motion: reduce)').matches;

  // ---------------------------------------------------------------------------------------------------------
  // Animated thumbnails

  let thumbs: ThumbRenderer | null = null;
  const canvases: Partial<Record<AnimatedBackground, HTMLCanvasElement>> = {};
  let thumbsOk = $state(true);

  $effect(() => {
    let cancelled = false;
    import('./scenes/runner').then((m) => {
      if (cancelled) return;
      thumbs = new m.ThumbRenderer();
      thumbsOk = thumbs.ok;
      for (const id of ANIMATED_BACKGROUNDS) {
        const c = canvases[id];
        if (c && !thumbs.still(c, id)) thumbsOk = false;
      }
    });
    // "Pastel flow" has light and dark versions: redraw the stills when the theme changes.
    const scheme = matchMedia('(prefers-color-scheme: dark)');
    const redraw = () => {
      for (const id of ANIMATED_BACKGROUNDS) {
        const c = canvases[id];
        if (c) thumbs?.still(c, id);
      }
    };
    scheme.addEventListener('change', redraw);
    return () => {
      cancelled = true;
      scheme.removeEventListener('change', redraw);
      thumbs?.destroy();
      thumbs = null;
    };
  });

  function hover(id: AnimatedBackground, on: boolean) {
    const c = canvases[id];
    if (!thumbs || !c) return;
    if (on) thumbs.animate(c, id);
    else {
      thumbs.stop();
      thumbs.still(c, id);
    }
  }

  function thumb(node: HTMLCanvasElement, id: AnimatedBackground) {
    canvases[id] = node;
    thumbs?.still(node, id);
    return { destroy: () => delete canvases[id] };
  }

  // ---------------------------------------------------------------------------------------------------------
  // Your own image

  let fileInput: HTMLInputElement | undefined = $state();
  let busy = $state(false);
  let imageError = $state('');

  async function chooseFile(event: Event) {
    const input = event.currentTarget as HTMLInputElement;
    const file = input.files?.[0];
    input.value = '';
    if (!file) return;
    busy = true;
    imageError = '';
    try {
      const m = await import('./wallpaper');
      const image = await m.processImage(file);
      await m.uploadImage(image);
      onWallpaper(image.dataUrl);
      onChange({ [style]: { background: 'image' }, backdrop: { imageTone: image.tone } } as ConfigPatch);
    } catch (e) {
      imageError = e instanceof Error && !('code' in e) ? e.message : 'Could not save the image.';
    } finally {
      busy = false;
    }
  }

  async function removeImage() {
    busy = true;
    imageError = '';
    try {
      await (await import('./wallpaper')).removeImage();
      onWallpaper(null);
      const patch: ConfigPatch = {};
      for (const s of STYLES) {
        if (config[s].background === 'image') (patch as Record<string, unknown>)[s] = { background: 'none' };
      }
      if (Object.keys(patch).length) onChange(patch);
    } catch {
      imageError = 'Could not remove the image.';
    } finally {
      busy = false;
    }
  }

  function resetLook() {
    const d = defaultConfig();
    onChange({
      layout: d.layout,
      backdrop: { ...d.backdrop, imageTone: config.backdrop.imageTone },
      tiles: d.tiles,
      clock: { weight: d.clock.weight, size: d.clock.size },
      clockFace: d.clockFace,
    });
  }

  const percent = (v: number) => `${v}%`;
</script>

{#snippet segmented<T extends string | number>(
  label: string,
  name: string,
  options: readonly (readonly [T, string])[],
  value: T,
  onpick: (v: T) => void,
  disabled = false,
)}
  <div class="row">
    <span class="row-label" class:off={disabled} id="seg-{name}">{label}</span>
    <Segmented {name} {options} {value} onchange={onpick} {disabled} labelledby="seg-{name}" />
  </div>
{/snippet}

{#snippet slider(label: string, value: number, min: number, max: number, show: (v: number) => string, key: keyof Config['backdrop'])}
  <label class="slider">
    <span class="slider-head"><span>{label}</span><output>{show(value)}</output></span>
    <Slider
      {min}
      {max}
      {value}
      oninput={(e) => onPreview({ backdrop: { [key]: Number(e.currentTarget.value) } })}
      onchange={(e) => onChange({ backdrop: { [key]: Number(e.currentTarget.value) } })}
    />
  </label>
{/snippet}

{#snippet toggle(label: string, checked: boolean, onflip: (v: boolean) => void, disabled = false)}
  <label class="check">
    <span>{label}</span>
    <Switch {checked} {disabled} onchange={(e) => onflip(e.currentTarget.checked)} />
  </label>
{/snippet}

<!-- svelte-ignore a11y_click_events_have_key_events, a11y_no_noninteractive_element_interactions -->
<dialog bind:this={dialog} class="panel" aria-labelledby="customize-title" onclose={onClose} onclick={backdropClick}>
  <!-- .head: not one of the pages' sticky headers, which the finishes tint (public/finish.css). -->
  <header class="head">
    <h2 id="customize-title">Customize</h2>
    <button type="button" class="icon" aria-label="Close" onclick={() => dialog?.close()}><Glyph name="close" /></button>
  </header>

  <div class="body">
    <section aria-labelledby="sec-layout">
      <h3 id="sec-layout">Layout</h3>
      <div class="styles" role="radiogroup" aria-label="Style">
        {#each STYLES as value (value)}
          <label class="style-card">
            <input type="radio" name="style" {value} checked={style === value} onchange={() => onChange({ style: value })} />
            <span class="preview p-{value}" aria-hidden="true">{#each { length: PREVIEW_PARTS[value] } as _, i (i)}<i></i>{/each}</span>
            <span>{STYLE_LABELS[value]}</span>
          </label>
        {/each}
      </div>
      {#if style === 'search' || style === 'clock'}
        <div class="group">
          {@render segmented('Position', 'align', [['top', 'Top'], ['center', 'Center']] as const, config.layout.align, (v) =>
            onChange({ layout: { align: v } }),
          )}
          {#if style === 'search'}
            {@render segmented(
              'Search box',
              'searchbox',
              [['solid', 'Solid'], ['glass', 'Glass'], ['outline', 'Outline']] as const,
              config.layout.searchBox,
              (v) => onChange({ layout: { searchBox: v } }),
            )}
          {/if}
        </div>
      {:else if style === 'pomodoro'}
        <div class="group">
          {@render segmented('Focus', 'pomo-min', [[15, '15 min'], [25, '25'], [45, '45'], [60, '60']] as const, config.pomodoro.minutes, (v) =>
            tweak({ minutes: v }),
          )}
          {@render segmented('Break', 'pomo-break', [[5, '5 min'], [10, '10'], [15, '15']] as const, config.pomodoro.breakMinutes, (v) =>
            tweak({ breakMinutes: v }),
          )}
        </div>
        <p class="note">Today’s focus and the timer show in every new tab; the timer keeps running when Veyra restarts.</p>
      {:else if style === 'zen'}
        <div class="group">
          {@render toggle('Show the time', config.zen.time, (v) => tweak({ time: v }))}
          {@render toggle('Search on mouse move', config.zen.search, (v) => tweak({ search: v }))}
          {@render toggle('Shortcuts on mouse move', config.zen.shortcuts, (v) => tweak({ shortcuts: v }))}
        </div>
      {:else if style === 'agenda'}
        <div class="group">
          {@render toggle('Week strip', config.agenda.week, (v) => tweak({ week: v }))}
          {@render toggle('Most visited sites', config.agenda.sites, (v) => tweak({ sites: v }))}
        </div>
        <p class="note">Your note stays on this device.</p>
      {:else if style === 'cinema'}
        <div class="group">
          {@render segmented('Bar', 'cine-bar', [['bottom', 'Bottom'], ['top', 'Top']] as const, config.cinema.bar, (v) =>
            tweak({ bar: v }),
          )}
          {@render toggle('Show the time', config.cinema.time, (v) => tweak({ time: v }))}
          {@render toggle('Show the search', config.cinema.search, (v) => tweak({ search: v }))}
        </div>
      {/if}
    </section>

    <section aria-labelledby="sec-bg">
      <h3 id="sec-bg">Background</h3>
      <div class="group-title">
        <span>Animated</span>
        {#if reducedMotion}<span class="hint">Still frames: your system asks for reduced motion</span>{/if}
      </div>
      <div class="grid" role="radiogroup" aria-label="Animated backgrounds">
        {#each ANIMATED_BACKGROUNDS as id (id)}
          <label class="thumb" onpointerenter={() => hover(id, true)} onpointerleave={() => hover(id, false)}>
            <input type="radio" name="background" value={id} checked={background === id} onchange={() => pick(id)} />
            <span class="pic bg-{id}" aria-hidden="true">
              <canvas width="208" height="128" use:thumb={id} class:hidden={!thumbsOk}></canvas>
              <span class="tick"><Glyph name="check" size={14} /></span>
            </span>
            <span class="cap">{LABELS[id]}</span>
          </label>
        {/each}
      </div>

      <div class="group-title"><span>Gradients and patterns</span></div>
      <div class="grid" role="radiogroup" aria-label="Gradients and patterns">
        {#each ['none', ...STATIC_BACKGROUNDS] as const as id (id)}
          <label class="thumb">
            <input type="radio" name="background" value={id} checked={background === id} onchange={() => pick(id)} />
            <span class="pic bg-{id}" aria-hidden="true"><span class="tick"><Glyph name="check" size={14} /></span></span>
            <span class="cap">{LABELS[id]}</span>
          </label>
        {/each}
      </div>

      <div class="group-title"><span>Your image</span></div>
      {#if isPrivate}
        <p class="note">Images can’t be added or changed in a private window.</p>
      {:else}
        <div class="image-row">
          {#if wallpaper}
            <label class="thumb">
              <input type="radio" name="background" value="image" checked={background === 'image'} onchange={() => pick('image')} />
              <span class="pic" aria-hidden="true">
                <img src={wallpaper} alt="" />
                <span class="tick"><Glyph name="check" size={14} /></span>
              </span>
              <span class="cap">Your image</span>
            </label>
          {/if}
          <div class="image-actions">
            <button type="button" class="btn" disabled={busy} onclick={() => fileInput?.click()}>
              <Glyph name="image" size={16} />{busy ? 'Saving…' : wallpaper ? 'Replace image…' : 'Choose image…'}
            </button>
            {#if wallpaper}
              <button type="button" class="link" disabled={busy} onclick={removeImage}>Remove</button>
            {/if}
            <input
              bind:this={fileInput}
              class="file"
              type="file"
              accept="image/jpeg,image/png,image/webp,image/avif,image/gif,image/bmp"
              tabindex="-1"
              aria-hidden="true"
              onchange={chooseFile}
            />
          </div>
        </div>
        {#if imageError}<p class="error" role="alert">{imageError}</p>{/if}
        <p class="note">Stays on this device, in your profile (up to 25 MB).</p>
      {/if}

      <LiveSection
        {background}
        inUse={STYLES.map((s) => config[s].background)}
        {isPrivate}
        {pickFor}
      />

      <div class="group sync">
        {@render toggle('Sync background across devices', config.syncBackground, (v) => onChange({ syncBackground: v }))}
      </div>
      <p class="note">
        {config.syncBackground
          ? 'Your devices signed in to sync share the background and its adjustments. Your own picture stays on this device.'
          : 'This device keeps its own background and does not share it.'}
      </p>
    </section>

    {#if background !== 'none'}
      <section aria-labelledby="sec-adjust">
        <h3 id="sec-adjust">Adjust background</h3>
        <div class="group">
          {@render slider('Dim', config.backdrop.dim, 0, DIM_MAX, percent, 'dim')}
          {#if detailed}
            {@render slider('Blur', config.backdrop.blur, 0, BLUR_MAX, (v) => (v ? `${v} px` : 'Off'), 'blur')}
          {/if}
          {@render slider('Brightness', config.backdrop.brightness, BRIGHTNESS_MIN, BRIGHTNESS_MAX, percent, 'brightness')}
          {#if animated}
            {@render segmented(
              'Motion',
              'motion',
              [['normal', 'Normal'], ['slow', 'Slow'], ['off', 'Still']] as const,
              config.backdrop.motion,
              (v) => onChange({ backdrop: { motion: v } }),
            )}
          {/if}
          {@render segmented(
            'Text',
            'text',
            [['auto', 'Auto'], ['light', 'Light'], ['dark', 'Dark']] as const,
            config.backdrop.text,
            (v) => onChange({ backdrop: { text: v } }),
          )}
        </div>
      </section>
    {/if}

    {#if showsTiles}
      <section aria-labelledby="sec-tiles">
        <h3 id="sec-tiles">Shortcuts</h3>
        <div class="group">
          {@render toggle('Show shortcuts', tiles.shortcuts, (v) => tweak({ shortcuts: v }))}
          {@render toggle('Fill with most visited sites', tiles.topSites, (v) => tweak({ topSites: v }), !tiles.shortcuts)}
          {@render toggle('Show names', config.tiles.labels, (v) => onChange({ tiles: { labels: v } }), !tiles.shortcuts)}
        </div>
        {#if fullTiles}
        <div class="group">
          {@render segmented('Rows', 'rows', [[1, '1'], [2, '2'], [3, '3'], [4, '4']] as const, tiles.rows, (v) => tweak({ rows: v }), !tiles.shortcuts)}
          {@render segmented(
            'Density',
            'density',
            [['comfortable', 'Comfortable'], ['compact', 'Compact']] as const,
            tiles.density,
            (v) => tweak({ density: v }),
            !tiles.shortcuts,
          )}
        </div>
        {/if}
        <div class="group">
          {@render segmented(
            'Shape',
            'shape',
            [['rounded', 'Rounded'], ['square', 'Square'], ['circle', 'Circle']] as const,
            config.tiles.shape,
            (v) => onChange({ tiles: { shape: v } }),
            !tiles.shortcuts,
          )}
        </div>
      </section>
    {/if}

    {#if hasClock}
      <section aria-labelledby="sec-clock">
        <h3 id="sec-clock">Clock</h3>
        <!-- The faces as small live drawings at 10:09 (nothing animates here). -->
        {#each [['Digital', DIGITAL_FACES], ['Analog', ANALOG_FACES]] as const as [title, faces] (title)}
          <div class="group-title"><span>{title}</span></div>
          <div class="faces" role="radiogroup" aria-label="{title} clock styles">
            {#each faces as f (f)}
              <label class="thumb face-card">
                <input type="radio" name="clockface" value={f} checked={config.clockFace === f} onchange={() => onChange({ clockFace: f })} />
                <span class="pic fpic ink-light" aria-hidden="true">
                  {#if f === 'default'}
                    <span class="fdefault">10:09</span>
                  {:else}
                    <Face face={f} now={sample} h24={true} seconds={f === 'railway' || f === 'classic'} size="thumb" still />
                  {/if}
                  <span class="tick"><Glyph name="check" size={14} /></span>
                </span>
                <span class="cap">{FACE_LABELS[f]}</span>
              </label>
            {/each}
          </div>
        {/each}
        <div class="group">
          {@render toggle('24-hour time', config.clock24h, (v) => onChange({ clock24h: v }))}
          {@render toggle('Show seconds', config.clock.seconds, (v) => onChange({ clock: { seconds: v } }))}
          {@render toggle('Show the date', config.clockDate, (v) => onChange({ clockDate: v }))}
          {#if config.clockFace === 'default'}
            {@render segmented(
              'Weight',
              'weight',
              [['thin', 'Thin'], ['light', 'Light'], ['regular', 'Regular'], ['bold', 'Bold']] as const,
              config.clock.weight,
              (v) => onChange({ clock: { weight: v } }),
            )}
          {/if}
          {#if sized}
            {@render segmented(
              'Size',
              'size',
              [['small', 'S'], ['medium', 'M'], ['large', 'L']] as const,
              config.clock.size,
              (v) => onChange({ clock: { size: v } }),
            )}
          {/if}
        </div>
        {#if greetingOf !== null}
          <div class="group">
            {@render toggle('Show greeting', greetingOf, (v) => tweak({ greeting: v }))}
            <label class="text">
              <span>Your name (optional)</span>
              <input
                type="text"
                value={config.greetingName}
                maxlength="40"
                autocomplete="off"
                disabled={!greetingOf}
                oninput={nameInput}
              />
            </label>
          </div>
        {/if}
      </section>
    {/if}

    {#if widgetsOn}
      <section aria-labelledby="sec-widgets">
        <h3 id="sec-widgets">Widgets</h3>
        <div class="group">
          {#if widgets}
            {@render toggle('Recently closed', config.recentlyClosed, (v) => onChange({ recentlyClosed: v }))}
          {/if}
          {@render toggle('Today’s focus', config.widgets.focus, (v) => onChange({ widgets: { focus: v } }))}
          {@render toggle('Quote of the day', config.widgets.quote, (v) => onChange({ widgets: { quote: v } }))}
          {#if !isPrivate}
            {@render toggle('Reading list', config.widgets.readingList, (v) => extra({ readingList: v }))}
            {@render toggle('Usage meters', config.widgets.meters, (v) => extra({ meters: v }))}
          {/if}
        </div>
        <p class="note">Everything here runs on this device; nothing is fetched.</p>
      </section>
    {/if}

    <footer>
      <button type="button" class="link" onclick={resetLook}>Reset appearance</button>
    </footer>
  </div>
</dialog>

<style>
  /* A raised side sheet floating 8 px off the window's edges (14 px corners), arriving on a spring from the right.
     Sections: a medium secondary heading over a quiet well of rows (label left, control right), hairlines between
     rows; background choices as an even grid of thumbnails with a concentric accent ring on the selected one. */
  .panel {
    position: fixed;
    inset: var(--space-2) var(--space-2) var(--space-2) auto;
    display: flex;
    flex-direction: column;
    width: min(392px, calc(100vw - 16px));
    max-width: none;
    height: calc(100vh - 16px);
    max-height: none;
    margin: 0;
    padding: 0;
    overflow: hidden;
    border: 0;
    border-radius: var(--radius-xl);
    background: var(--surface-raised);
    color: var(--text-primary);
    box-shadow: var(--rim), var(--shadow-3);
    timeline-scope: --body;
    transition:
      opacity var(--motion-micro) var(--ease-out),
      translate var(--motion-emphasis) var(--ease-spring);
    @starting-style {
      opacity: 0;
      translate: 32px 0;
    }
  }
  .panel::backdrop {
    background: transparent;
  }
  header {
    position: relative;
    z-index: 1;
    display: flex;
    flex: none;
    align-items: center;
    justify-content: space-between;
    height: 52px;
    padding: 0 var(--space-3) 0 var(--space-5);
    /* A hairline appears under the title once the sections scroll under it. */
    animation: edge linear both;
    animation-timeline: --body;
    animation-range: 0 16px;
  }
  @keyframes edge {
    from {
      box-shadow: 0 1px 0 transparent;
    }
    to {
      box-shadow: 0 1px 0 var(--border);
    }
  }
  h2 {
    margin: 0;
    font-size: var(--text-lg);
    font-weight: var(--weight-semibold);
    letter-spacing: -0.01em;
  }
  .body {
    flex: 1;
    overflow-y: auto;
    overscroll-behavior: contain;
    padding: var(--space-1) var(--space-5) var(--space-5);
    scroll-timeline: --body block;
    scrollbar-color: var(--border-strong) transparent;
    scrollbar-width: thin;
  }
  section {
    display: grid;
    gap: var(--space-2);
    padding: var(--space-3) 0 var(--space-4);
  }
  h3 {
    margin: 0;
    color: var(--text-secondary);
    font-size: var(--text-sm);
    font-weight: var(--weight-medium);
  }
  .icon {
    display: grid;
    place-items: center;
    width: var(--icon-button);
    height: var(--icon-button);
    padding: 0;
    border: 0;
    border-radius: var(--radius-md);
    background: none;
    color: var(--text-secondary);
    cursor: pointer;
    transition: background-color var(--motion-micro) var(--ease-standard);
  }
  .icon:hover {
    background: var(--surface-hover);
    color: var(--text-primary);
    transition-duration: var(--motion-instant);
  }

  /* Rows in a quiet well. */
  .group {
    display: grid;
    padding: 0 var(--space-3);
    border-radius: var(--radius-lg);
    background: light-dark(rgb(19 18 26 / 0.035), rgb(247 247 250 / 0.045));
  }
  .group > * + * {
    border-top: var(--border-w) solid var(--border);
  }
  .check,
  .row {
    display: flex;
    align-items: center;
    justify-content: space-between;
    gap: var(--space-3);
    min-height: 44px;
    font-size: var(--text-md);
  }
  .check {
    cursor: pointer;
  }
  .check:has(:global(input:disabled)),
  .row-label.off {
    color: var(--text-disabled);
    cursor: default;
  }
  .slider {
    display: grid;
    gap: 2px;
    padding: 10px 0 8px;
    font-size: var(--text-md);
  }
  .slider-head {
    display: flex;
    justify-content: space-between;
  }
  output {
    color: var(--text-secondary);
    font-size: var(--text-sm);
    font-variant-numeric: tabular-nums;
  }
  .slider :global(.vc-range) {
    width: 100%;
  }
  .text {
    display: grid;
    gap: 6px;
    padding: 10px 0 12px;
    color: var(--text-secondary);
    font-size: var(--text-sm);
  }
  .text input {
    height: var(--control-h);
    padding: 0 var(--space-3);
    border: 0;
    border-radius: var(--radius-md);
    background: var(--surface);
    box-shadow: inset 0 0 0 var(--border-w) var(--border-strong);
    color: var(--text-primary);
    font-size: var(--text-md);
    transition: box-shadow var(--motion-micro) var(--ease-standard);
  }
  .text input:focus-visible {
    outline: none;
    box-shadow:
      inset 0 0 0 1.5px var(--focus-ring),
      0 0 0 3px color-mix(in oklab, var(--focus-ring) 24%, transparent);
  }
  .text input:disabled {
    opacity: 0.5;
  }

  /* Style cards and background thumbnails: the native radio stays (arrow keys) but is visually hidden; the chosen
     one gets a 2 px accent ring 2 px outside its corners (an outline follows the radius: concentric). */
  .styles {
    display: grid;
    grid-template-columns: repeat(3, 1fr);
    gap: var(--space-2);
    margin-bottom: var(--space-1);
  }
  .style-card,
  .thumb {
    position: relative;
    display: grid;
    justify-items: center;
    gap: 6px;
    min-width: 0;
    font-size: var(--text-sm);
    cursor: pointer;
  }
  .style-card input,
  .thumb input {
    position: absolute;
    opacity: 0;
    pointer-events: none;
  }
  .preview,
  .pic {
    position: relative;
    width: 100%;
    border-radius: var(--radius-lg);
    outline: 2px solid transparent;
    outline-offset: 2px;
    transition:
      outline-color var(--motion-micro) var(--ease-standard),
      translate var(--motion-standard) var(--ease-spring),
      scale var(--motion-standard) var(--ease-spring),
      box-shadow var(--motion-micro) var(--ease-standard);
  }
  .preview {
    display: grid;
    place-content: center;
    justify-items: center;
    gap: 4px;
    aspect-ratio: 4 / 3;
    background: var(--bg);
    box-shadow: inset 0 0 0 var(--border-w) var(--border);
  }
  :is(.style-card, .thumb):hover :is(.preview, .pic) {
    translate: 0 -1px;
  }
  :is(.style-card, .thumb):active :is(.preview, .pic) {
    scale: 0.97;
  }
  input:checked + :is(.preview, .pic) {
    outline-color: var(--accent);
  }
  input:focus-visible + :is(.preview, .pic) {
    outline-color: var(--focus-ring);
    box-shadow: 0 0 0 6px color-mix(in oklab, var(--focus-ring) 24%, transparent);
  }
  .preview i {
    display: block;
    border-radius: 2px;
    background: var(--text-disabled);
  }
  /* Search: a field sheet over two rows of tiny icons. */
  .p-search i:nth-child(1) {
    width: 48px;
    height: 8px;
    margin-bottom: 3px;
    border-radius: 3px;
    background: var(--surface);
    box-shadow: 0 0 0 0.5px var(--border-strong), 0 1px 2px rgb(19 18 26 / 0.12);
  }
  .p-search i:nth-child(2),
  .p-search i:nth-child(3) {
    width: 40px;
    height: 7px;
    background: repeating-linear-gradient(90deg, var(--border-strong) 0 7px, transparent 7px 11px);
  }
  .p-search i:nth-child(3) {
    width: 29px;
  }
  /* A tiny Fold mark: both bars stacked in one grid cell (geometry of branding/icon-fold-flat.svg). */
  .p-minimal i {
    grid-area: 1 / 1;
    width: 19px;
    height: 16px;
  }
  .p-minimal i:nth-child(1) {
    background: var(--fold-front);
    clip-path: polygon(0 0, 28.7% 0, 64.3% 100%, 35.6% 100%);
  }
  .p-minimal i:nth-child(2) {
    background: var(--fold-back);
    clip-path: polygon(71.3% 0, 100% 0, 66.9% 93%, 52.5% 52.7%);
  }
  .p-minimal i:nth-child(3) {
    display: none;
  }
  .p-clock {
    background: linear-gradient(160deg, #2b2566, #4b3fd1 60%, #7a5ad6);
  }
  .p-clock i:nth-child(1) {
    width: 32px;
    height: 11px;
    border-radius: 3px;
    background: rgb(255 255 255 / 0.9);
  }
  .p-clock i:nth-child(2) {
    width: 22px;
    height: 4px;
    background: rgb(255 255 255 / 0.55);
  }
  .p-clock i:nth-child(3) {
    width: 40px;
    height: 7px;
    margin-top: 3px;
    background: repeating-linear-gradient(90deg, rgb(255 255 255 / 0.4) 0 7px, transparent 7px 11px);
  }
  /* Focus: the clock, the day's line, the timer pill. */
  .p-pomodoro {
    background: linear-gradient(160deg, #15142b, #2b2560 70%, #3d2f7a);
  }
  .p-pomodoro i:nth-child(1) {
    width: 30px;
    height: 10px;
    border-radius: 3px;
    background: rgb(255 255 255 / 0.9);
  }
  .p-pomodoro i:nth-child(2) {
    width: 36px;
    height: 3px;
    background: rgb(255 255 255 / 0.45);
  }
  .p-pomodoro i:nth-child(3) {
    width: 28px;
    height: 8px;
    margin-top: 3px;
    border-radius: 4px;
    background: rgb(255 255 255 / 0.2);
    box-shadow: inset 0 0 0 0.5px rgb(255 255 255 / 0.45);
  }
  /* Dashboard: frosted cards in a grid. */
  .p-dashboard {
    grid-template-columns: 1fr 1.6fr;
    grid-template-rows: 1fr 1fr 0.55fr;
    place-content: stretch;
    place-items: stretch;
    gap: 3px;
    padding: 13% 12%;
    background: linear-gradient(160deg, #2e2f36, #18191d);
  }
  .p-dashboard i {
    border-radius: 3px;
    background: rgb(255 255 255 / 0.14);
    box-shadow: inset 0 0 0 0.5px rgb(255 255 255 / 0.2);
  }
  .p-dashboard i:nth-child(1) {
    grid-row: span 2;
  }
  .p-dashboard i:nth-child(4) {
    grid-column: span 2;
  }
  /* Zen: a quiet time over soft clouds. */
  .p-zen {
    background: linear-gradient(170deg, #31405f, #7d7598 55%, #d6a593);
  }
  .p-zen i:nth-child(1) {
    width: 24px;
    height: 8px;
    border-radius: 3px;
    background: rgb(255 255 255 / 0.85);
  }
  .p-zen i:nth-child(2) {
    width: 14px;
    height: 3px;
    background: rgb(255 255 255 / 0.45);
  }
  /* Split: the time on the left, search and tiles on the right. */
  .p-split {
    grid-template-columns: 1fr auto 1.2fr;
    align-items: center;
    column-gap: 7px;
    row-gap: 4px;
    place-content: center stretch;
    padding: 0 9%;
    background: linear-gradient(160deg, #2a1838, #5b2b6e);
  }
  .p-split i:nth-child(1) {
    grid-row: 1 / 3;
    justify-self: end;
    width: 24px;
    height: 10px;
    border-radius: 3px;
    background: rgb(255 255 255 / 0.9);
  }
  .p-split i:nth-child(2) {
    grid-row: 1 / 3;
    width: 1px;
    height: 32px;
    background: rgb(255 255 255 / 0.3);
  }
  .p-split i:nth-child(3) {
    justify-self: start;
    width: 34px;
    height: 7px;
    border-radius: 3px;
    background: rgb(255 255 255 / 0.85);
  }
  .p-split i:nth-child(4) {
    justify-self: start;
    width: 31px;
    height: 6px;
    background: repeating-linear-gradient(90deg, rgb(255 255 255 / 0.45) 0 6px, transparent 6px 8.4px);
  }
  /* Agenda: the day in large type, the week, three columns, on linen. */
  .p-agenda {
    place-content: center start;
    justify-items: start;
    gap: 3px;
    padding-left: 15%;
    background: linear-gradient(160deg, #f4efe6, #e4dacb);
  }
  .p-agenda i:nth-child(1) {
    width: 42px;
    height: 10px;
    border-radius: 2px;
    background: #2a2630;
  }
  .p-agenda i:nth-child(2) {
    width: 24px;
    height: 4px;
    background: rgb(42 38 48 / 0.5);
  }
  .p-agenda i:nth-child(3) {
    width: 52px;
    height: 5px;
    margin: 2px 0;
    background: repeating-linear-gradient(90deg, rgb(42 38 48 / 0.28) 0 5px, transparent 5px 7.8px);
  }
  .p-agenda i:nth-child(4) {
    width: 66px;
    height: 17px;
    background: linear-gradient(
      90deg,
      rgb(42 38 48 / 0.1) 0 30%,
      transparent 0 35%,
      rgb(42 38 48 / 0.1) 0 65%,
      transparent 0 70%,
      rgb(42 38 48 / 0.1) 0
    );
  }
  /* Cinema: the picture, one glass pill. */
  .p-cinema {
    place-content: end center;
    padding-bottom: 11%;
    background: linear-gradient(150deg, #0c2233, #1f6f62 45%, #5a47c7);
  }
  .p-cinema i {
    width: 54px;
    height: 9px;
    border-radius: 5px;
    background: rgb(255 255 255 / 0.22);
    box-shadow: inset 0 0 0 0.5px rgb(255 255 255 / 0.5);
  }
  /* Clock styles: each face drawn small at 10:09 on a deep violet card. */
  .faces {
    display: grid;
    grid-template-columns: repeat(3, 1fr);
    gap: var(--space-3) var(--space-2);
  }
  /* .pic.fpic: over .pic's display: block further down. */
  .pic.fpic {
    display: grid;
    place-items: center;
    background: linear-gradient(160deg, #1d1a3a, #372d83 65%, #5a45b6);
    color: #fff;
    --ink: #ffffff;
    --ink-2: rgb(255 255 255 / 0.72);
    --field-bg: rgb(255 255 255 / 0.14);
    --field-border: rgb(255 255 255 / 0.24);
  }
  .fdefault {
    font-size: 24px;
    font-weight: 300;
    font-feature-settings: var(--font-display-features);
    font-variant-numeric: tabular-nums;
    letter-spacing: -0.04em;
  }
  .style-card input:checked ~ span:last-child,
  .thumb input:checked ~ .cap {
    color: var(--text-primary);
    font-weight: var(--weight-medium);
  }
  .style-card > span:last-child {
    color: var(--text-secondary);
  }

  .group-title {
    display: flex;
    align-items: baseline;
    justify-content: space-between;
    gap: var(--space-2);
    margin-top: var(--space-2);
    color: var(--text-secondary);
    font-size: var(--text-xs);
  }
  .hint,
  .note {
    margin: 0;
    color: var(--text-secondary);
    font-size: var(--text-xs);
  }
  .hint {
    text-align: right;
  }
  .grid {
    display: grid;
    grid-template-columns: repeat(3, 1fr);
    gap: var(--space-3) var(--space-2);
  }
  .pic {
    display: block;
    aspect-ratio: 16 / 10;
    overflow: hidden;
  }
  /* The hairline over the picture (the canvas would cover an inset shadow on the box itself). */
  .pic::after {
    content: '';
    position: absolute;
    inset: 0;
    border-radius: inherit;
    box-shadow: inset 0 0 0 var(--border-w) light-dark(rgb(19 18 26 / 0.1), rgb(255 255 255 / 0.08));
    pointer-events: none;
  }
  .thumb:hover .pic {
    box-shadow: 0 6px 14px -6px rgb(0 0 0 / 0.35);
  }
  .pic.bg-none {
    background: linear-gradient(135deg, var(--bg) calc(50% - 0.75px), var(--border-strong) 0 calc(50% + 0.75px), var(--bg) 0);
  }
  .pic canvas,
  .pic img {
    position: absolute;
    inset: 0;
    width: 100%;
    height: 100%;
    object-fit: cover;
  }
  .pic canvas.hidden {
    display: none;
  }
  .tick {
    position: absolute;
    z-index: 1;
    top: 5px;
    right: 5px;
    display: grid;
    place-items: center;
    width: 18px;
    height: 18px;
    border-radius: var(--radius-full);
    background: var(--accent);
    color: var(--accent-text);
    box-shadow: 0 1px 3px rgb(0 0 0 / 0.3);
    opacity: 0;
    scale: 0.6;
    transition:
      opacity var(--motion-micro) var(--ease-out),
      scale var(--motion-standard) var(--ease-spring);
  }
  .thumb input:checked + .pic .tick {
    opacity: 1;
    scale: 1;
  }
  .cap {
    max-width: 100%;
    overflow: hidden;
    color: var(--text-secondary);
    font-size: var(--text-xs);
    white-space: nowrap;
    text-overflow: ellipsis;
  }

  .image-row {
    display: flex;
    align-items: center;
    gap: var(--space-3);
  }
  .image-row .thumb {
    flex: none;
    width: calc((100% - 2 * var(--space-2)) / 3);
  }
  .image-actions {
    display: flex;
    flex-wrap: wrap;
    align-items: center;
    gap: var(--space-2);
  }
  .file {
    display: none;
  }
  .sync {
    margin-top: var(--space-3);
  }
  /* A neutral sheet button and an accent text action (the kit's language: styles/kit.css). */
  .btn,
  .link {
    display: inline-flex;
    align-items: center;
    gap: var(--space-2);
    height: var(--control-h);
    padding: 0 var(--space-3);
    border: var(--border-w) solid var(--border-strong);
    border-radius: var(--radius-md);
    background: var(--surface);
    box-shadow: var(--rim), 0 1px 2px light-dark(rgb(19 18 26 / 0.06), rgb(0 0 0 / 0.25));
    color: var(--text-primary);
    font-size: var(--text-md);
    font-weight: var(--weight-medium);
    cursor: pointer;
    transition:
      background-color var(--motion-micro) var(--ease-standard),
      scale var(--motion-standard) var(--ease-spring);
  }
  .link {
    padding: 0 var(--space-2);
    border-color: transparent;
    background: none;
    box-shadow: none;
    color: var(--accent);
  }
  .btn:hover:not(:disabled) {
    background-color: color-mix(in oklab, var(--surface), var(--text-primary) 5%);
    transition-duration: var(--motion-instant), var(--motion-standard);
  }
  .link:hover:not(:disabled) {
    background-color: var(--accent-soft);
    transition-duration: var(--motion-instant), var(--motion-standard);
  }
  .btn:active:not(:disabled),
  .link:active:not(:disabled) {
    scale: 0.97;
  }
  .btn:disabled,
  .link:disabled {
    opacity: 0.5;
    cursor: default;
  }
  .error {
    margin: 0;
    color: var(--warning);
    font-size: var(--text-sm);
  }
  footer {
    display: flex;
    padding-top: var(--space-2);
  }
  footer .link {
    margin-left: calc(-1 * var(--space-2));
  }
</style>
