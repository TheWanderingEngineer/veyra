<script lang="ts">
  // The ambient mini-player (AMB-002, AMB-004, AMB-007), mounted by open.ts (lazy) and opened upwards from the
  // sidebar footer: play/pause and master volume, presets and saved mixes, a grid of sounds to layer, a volume per
  // layered sound, the sleep timer, "Save mix". State: ambient.getState + ambient.changed; the library:
  // ambient.getLibrary + ambient.mixesChanged. Sources added from YouTube links (AMB-006) are YoutubeSources.svelte.
  // Private windows play but cannot save. Contract: docs/bridge/ambient.md.
  import { onMount, tick } from 'svelte';
  import { dismissible } from '../../lib/dismiss';
  import Select from '../../lib/controls/Select.svelte';
  import Slider from '../../lib/controls/Slider.svelte';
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
    return () => {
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

  const sendVolume = throttle((sound: string, volume: number) => void run('ambient.setSound', { sound, volume }), 70);
  const sendMaster = throttle((volume: number) => void run('ambient.setMaster', { volume }), 70);

  function onVolume(id: string, v: number): void {
    local = { ...local, [id]: v };
    if (id === 'master') sendMaster(v);
    else sendVolume(id, v);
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
<div class="pop" role="dialog" aria-label="Ambient sounds" tabindex="-1" bind:this={panel} onkeydown={onKeydown}>
  <div class="head">
    <button
      class="play"
      class:on={s.playing}
      type="button"
      aria-label={s.playing ? 'Pause' : 'Play'}
      disabled={!s.mix.layers.length && !s.mix.yt.length && !s.playing}
      onclick={() => run('ambient.toggle')}
    >
      <svg width="16" height="16" viewBox="0 0 16 16" aria-hidden="true">
        {#if s.playing}<path d="M5 3.5v9M11 3.5v9" />{:else}<path class="fill" d="M5.5 3.2v9.6a.6.6 0 0 0 .9.5l7.4-4.8a.6.6 0 0 0 0-1L6.4 2.7a.6.6 0 0 0-.9.5z" />{/if}
      </svg>
    </button>
    <div class="title">
      <strong title={mixTitle(s)}>{mixTitle(s)}</strong>
      <span class="sub" class:warn={!!s.error} role={s.error ? 'alert' : undefined}>{status}</span>
    </div>
  </div>

  <label class="slider master">
    <span class="sr-only">Volume</span>
    <svg class="icon" width="16" height="16" viewBox="0 0 24 24" aria-hidden="true">
      <path d="M3.5 10v4a1 1 0 0 0 1 1h2.5l4.2 3.5a.8.8 0 0 0 1.3-.6V6.1a.8.8 0 0 0-1.3-.6L7 9H4.5a1 1 0 0 0-1 1z" /><path d="M15.5 9a4.2 4.2 0 0 1 0 6" />
    </svg>
    <Slider
      min={0}
      max={1}
      step={0.01}
      value={master}
      valuetext="{Math.round(master * 100)} %"
      oninput={(e) => onVolume('master', e.currentTarget.valueAsNumber)}
      onchange={() => release('master')}
    />
  </label>

  {#if lib.presets.length}
    <div class="chips" role="group" aria-label="Mixes">
      {#each lib.presets as p (p.id)}
        <button type="button" class="chip" aria-pressed={s.source === `preset:${p.id}`} onclick={() => run('ambient.play', { preset: p.id })}>{p.name}</button>
      {/each}
      {#each lib.mixes as m (m.id)}
        <button type="button" class="chip saved" aria-pressed={s.source === `mix:${m.id}`} onclick={() => run('ambient.play', { mixId: Number(m.id) })}>{m.name}</button>
      {/each}
    </div>
  {/if}

  <div class="grid" role="group" aria-label="Sounds">
    {#each lib.sounds as snd (snd.id)}
      <button type="button" class="tile" aria-pressed={active(snd.id)} aria-label={snd.name} title={snd.name} onclick={() => toggleSound(snd.id)}>
        <svg class="icon" width="20" height="20" viewBox="0 0 24 24" aria-hidden="true">
          {#each SOUND_ICONS[snd.id] ?? [] as d (d)}<path {d} />{/each}
        </svg>
        <span>{SHORT[snd.id] ?? snd.name}</span>
      </button>
    {/each}
  </div>

  {#if layered.length}
    <ul class="mixer" aria-label="Volumes">
      {#each layered as snd (snd.id)}
        {@const v = volumeOf(snd.id)}
        <li>
          <label class="slider">
            <span class="name">{snd.name}</span>
            <Slider
              min={0}
              max={1}
              step={0.01}
              value={v}
              valuetext="{Math.round(v * 100)} %"
              oninput={(e) => onVolume(snd.id, e.currentTarget.valueAsNumber)}
              onchange={() => release(snd.id)}
            />
          </label>
          <button type="button" class="remove" aria-label="Remove {snd.name}" title="Remove" onclick={() => run('ambient.setSound', { sound: snd.id, volume: 0 })}>
            <svg class="icon" width="12" height="12" viewBox="0 0 24 24" aria-hidden="true"><path d="M7 7l10 10M17 7L7 17" /></svg>
          </button>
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
      <div class="timer" title="Sleep timer">
        <svg class="icon" width="14" height="14" viewBox="0 0 24 24" aria-hidden="true">
          <path d="M12 4.5a8 8 0 1 0 0 16a8 8 0 1 0 0-16z" /><path d="M12 8.5v4l2.5 1.5" /><path d="M9.5 2.5h5" />
        </svg>
        <Select small quiet label="Sleep timer" value={s.timer ? s.timer.minutes : 0} options={timerOptions} onchange={(m) => run('ambient.setTimer', { minutes: m })} />
      </div>
      {#if !ui.private}
        <button type="button" class="ghost" disabled={!s.mix.layers.length && !s.mix.yt.length} onclick={startSave}>Save mix</button>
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
     arrival). Rhythm on the 4 px grid: header, master volume, mixes, the sound tiles, the layered sounds' volumes,
     YouTube sources, and a calm footer row (timer, save, settings) across the bottom edge. */
  .pop {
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
    padding: var(--space-3) var(--space-3) 0;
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
  .pop:focus-visible {
    outline: none;
  }

  /* Header: play button, mix name and status. */
  .head {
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
      0 4px 10px -4px color-mix(in oklab, var(--accent) 60%, transparent);
    color: var(--accent-text);
    transition:
      scale var(--motion-standard) var(--ease-spring),
      filter var(--motion-micro) var(--ease-standard);
  }
  .play:hover:not(:disabled) {
    filter: brightness(1.08);
  }
  .play:active:not(:disabled) {
    scale: 0.92;
    transition-duration: var(--motion-instant), var(--motion-instant);
  }
  .play:focus-visible {
    outline-offset: 2px;
  }
  .play:disabled {
    background: var(--surface-pressed);
    box-shadow: none;
    color: var(--text-disabled);
  }
  .play svg {
    fill: none;
    stroke: currentColor;
    stroke-width: 2;
    stroke-linecap: round;
  }
  .play .fill {
    fill: currentColor;
    stroke: none;
    translate: 1px 0; /* The triangle's optical centre. */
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
    letter-spacing: -0.005em;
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

  /* Sliders (the shared Slider draws the input). */
  .slider {
    display: flex;
    align-items: center;
    gap: var(--space-2);
    min-width: 0;
    color: var(--text-secondary);
  }
  .master {
    padding: 0 2px;
  }

  /* Preset and saved mix chips. */
  .chips {
    display: flex;
    flex-wrap: wrap;
    gap: 6px var(--space-1);
  }
  .chip {
    height: 24px;
    padding: 0 10px;
    border: 0;
    border-radius: var(--radius-full);
    background: transparent;
    box-shadow: inset 0 0 0 var(--border-w) var(--border-strong);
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
  }
  /* A saved mix: a dashed ring, the presets a solid one. */
  .chip.saved {
    box-shadow: none;
    outline: var(--border-w) dashed var(--border-strong);
    outline-offset: -1px;
  }
  .chip[aria-pressed='true'] {
    background: var(--accent-soft);
    box-shadow: inset 0 0 0 var(--border-w) color-mix(in oklab, var(--accent) 45%, transparent);
    outline-color: transparent;
    color: var(--accent);
    font-weight: var(--weight-medium);
  }
  .chip:focus-visible {
    outline: var(--focus-w) solid var(--focus-ring);
    outline-offset: 1px;
  }

  /* Sound tiles: an even grid of quiet keys; a layered sound is a lit key (tint, ring, accent icon). */
  .grid {
    display: grid;
    grid-template-columns: repeat(4, minmax(0, 1fr));
    gap: var(--space-1);
  }
  /* The narrowest sidebar: three tiles a row; the footer drops the timer icon so the timer keeps its words. */
  @container amb (max-width: 200px) {
    .grid {
      grid-template-columns: repeat(3, minmax(0, 1fr));
    }
    .timer > .icon {
      display: none;
    }
    .timer {
      padding-left: 0;
    }
    .foot {
      gap: 0;
      padding-left: 2px;
    }
    .foot .ghost {
      padding: 0 5px;
      font-size: var(--text-xs);
    }
    .timer :global(.vc-select) {
      gap: 2px;
      padding: 0 2px 0 6px;
    }
  }
  .tile {
    display: grid;
    justify-items: center;
    align-content: center;
    gap: 4px;
    min-width: 0;
    height: 52px;
    padding: 0 2px;
    border: 0;
    border-radius: var(--radius-md);
    background: light-dark(rgb(19 18 26 / 0.035), rgb(247 247 250 / 0.045));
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
    background: var(--accent-soft);
    box-shadow: inset 0 0 0 var(--border-w) color-mix(in oklab, var(--accent) 40%, transparent);
    color: var(--accent);
  }
  .tile[aria-pressed='true'] span {
    color: var(--text-primary);
    font-weight: var(--weight-medium);
  }

  /* Volumes of the layered sounds: names, sliders and remove buttons in three aligned columns. */
  .mixer {
    display: grid;
    grid-template-columns: minmax(0, 1fr); /* The sliders shrink in a narrow sidebar (a range input is wide). */
    gap: 2px;
    margin: 0;
    padding: var(--space-3) 0 0;
    border-top: var(--border-w) solid var(--border);
    list-style: none;
  }
  .mixer li {
    display: flex;
    align-items: center;
    gap: 2px;
    height: 26px;
    padding-left: 2px;
  }
  .mixer .slider {
    flex: 1;
  }
  .mixer .name {
    flex: none;
    width: clamp(56px, 34%, 84px);
    overflow: hidden;
    text-overflow: ellipsis;
    white-space: nowrap;
    color: var(--text-primary);
    font-size: var(--text-xs);
  }
  .remove {
    display: grid;
    flex: none;
    place-items: center;
    width: 22px;
    height: 22px;
    border: 0;
    border-radius: var(--radius-sm);
    background: transparent;
    color: var(--text-tertiary);
    transition:
      background-color var(--motion-micro) var(--ease-standard),
      color var(--motion-micro) var(--ease-standard);
  }
  .remove:hover,
  .remove:focus-visible {
    background: var(--surface-hover);
    color: var(--text-primary);
  }

  .msg {
    margin: 0;
    color: var(--danger);
    font-size: var(--text-xs);
  }

  /* Footer: timer, save, settings in one calm row across the bottom edge. */
  .foot,
  .save {
    display: flex;
    align-items: center;
    gap: var(--space-1);
    margin: 0 calc(-1 * var(--space-3));
    padding: 6px var(--space-2);
    border-top: var(--border-w) solid var(--border);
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
      scale var(--motion-standard) var(--ease-spring);
  }
  .ghost:hover:not(:disabled) {
    background: var(--surface-hover);
    color: var(--text-primary);
  }
  .ghost:active:not(:disabled),
  .primary:active:not(:disabled) {
    scale: 0.96;
  }
  .ghost:disabled {
    color: var(--text-disabled);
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
      color var(--motion-micro) var(--ease-standard);
  }
  .gear:hover {
    background: var(--surface-hover);
    color: var(--text-primary);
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
  @media (forced-colors: active) {
    .tile[aria-pressed='true'],
    .chip[aria-pressed='true'] {
      outline: 2px solid Highlight;
    }
  }
  /* The button that opened this, while it is open (in this lazy chunk, so it costs the startup CSS nothing). */
  :global(.amb-x[aria-expanded='true']) {
    background: var(--surface-pressed);
    color: var(--text-primary);
  }
</style>