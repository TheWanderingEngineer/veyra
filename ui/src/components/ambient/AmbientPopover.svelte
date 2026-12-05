<script module lang="ts">
  // The level the speaker unmutes to (kept while the sidebar runs, across openings of the panel).
  let unmuteTo = 0.6;
</script>

<script lang="ts">
  // The ambient mini-player (AMB-002, AMB-004, AMB-007), mounted by open.ts (lazy) and opened upwards from the
  // sidebar footer. Three parts: the player (play/pause, the mix's name and state, master volume) as a band across
  // the top; the body (saved mixes and presets in one rail, the sounds to layer, a level per layered sound, YouTube
  // sources); a toolbar across the bottom (sleep timer, "Save mix", settings). While it plays the panel is lit in
  // the accent; paused, only the play button is. State: ambient.getState + ambient.changed; the library:
  // ambient.getLibrary + ambient.mixesChanged. Sources added from YouTube links (AMB-006) are YoutubeSources.svelte.
  // Private windows play but cannot save. Contract: docs/bridge/ambient.md.
  import { onMount, tick } from 'svelte';
  import { dismissible } from '../../lib/dismiss';
  import Select from '../../lib/controls/Select.svelte';
  import Slider from '../../lib/controls/Slider.svelte';
  import { MOTION, tabFlip, tabIn, tabOut } from '../../lib/motion';
  import { call, onFeatureEvent, send, ui } from '../../lib/store.svelte';
  import {
    mixTitle,
    parseLibrary,
    parseState,
    SHORT,
    SOUND_ICONS,
    statusText,
    throttle,
    type Library,
  } from './model';
  import YoutubeSources from './YoutubeSources.svelte';

  let { onclose }: { onclose: (returnFocus: boolean) => void } = $props();

  let raw: unknown = $state.raw({});
  const s = $derived(parseState(raw));
  let lib: Library = $state.raw({ sounds: [], presets: [], mixes: [], youtube: [] });
  let message = $state('');
  let now = $state(Date.now());
  let saving = $state(false);
  let saveName = $state('');
  let panel: HTMLElement;
  let nameInput: HTMLInputElement | undefined = $state();
  let rail: HTMLElement | undefined = $state();
  // The first state and library have been drawn: changes after that move (rows grow in, sections glide).
  let ready = false;
  // Volumes being dragged (shown at once; the bridge echo follows).
  let local: Record<string, number> = $state({});

  const fail = (e: unknown) => (message = e instanceof Error ? e.message : String(e));
  // State commands answer with the new state.
  const run = (cmd: string, args: Record<string, unknown> = {}) =>
    call(cmd, args).then((v) => {
      message = '';
      if (v && typeof v === 'object' && 'playing' in v) raw = v;
    }, fail);

  async function load(): Promise<void> {
    try {
      lib = parseLibrary(await call('ambient.getLibrary'));
    } catch (e) {
      fail(e);
    }
  }

  onMount(() => {
    panel.focus();
    void load();
    void run('ambient.getState');
    const offState = onFeatureEvent('ambient.changed', (d) => (raw = d));
    const offMixes = onFeatureEvent('ambient.mixesChanged', (d) => (lib = parseLibrary(d)));
    const tick = setInterval(() => (now = Date.now()), 15_000);
    // A press anywhere else closes the panel (the footer's own buttons toggle it).
    const outside = (e: PointerEvent) => {
      const t = e.target as Element | null;
      if (t && !panel.contains(t) && !t.closest('[data-amb]')) onclose(false);
    };
    document.addEventListener('pointerdown', outside, true);
    const undismiss = dismissible(() => onclose(false)); // ...and outside the sidebar (lib/dismiss.ts).
    const settle = setTimeout(() => (ready = true), 600);
    // The panel is anchored at its bottom edge: when its height changes (a layer added or removed, a field opened)
    // everything above the change would jump. Each section starts where it was on screen and glides to its new
    // place (transform only; not with reduced motion).
    const places = new WeakMap<Element, number>();
    const still = matchMedia('(prefers-reduced-motion: reduce)');
    const easing = getComputedStyle(panel).getPropertyValue('--ease-glide').trim() || 'ease-out';
    let width = 0;
    const resized = new ResizeObserver(() => {
      if (width !== panel.clientWidth) showChip();
      width = panel.clientWidth;
      const height = panel.scrollHeight;
      for (const el of panel.children as HTMLCollectionOf<HTMLElement>) {
        const fromBottom = height - el.offsetTop;
        const moved = fromBottom - (places.get(el) ?? fromBottom);
        places.set(el, fromBottom);
        if (ready && moved && Math.abs(moved) < 240 && !still.matches) {
          el.animate({ translate: [`0 ${moved}px`, '0 0'] }, { duration: MOTION.standard + 40, easing });
        }
      }
    });
    resized.observe(panel);
    return () => {
      resized.disconnect();
      clearTimeout(settle);
      undismiss();
      offState();
      offMixes();
      clearInterval(tick);
      document.removeEventListener('pointerdown', outside, true);
    };
  });

  const volumeOf = (id: string) => local[id] ?? s.mix.layers.find((l) => l.sound === id)?.volume ?? 0;
  const active = (id: string) => s.mix.layers.some((l) => l.sound === id);
  // Recomputed with the clock of each new state too (not only every 15 s).
  const status = $derived(statusText(s, Math.max(now, Date.now())));
  const master = $derived(local.master ?? s.mix.master);
  const layered = $derived(s.mix.layers.map((l) => lib.sounds.find((x) => x.id === l.sound) ?? { id: l.sound, name: l.sound, group: '' }));
  // The noises (white, pink, brown) are a row of their own under the grid, so both end on a full row.
  const noises = $derived(lib.sounds.filter((x) => x.group === 'noise'));
  const tiles = $derived(noises.length < lib.sounds.length ? lib.sounds.filter((x) => x.group !== 'noise') : []);
  const pct = (v: number) => Math.round(v * 100);

  // A layer's row grows in and shrinks out like a tab's row (lib/motion.ts), once the panel is drawn.
  const rowIn = (node: Element) => (ready ? tabIn(node) : { duration: 0 });
  const rowOut = (node: Element) => (ready ? tabOut(node) : { duration: 0 });

  // The rail of mixes scrolls sideways: the wheel moves it, and the mix that plays is brought into view.
  let railTo = 0;
  let railAt = 0;
  function railWheel(e: WheelEvent): void {
    const el = e.currentTarget as HTMLElement;
    const max = el.scrollWidth - el.clientWidth;
    if (max <= 0 || e.deltaX || !e.deltaY) return;
    e.preventDefault();
    // Wheel steps add up while the smooth scroll of the last one still runs.
    const from = e.timeStamp - railAt < 400 ? railTo : el.scrollLeft;
    railAt = e.timeStamp;
    railTo = Math.min(max, Math.max(0, from + e.deltaY));
    el.scrollTo({ left: railTo, behavior: 'smooth' });
  }
  function showChip(): void {
    const chip = rail?.querySelector<HTMLElement>('[aria-pressed="true"]');
    if (!rail || !chip) return;
    const left = chip.offsetLeft - rail.offsetLeft;
    if (left < rail.scrollLeft + 12 || left + chip.offsetWidth > rail.scrollLeft + rail.clientWidth - 20) {
      rail.scrollTo({ left: left - (rail.clientWidth - chip.offsetWidth) / 2, behavior: ready ? 'smooth' : 'instant' });
    }
  }
  $effect(() => {
    void s.source;
    void lib;
    void tick().then(showChip);
  });

  const sendVolume = throttle((sound: string, volume: number) => void run('ambient.setSound', { sound, volume }), 70);
  const sendMaster = throttle((volume: number) => void run('ambient.setMaster', { volume }), 70);

  function onVolume(id: string, v: number): void {
    local = { ...local, [id]: v };
    if (id === 'master') sendMaster(v);
    else sendVolume(id, v);
  }
  // The speaker: mute remembers the level, unmute brings it back (after a drag down to 0 it unmutes to 60 %).
  function toggleMute(): void {
    const to = master > 0 ? 0 : unmuteTo;
    if (master > 0) unmuteTo = master;
    void run('ambient.setMaster', { volume: to });
    local = { ...local, master: to };
    release('master');
  }
  // Drop a local value once the drag ends (the state is the truth again).
  function release(id: string): void {
    setTimeout(() => {
      const rest: Record<string, number> = {};
      for (const [k, v] of Object.entries(local)) if (k !== id) rest[k] = v;
      local = rest;
    }, 250);
  }

  function toggleSound(id: string): void {
    void run('ambient.setSound', { sound: id, volume: active(id) ? 0 : 0.6 });
  }

  const TIMER = [0, 15, 30, 45, 60, 90, 120];
  const timerLabel = (m: number) => (m === 0 ? 'No timer' : m < 60 ? `${m} min` : `${m / 60} h`);
  // A timer set elsewhere with another length is listed too.
  const timerOptions = $derived([
    ...TIMER.map((m) => ({ value: m, label: timerLabel(m) })),
    ...(s.timer && !TIMER.includes(s.timer.minutes) ? [{ value: s.timer.minutes, label: `${s.timer.minutes} min` }] : []),
  ]);

  async function save(e: SubmitEvent): Promise<void> {
    e.preventDefault();
    const name = saveName.trim();
    if (!name) return;
    try {
      await call('ambient.saveMix', { name });
      saving = false;
      saveName = '';
      message = '';
    } catch (err) {
      fail(err);
    }
  }

  function startSave(): void {
    saving = true;
    saveName = s.name && s.source.startsWith('mix:') ? s.name : '';
    void tick().then(() => nameInput?.focus());
  }

  function openSettings(): void {
    void send('tabs.new', { url: 'veyra://settings/#ambient' });
    onclose(false);
  }

  function onKeydown(e: KeyboardEvent): void {
    if (e.key === 'Escape') {
      e.stopPropagation();
      if (saving) saving = false;
      else onclose(true);
    }
  }
</script>

<!-- svelte-ignore a11y_no_noninteractive_element_interactions -->
<div class="pop" class:playing={s.playing} role="dialog" aria-label="Ambient sounds" tabindex="-1" bind:this={panel} onkeydown={onKeydown}>
  <div class="player">
    <div class="head">
      <button
        class="play"
        class:on={s.playing}
        type="button"
        aria-label={s.playing ? 'Pause' : 'Play'}
        disabled={!s.mix.layers.length && !s.mix.yt.length && !s.playing}
        onclick={() => run('ambient.toggle')}
      >
        <svg class="i-play" width="16" height="16" viewBox="0 0 16 16" aria-hidden="true">
          <path d="M5.5 3.2v9.6a.6.6 0 0 0 .9.5l7.4-4.8a.6.6 0 0 0 0-1L6.4 2.7a.6.6 0 0 0-.9.5z" />
        </svg>
        <svg class="i-pause" width="16" height="16" viewBox="0 0 16 16" aria-hidden="true">
          <rect x="3.75" y="3" width="3" height="10" rx="1" /><rect x="9.25" y="3" width="3" height="10" rx="1" />
        </svg>
      </button>
      <div class="title">
        <strong title={mixTitle(s)}>{mixTitle(s)}</strong>
        <span class="sub" class:warn={!!s.error} role={s.error ? 'alert' : undefined}>{status}</span>
      </div>
    </div>

    <div class="slider master">
      <!-- The speaker mutes and unmutes the mix (back to the level it had). -->
      <button
        type="button"
        class="icon mute"
        aria-label={master > 0 ? 'Mute' : 'Unmute'}
        title={master > 0 ? 'Mute' : 'Unmute'}
        onclick={toggleMute}
      >
        <svg width="16" height="16" viewBox="0 0 24 24" aria-hidden="true">
          <path d="M3.5 10v4a1 1 0 0 0 1 1h2.5l4.2 3.5a.8.8 0 0 0 1.3-.6V6.1a.8.8 0 0 0-1.3-.6L7 9H4.5a1 1 0 0 0-1 1z" />
          {#if master > 0}
            <path d="M15.5 9a4.2 4.2 0 0 1 0 6" />
            {#if master > 0.5}<path d="M18.2 6.5a8 8 0 0 1 0 11" />{/if}
          {:else}
            <path d="M16 9.5l5 5M21 9.5l-5 5" />
          {/if}
        </svg>
      </button>
      <Slider
        min={0}
        max={1}
        step={0.01}
        value={master}
        label="Volume"
        valuetext="{pct(master)} %"
        oninput={(e) => onVolume('master', e.currentTarget.valueAsNumber)}
        onchange={() => release('master')}
      />
      <span class="pct" aria-hidden="true">{pct(master)}</span>
    </div>
  </div>

  {#if lib.presets.length || lib.mixes.length}
    <!-- The user's own mixes first, then the presets, in one row that scrolls sideways. -->
    <div class="chips" role="group" aria-label="Mixes" bind:this={rail} onwheel={railWheel}>
      {#each lib.mixes as m (m.id)}
        <button type="button" class="chip saved" title="Saved mix" aria-pressed={s.source === `mix:${m.id}`} onclick={() => run('ambient.play', { mixId: Number(m.id) })}>{m.name}</button>
      {/each}
      {#if lib.mixes.length && lib.presets.length}<span class="sep" aria-hidden="true"></span>{/if}
      {#each lib.presets as p (p.id)}
        <button type="button" class="chip" aria-pressed={s.source === `preset:${p.id}`} onclick={() => run('ambient.play', { preset: p.id })}>{p.name}</button>
      {/each}
    </div>
  {/if}

  {#snippet tile(snd: { id: string; name: string })}
    <button type="button" class="tile" aria-pressed={active(snd.id)} aria-label={snd.name} title={snd.name} onclick={() => toggleSound(snd.id)}>
      <svg class="icon" width="20" height="20" viewBox="0 0 24 24" aria-hidden="true">
        {#each SOUND_ICONS[snd.id] ?? [] as d (d)}<path {d} />{/each}
      </svg>
      <span>{SHORT[snd.id] ?? snd.name}</span>
    </button>
  {/snippet}
  <div class="sounds" role="group" aria-label="Sounds">
    <div class="grid">
      {#each tiles.length ? tiles : lib.sounds as snd (snd.id)}{@render tile(snd)}{/each}
    </div>
    {#if tiles.length && noises.length}
      <div class="grid noise">
        {#each noises as snd (snd.id)}{@render tile(snd)}{/each}
      </div>
    {/if}
  </div>

  {#if layered.length}
    <ul class="mixer" aria-label="Volumes">
      {#each layered as snd (snd.id)}
        {@const v = volumeOf(snd.id)}
        <li in:rowIn out:rowOut animate:tabFlip>
          <label class="slider">
            <svg class="icon glyph" width="16" height="16" viewBox="0 0 24 24" aria-hidden="true">
              {#each SOUND_ICONS[snd.id] ?? [] as d (d)}<path {d} />{/each}
            </svg>
            <span class="name" title={snd.name}>{SHORT[snd.id] ?? snd.name}</span>
            <Slider
              min={0}
              max={1}
              step={0.01}
              value={v}
              valuetext="{pct(v)} %"
              oninput={(e) => onVolume(snd.id, e.currentTarget.valueAsNumber)}
              onchange={() => release(snd.id)}
            />
          </label>
          <!-- The level as a number; the pointer over the row (or the keyboard on the button) turns it into Remove. -->
          <span class="end">
            <span class="pct" aria-hidden="true">{pct(v)}</span>
            <button type="button" class="remove" aria-label="Remove {snd.name}" title="Remove" onclick={() => run('ambient.setSound', { sound: snd.id, volume: 0 })}>
              <svg class="icon" width="14" height="14" viewBox="0 0 24 24" aria-hidden="true"><path d="M7 7l10 10M17 7L7 17" /></svg>
            </button>
          </span>
        </li>
      {/each}
    </ul>
  {/if}

  <!-- Private windows cannot add sources: no empty section there. -->
  {#if lib.sounds.length && (lib.youtube.length || !ui.private)}
    <YoutubeSources
      {s}
      sources={lib.youtube}
      {call}
      onstate={(v) => (raw = v)}
      onopen={(url) => (void send('tabs.new', { url }), onclose(false))}
      canEdit={!ui.private}
    />
  {/if}

  {#if message}<p class="msg" role="alert">{message}</p>{/if}

  {#if saving}
    <form class="save" onsubmit={save}>
      <input bind:this={nameInput} bind:value={saveName} maxlength="60" placeholder="Name this mix" aria-label="Mix name" />
      <button type="submit" class="primary" disabled={!saveName.trim()}>Save</button>
      <button type="button" class="ghost" onclick={() => (saving = false)}>Cancel</button>
    </form>
  {:else}
    <div class="foot">
      <div class="timer" class:set={!!s.timer} title="Sleep timer">
        <svg class="icon" width="14" height="14" viewBox="0 0 24 24" aria-hidden="true">
          <path d="M12 4.5a8 8 0 1 0 0 16a8 8 0 1 0 0-16z" /><path d="M12 8.5v4l2.5 1.5" /><path d="M9.5 2.5h5" />
        </svg>
        <Select small quiet label="Sleep timer" value={s.timer ? s.timer.minutes : 0} options={timerOptions} onchange={(m) => run('ambient.setTimer', { minutes: m })} />
      </div>
      {#if !ui.private}
        <button type="button" class="ghost keep" disabled={!s.mix.layers.length && !s.mix.yt.length} onclick={startSave}>Save mix</button>
      {/if}
      <button type="button" class="gear" aria-label="Ambient sound settings" title="Settings" onclick={openSettings}>
        <svg class="icon" width="16" height="16" viewBox="0 0 24 24" aria-hidden="true">
          <path d="M4 7h9" /><path d="M17 7h3" /><path d="M4 17h3" /><path d="M11 17h9" /><path d="M15 4.5v5" /><path d="M9 14.5v5" />
        </svg>
      </button>
    </div>
  {/if}
</div>

<style>
  /* The mini-player: a raised sheet opening upwards from the footer and growing from the mixer chevron (app.css
     arrival). A device in three parts: the player band across the top, the body on a 12 px rhythm (mixes, sounds,
     levels, YouTube) and the toolbar band across the bottom. --lit is the color of everything that sounds: the
     accent while it plays, a quiet neutral while paused (then the play button is the only accent in the panel). */
  .pop {
    --lit: var(--text-primary);
    --lit-soft: var(--surface-pressed);
    --lit-ring: var(--border-strong);
    --well: light-dark(rgb(19 18 26 / 0.035), rgb(247 247 250 / 0.045));
    --band: light-dark(rgb(19 18 26 / 0.025), rgb(247 247 250 / 0.03));
    --pad: var(--space-3);
    position: absolute;
    z-index: 10;
    bottom: calc(100% + var(--space-1));
    left: var(--space-2);
    right: var(--space-2);
    display: grid;
    grid-template-columns: minmax(0, 1fr);
    gap: var(--space-3);
    max-height: calc(100vh - 72px);
    overflow: hidden auto;
    padding: 0 var(--pad);
    border: var(--border-w) solid var(--border);
    border-radius: var(--radius-lg);
    background: var(--surface-raised);
    box-shadow: var(--rim), var(--shadow-popover);
    transform-origin: calc(100% - 52px) 100%;
    --pop-from: 4px;
    scrollbar-width: thin;
    scrollbar-color: var(--border-strong) transparent;
    container: amb / inline-size;
  }
  .pop.playing {
    --lit: var(--accent);
    --lit-soft: var(--accent-soft);
    --lit-ring: color-mix(in oklab, var(--accent) 32%, transparent);
  }
  .pop:focus-visible {
    outline: none;
  }

  /* The player: play button, the mix's name and state, master volume. A wash of the accent fades in while it
     plays (opacity only). */
  .player {
    position: relative;
    display: grid;
    grid-template-columns: minmax(0, 1fr);
    gap: 10px;
    margin: 0 calc(-1 * var(--pad));
    padding: var(--pad) var(--pad) 10px;
    border-bottom: var(--border-w) solid var(--border);
    background: var(--band);
  }
  .player::before {
    position: absolute;
    inset: 0;
    background: linear-gradient(180deg, color-mix(in oklab, var(--accent) 13%, transparent), color-mix(in oklab, var(--accent) 3%, transparent));
    content: '';
    opacity: 0;
    pointer-events: none;
    transition: opacity var(--motion-emphasis) var(--ease-out);
  }
  .playing .player::before {
    opacity: 1;
  }
  .head {
    position: relative;
    display: flex;
    align-items: center;
    gap: var(--space-3);
    min-width: 0;
  }
  .play {
    display: grid;
    flex: none;
    place-items: center;
    width: 36px;
    height: 36px;
    border: 0;
    border-radius: 50%;
    background: var(--accent);
    box-shadow:
      inset 0 0.5px 0 rgb(255 255 255 / 0.25),
      0 1px 2px color-mix(in oklab, var(--accent) 40%, transparent),
      0 4px 10px -4px color-mix(in oklab, var(--accent) 60%, transparent),
      0 0 0 0 color-mix(in oklab, var(--accent) 22%, transparent);
    color: var(--accent-text);
    transition:
      scale var(--motion-standard) var(--ease-spring),
      box-shadow var(--motion-emphasis) var(--ease-out),
      filter var(--motion-micro) var(--ease-standard);
  }
  /* Playing: a soft halo around the button. */
  .play.on {
    box-shadow:
      inset 0 0.5px 0 rgb(255 255 255 / 0.25),
      0 1px 2px color-mix(in oklab, var(--accent) 40%, transparent),
      0 4px 10px -4px color-mix(in oklab, var(--accent) 60%, transparent),
      0 0 0 4px color-mix(in oklab, var(--accent) 22%, transparent);
  }
  .play:hover:not(:disabled) {
    filter: brightness(1.08);
  }
  .play:active:not(:disabled) {
    scale: 0.92;
    transition-duration: var(--motion-instant);
  }
  .play:focus-visible {
    outline-offset: 2px;
  }
  .play:disabled {
    background: var(--surface-pressed);
    box-shadow: none;
    color: var(--text-disabled);
  }
  /* The two glyphs share one place and trade it. */
  .play svg {
    grid-area: 1 / 1;
    fill: currentColor;
    transition:
      opacity var(--motion-micro) var(--ease-out),
      scale var(--motion-standard) var(--ease-spring);
  }
  .i-play {
    translate: 1px 0; /* The triangle's optical centre. */
  }
  .play:not(.on) .i-pause,
  .play.on .i-play {
    opacity: 0;
    scale: 0.5;
  }
  .title {
    display: grid;
    gap: 1px;
    min-width: 0;
  }
  .title strong {
    overflow: hidden;
    text-overflow: ellipsis;
    white-space: nowrap;
    font-size: var(--text-base);
    font-weight: var(--weight-semibold);
    letter-spacing: -0.01em;
  }
  .sub {
    overflow: hidden;
    text-overflow: ellipsis;
    white-space: nowrap;
    color: var(--text-secondary);
    font-size: var(--text-xs);
    font-variant-numeric: tabular-nums;
  }
  .sub.warn {
    color: var(--warning);
  }
  /* A lit dot before the state while it plays. */
  .playing .sub:not(.warn)::before {
    display: inline-block;
    width: 5px;
    height: 5px;
    margin: 0 5px 1px 0;
    border-radius: 50%;
    background: var(--accent);
    content: '';
  }

  /* Sliders (the shared Slider draws the input): a glyph, the track, the level as a number. The master's glyph
     sits under the play button, so its track starts where the title does. */
  .slider {
    display: flex;
    align-items: center;
    gap: var(--space-2);
    min-width: 0;
    color: var(--text-secondary);
  }
  .master {
    position: relative;
    gap: 0;
  }
  .master > .icon {
    flex: none;
    width: 36px;
    margin-right: var(--space-3);
  }
  .mute {
    display: grid;
    place-items: center;
    height: 28px;
    padding: 0;
    border: 0;
    border-radius: var(--radius-sm);
    background: transparent;
    color: inherit;
    transition:
      background-color var(--motion-micro) var(--ease-standard),
      color var(--motion-micro) var(--ease-standard),
      transform var(--motion-micro) var(--ease-spring);
  }
  .mute:hover {
    background: var(--surface-hover);
    color: var(--text-primary);
  }
  .mute:active {
    transform: scale(0.92);
    transition-duration: var(--motion-instant);
  }
  .pct {
    flex: none;
    width: 24px;
    color: var(--text-tertiary);
    font-size: var(--text-xs);
    font-variant-numeric: tabular-nums;
    text-align: right;
  }
  /* Paused: the levels are set but silent, so their fill is neutral (the thumb and the track stay). */
  .pop:not(.playing) :global(.vc-range) {
    --accent: light-dark(rgb(19 18 26 / 0.42), rgb(247 247 250 / 0.46));
  }

  /* Mixes: one rail of pills that scrolls sideways under soft edges (the wheel moves it). */
  .chips {
    display: flex;
    align-items: center;
    gap: var(--space-1);
    margin: 0 calc(-1 * var(--pad));
    padding: 2px var(--pad);
    overflow: auto hidden;
    scrollbar-width: none;
    mask-image: linear-gradient(90deg, transparent, #000 var(--pad), #000 calc(100% - 20px), transparent);
  }
  .chip {
    flex: none;
    height: 26px;
    padding: 0 11px;
    border: 0;
    border-radius: var(--radius-full);
    background: var(--well);
    color: var(--text-secondary);
    font-size: var(--text-xs);
    white-space: nowrap;
    transition:
      background-color var(--motion-micro) var(--ease-standard),
      color var(--motion-micro) var(--ease-standard),
      box-shadow var(--motion-micro) var(--ease-standard),
      scale var(--motion-standard) var(--ease-spring);
  }
  .chip:hover {
    background: var(--surface-hover);
    color: var(--text-primary);
    transition-duration: var(--motion-instant);
  }
  .chip:active {
    scale: 0.95;
    transition-duration: var(--motion-instant);
  }
  .chip[aria-pressed='true'] {
    background: var(--lit-soft);
    box-shadow: inset 0 0 0 var(--border-w) var(--lit-ring);
    color: var(--lit);
    font-weight: var(--weight-medium);
  }
  .chip:focus-visible {
    outline: var(--focus-w) solid var(--focus-ring);
    outline-offset: -1px;
  }
  /* Between the saved mixes and the presets. */
  .sep {
    flex: none;
    width: var(--border-w);
    height: 14px;
    margin: 0 var(--space-1);
    background: var(--border-strong);
  }

  /* Sounds: an even grid of quiet keys, the noises a row of their own, so every row is full. A layered sound is a
     lit key. */
  .sounds,
  .grid {
    display: grid;
    gap: var(--space-1);
  }
  .grid {
    grid-template-columns: repeat(4, minmax(0, 1fr));
  }
  .grid.noise {
    grid-template-columns: none;
    grid-auto-columns: minmax(0, 1fr);
    grid-auto-flow: column;
  }
  .tile {
    display: grid;
    justify-items: center;
    align-content: center;
    gap: 5px;
    min-width: 0;
    height: 54px;
    padding: 0 2px;
    border: 0;
    border-radius: var(--radius-md);
    background: var(--well);
    color: var(--text-secondary);
    transition:
      background-color var(--motion-micro) var(--ease-standard),
      color var(--motion-micro) var(--ease-standard),
      box-shadow var(--motion-micro) var(--ease-standard),
      scale var(--motion-standard) var(--ease-spring);
  }
  .tile span {
    max-width: 100%;
    overflow: hidden;
    text-overflow: ellipsis;
    white-space: nowrap;
    font-size: var(--text-2xs);
    line-height: 1.2;
    transition: color var(--motion-micro) var(--ease-standard);
  }
  .tile .icon {
    transition: scale var(--motion-standard) var(--ease-spring);
  }
  .tile:hover {
    background: var(--surface-hover);
    color: var(--text-primary);
    transition-duration: var(--motion-instant);
  }
  .tile:active {
    scale: 0.95;
    transition-duration: var(--motion-instant);
  }
  .tile[aria-pressed='true'] {
    background: var(--lit-soft);
    box-shadow: inset 0 0 0 var(--border-w) var(--lit-ring);
    color: var(--lit);
  }
  .tile[aria-pressed='true'] span {
    color: var(--text-primary);
    font-weight: var(--weight-medium);
  }
  /* The glyph of a key that goes on springs up a little. */
  .tile[aria-pressed='true'] .icon {
    scale: 1.08;
  }
  /* The noises: glyph and name side by side, half the height. */
  .noise .tile {
    grid-auto-flow: column;
    grid-auto-columns: max-content;
    justify-content: center;
    gap: 6px;
    height: 30px;
    padding: 0 var(--space-1);
  }
  .noise .tile .icon {
    width: 16px;
    height: 16px;
  }
  .noise .tile span {
    font-size: var(--text-xs);
  }

  /* Levels of the layered sounds: glyph, name, track and number in four aligned columns. */
  .mixer {
    display: grid;
    grid-template-columns: minmax(0, 1fr); /* The sliders shrink in a narrow sidebar (a range input is wide). */
    margin: -2px 0;
    padding: 0;
    list-style: none;
  }
  .mixer li {
    display: flex;
    align-items: center;
    height: 28px;
  }
  .mixer .slider {
    flex: 1;
  }
  .glyph {
    flex: none;
    margin: 0 2px;
    color: var(--lit);
    transition: color var(--motion-micro) var(--ease-standard);
  }
  .mixer .name {
    flex: none;
    width: clamp(46px, 26%, 58px);
    overflow: hidden;
    text-overflow: ellipsis;
    white-space: nowrap;
    color: var(--text-primary);
    font-size: var(--text-xs);
  }
  .end {
    display: grid;
    flex: none;
    place-items: center end;
    width: 24px;
    margin-left: 2px;
  }
  .end > * {
    grid-area: 1 / 1;
    transition:
      opacity var(--motion-micro) var(--ease-standard),
      background-color var(--motion-micro) var(--ease-standard),
      color var(--motion-micro) var(--ease-standard);
  }
  .remove {
    display: grid;
    place-items: center;
    width: 22px;
    height: 22px;
    margin-right: -3px;
    border: 0;
    border-radius: var(--radius-sm);
    background: transparent;
    color: var(--text-secondary);
    opacity: 0;
  }
  .mixer li:hover .remove,
  .remove:focus-visible {
    opacity: 1;
  }
  .mixer li:hover .pct,
  .mixer li:has(.remove:focus-visible) .pct {
    opacity: 0;
  }
  /* While its level is dragged the number stays. */
  .mixer li:has(:global(.vc-range:active)) .pct {
    opacity: 1;
  }
  .mixer li:has(:global(.vc-range:active)) .remove {
    opacity: 0;
  }
  .remove:hover {
    background: var(--surface-hover);
    color: var(--text-primary);
  }
  .remove:active {
    background: var(--surface-pressed);
  }

  .msg {
    margin: 0;
    color: var(--danger);
    font-size: var(--text-xs);
  }

  /* The toolbar: sleep timer on the left; "Save mix" (the one framed button) and settings on the right. */
  .foot,
  .save {
    display: flex;
    align-items: center;
    gap: var(--space-1);
    margin: 0 calc(-1 * var(--pad));
    padding: var(--space-2);
    border-top: var(--border-w) solid var(--border);
    background: var(--band);
  }
  .timer {
    display: flex;
    flex: 1;
    align-items: center;
    gap: 2px;
    min-width: 0;
    padding-left: var(--space-1);
    color: var(--text-secondary);
  }
  .timer > .icon {
    flex: none;
    transition: color var(--motion-micro) var(--ease-standard);
  }
  .timer.set > .icon {
    color: var(--accent);
  }
  .ghost,
  .primary {
    flex: none;
    height: 26px;
    padding: 0 10px;
    border: 0;
    border-radius: var(--radius-md);
    background: transparent;
    color: var(--text-secondary);
    font-size: var(--text-sm);
    transition:
      background-color var(--motion-micro) var(--ease-standard),
      color var(--motion-micro) var(--ease-standard),
      box-shadow var(--motion-micro) var(--ease-standard),
      scale var(--motion-standard) var(--ease-spring);
  }
  .keep {
    box-shadow: inset 0 0 0 var(--border-w) var(--border-strong);
    color: var(--text-primary);
  }
  .ghost:hover:not(:disabled) {
    background: var(--surface-hover);
    color: var(--text-primary);
    transition-duration: var(--motion-instant);
  }
  .ghost:active:not(:disabled),
  .primary:active:not(:disabled) {
    scale: 0.96;
    transition-duration: var(--motion-instant);
  }
  .ghost:disabled {
    box-shadow: inset 0 0 0 var(--border-w) var(--border);
    color: var(--text-disabled);
  }
  .ghost:not(.keep):disabled {
    box-shadow: none;
  }
  .primary {
    background: var(--accent);
    color: var(--accent-text);
    font-weight: var(--weight-medium);
  }
  .primary:hover:not(:disabled) {
    filter: brightness(1.08);
  }
  .primary:disabled {
    opacity: 0.45;
  }
  .gear {
    display: grid;
    flex: none;
    place-items: center;
    width: 26px;
    height: 26px;
    border: 0;
    border-radius: var(--radius-md);
    background: transparent;
    color: var(--text-secondary);
    transition:
      background-color var(--motion-micro) var(--ease-standard),
      color var(--motion-micro) var(--ease-standard),
      scale var(--motion-standard) var(--ease-spring);
  }
  .gear:hover {
    background: var(--surface-hover);
    color: var(--text-primary);
    transition-duration: var(--motion-instant);
  }
  .gear:active {
    scale: 0.92;
    transition-duration: var(--motion-instant);
  }
  .save input {
    flex: 1;
    min-width: 0;
    height: 26px;
    padding: 0 var(--space-2);
    border: 0;
    border-radius: var(--radius-md);
    outline: none;
    background: var(--surface);
    box-shadow: inset 0 0 0 var(--border-w) var(--border-strong);
    font-size: var(--text-sm);
    user-select: text;
  }
  .save input:focus-visible {
    box-shadow:
      inset 0 0 0 1.5px var(--focus-ring),
      0 0 0 3px color-mix(in oklab, var(--focus-ring) 24%, transparent);
  }

  /* The narrowest sidebar: the keys become two columns of small ones (glyph and name side by side), the levels
     drop their glyph, the toolbar its timer glyph so the timer keeps its words. */
  @container amb (max-width: 200px) {
    .pop {
      --pad: 10px;
    }
    .grid:not(.noise) {
      grid-template-columns: repeat(2, minmax(0, 1fr));
    }
    .tile {
      grid-auto-flow: column;
      grid-auto-columns: max-content minmax(0, 1fr);
      justify-items: start;
      gap: 5px;
      height: 30px;
      padding: 0 6px;
    }
    .tile .icon {
      width: 16px;
      height: 16px;
    }
    .tile span {
      font-size: var(--text-xs);
    }
    .noise .tile {
      grid-auto-columns: max-content;
      padding: 0 2px;
    }
    .noise .tile .icon,
    .glyph {
      display: none;
    }
    .master > .icon {
      width: 16px;
      margin-right: var(--space-2);
    }
    .timer > .icon {
      display: none;
    }
    .timer {
      padding-left: 0;
    }
    .foot,
    .save {
      gap: 2px;
      padding: 6px;
    }
    .foot .ghost {
      padding: 0 6px;
      font-size: var(--text-xs);
    }
    .timer :global(.vc-select) {
      gap: 2px;
      padding: 0 2px 0 6px;
    }
  }
  @media (forced-colors: active) {
    .tile[aria-pressed='true'],
    .chip[aria-pressed='true'] {
      outline: 2px solid Highlight;
    }
    .chips {
      mask-image: none;
    }
  }
  /* The button that opened this, while it is open (in this lazy chunk, so it costs the startup CSS nothing). */
  :global(.amb-x[aria-expanded='true']) {
    background: var(--surface-pressed);
    color: var(--text-primary);
  }
</style>
