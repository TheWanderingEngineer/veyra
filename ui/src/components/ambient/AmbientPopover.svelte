<script lang="ts">
  // The ambient mini-player (AMB-002, AMB-004, AMB-007), mounted by open.ts (lazy) and opened upwards from the
  // sidebar footer: play/pause and master volume, presets and saved mixes, a grid of sounds to layer, a volume per
  // layered sound, the sleep timer, "Save mix". State: ambient.getState + ambient.changed; the library:
  // ambient.getLibrary + ambient.mixesChanged. Private windows play but cannot save. Contract:
  // docs/bridge/ambient.md.
  import { onMount, tick } from 'svelte';
  import { dismissible } from '../../lib/dismiss';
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

  let { onclose }: { onclose: (returnFocus: boolean) => void } = $props();

  let raw: unknown = $state.raw({});
  const s = $derived(parseState(raw));
  let lib: Library = $state.raw({ sounds: [], presets: [], mixes: [] });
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
      disabled={!s.mix.layers.length && !s.playing}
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
    <input
      type="range"
      min="0"
      max="1"
      step="0.01"
      value={master}
      style:--v={master}
      aria-valuetext="{Math.round(master * 100)} %"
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
            <input
              type="range"
              min="0"
              max="1"
              step="0.01"
              value={v}
              style:--v={v}
              aria-valuetext="{Math.round(v * 100)} %"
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

  {#if message}<p class="msg" role="alert">{message}</p>{/if}

  {#if saving}
    <form class="save" onsubmit={save}>
      <input bind:this={nameInput} bind:value={saveName} maxlength="60" placeholder="Name this mix" aria-label="Mix name" />
      <button type="submit" class="primary" disabled={!saveName.trim()}>Save</button>
      <button type="button" class="ghost" onclick={() => (saving = false)}>Cancel</button>
    </form>
  {:else}
    <div class="foot">
      <label class="timer" title="Sleep timer">
        <svg class="icon" width="14" height="14" viewBox="0 0 24 24" aria-hidden="true">
          <path d="M12 4.5a8 8 0 1 0 0 16a8 8 0 1 0 0-16z" /><path d="M12 8.5v4l2.5 1.5" /><path d="M9.5 2.5h5" />
        </svg>
        <span class="sr-only">Sleep timer</span>
        <select onchange={(e) => run('ambient.setTimer', { minutes: Number(e.currentTarget.value) })}>
          {#each TIMER as m (m)}
            <option value={m} selected={m === 0 ? !s.timer : !!s.timer && s.timer.minutes === m}>{m === 0 ? 'No timer' : m < 60 ? `${m} min` : `${m / 60} h`}</option>
          {/each}
          {#if s.timer && !TIMER.includes(s.timer.minutes)}<option value={s.timer.minutes} selected>{s.timer.minutes} min</option>{/if}
        </select>
      </label>
      {#if !ui.private}
        <button type="button" class="ghost" disabled={!s.mix.layers.length} onclick={startSave}>Save mix</button>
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
    padding: var(--space-3);
    border: var(--border-w) solid var(--border-strong);
    border-radius: var(--radius-lg);
    background: var(--surface);
    box-shadow: var(--shadow-popover);
    animation: amb-in var(--motion-standard) var(--ease-standard);
  }
  .pop:focus-visible {
    outline: none;
  }
  @keyframes amb-in {
    from {
      opacity: 0;
      transform: translateY(4px);
    }
  }
  @media (prefers-reduced-motion: reduce) {
    .pop {
      animation: none;
    }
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
    color: var(--accent-text);
    transition:
      transform var(--motion-micro) var(--ease-standard),
      filter var(--motion-micro) var(--ease-standard);
  }
  .play:hover:not(:disabled) {
    filter: brightness(1.08);
  }
  .play:active:not(:disabled) {
    transform: scale(0.96);
  }
  .play:disabled {
    background: var(--surface-pressed);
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
  }
  .title {
    display: grid;
    min-width: 0;
  }
  .title strong {
    overflow: hidden;
    text-overflow: ellipsis;
    white-space: nowrap;
    font-weight: var(--weight-semibold);
  }
  .sub {
    overflow: hidden;
    text-overflow: ellipsis;
    white-space: nowrap;
    color: var(--text-secondary);
    font-size: var(--text-xs);
  }
  .sub.warn {
    color: var(--warning);
  }

  /* Sliders: a thin track filled up to the value (--v, 0..1). */
  .slider {
    display: flex;
    align-items: center;
    gap: var(--space-2);
    min-width: 0;
    color: var(--text-secondary);
  }
  .slider input {
    flex: 1;
    min-width: 0;
    height: 18px;
    margin: 0;
    background: transparent;
    appearance: none;
    cursor: pointer;
  }
  .slider input::-webkit-slider-runnable-track {
    height: 4px;
    border-radius: var(--radius-full);
    background: linear-gradient(to right, var(--accent) calc(var(--v) * 100%), var(--border-strong) 0);
  }
  .slider input::-webkit-slider-thumb {
    width: 14px;
    height: 14px;
    margin-top: -5px;
    border-radius: 50%;
    background: var(--surface);
    box-shadow:
      0 0 0 var(--border-w) var(--border-strong),
      0 1px 3px rgb(0 0 0 / 0.25);
    appearance: none;
    transition: transform var(--motion-micro) var(--ease-standard);
  }
  .slider input:hover::-webkit-slider-thumb,
  .slider input:focus-visible::-webkit-slider-thumb {
    transform: scale(1.15);
  }
  .slider input:focus-visible {
    outline: none;
  }
  .slider input:focus-visible::-webkit-slider-thumb {
    box-shadow:
      0 0 0 var(--focus-w) var(--focus-ring),
      0 1px 3px rgb(0 0 0 / 0.25);
  }

  /* Preset and saved mix chips. */
  .chips {
    display: flex;
    flex-wrap: wrap;
    gap: var(--space-1);
  }
  .chip {
    height: 24px;
    padding: 0 var(--space-2);
    border: var(--border-w) solid var(--border);
    border-radius: var(--radius-full);
    background: transparent;
    color: var(--text-secondary);
    font-size: var(--text-xs);
    white-space: nowrap;
    transition:
      background-color var(--motion-micro) var(--ease-standard),
      color var(--motion-micro) var(--ease-standard),
      border-color var(--motion-micro) var(--ease-standard);
  }
  .chip:hover {
    background: var(--surface-hover);
    color: var(--text-primary);
  }
  .chip.saved {
    border-style: dashed;
  }
  .chip[aria-pressed='true'] {
    border-color: transparent;
    background: color-mix(in srgb, var(--accent) 16%, transparent);
    color: var(--accent);
    font-weight: var(--weight-medium);
  }

  /* Sound tiles. */
  .grid {
    display: grid;
    grid-template-columns: repeat(4, minmax(0, 1fr));
    gap: var(--space-1);
  }
  .tile {
    display: grid;
    justify-items: center;
    gap: 3px;
    min-width: 0;
    padding: var(--space-2) 2px 6px;
    border: 0;
    border-radius: var(--radius-md);
    background: transparent;
    color: var(--text-secondary);
    transition:
      background-color var(--motion-micro) var(--ease-standard),
      color var(--motion-micro) var(--ease-standard);
  }
  .tile span {
    max-width: 100%;
    overflow: hidden;
    text-overflow: ellipsis;
    white-space: nowrap;
    font-size: var(--text-2xs);
  }
  .tile:hover {
    background: var(--surface-hover);
    color: var(--text-primary);
  }
  .tile[aria-pressed='true'] {
    background: color-mix(in srgb, var(--accent) 14%, transparent);
    color: var(--accent);
  }
  .tile[aria-pressed='true'] span {
    color: var(--text-primary);
    font-weight: var(--weight-medium);
  }

  /* Volumes of the layered sounds. */
  .mixer {
    display: grid;
    gap: 2px;
    margin: 0;
    padding: var(--space-2) 0 0;
    border-top: var(--border-w) solid var(--border);
    list-style: none;
  }
  .mixer li {
    display: flex;
    align-items: center;
    gap: var(--space-1);
  }
  .mixer .slider {
    flex: 1;
  }
  .mixer .name {
    flex: none;
    width: 72px;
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
    width: 20px;
    height: 20px;
    border: 0;
    border-radius: var(--radius-sm);
    background: transparent;
    color: var(--text-secondary);
    opacity: 0.6;
  }
  .remove:hover,
  .remove:focus-visible {
    background: var(--surface-hover);
    color: var(--text-primary);
    opacity: 1;
  }

  .msg {
    margin: 0;
    color: var(--warning);
    font-size: var(--text-xs);
  }

  /* Footer: timer, save, settings. */
  .foot,
  .save {
    display: flex;
    align-items: center;
    gap: var(--space-1);
    padding-top: var(--space-2);
    border-top: var(--border-w) solid var(--border);
  }
  .timer {
    display: flex;
    flex: 1;
    align-items: center;
    gap: 4px;
    min-width: 0;
    color: var(--text-secondary);
  }
  .timer select {
    min-width: 0;
    height: 26px;
    padding: 0 2px;
    border: 0;
    border-radius: var(--radius-sm);
    background: transparent;
    color: var(--text-primary);
    font-size: var(--text-xs);
  }
  .timer select:hover {
    background: var(--surface-hover);
  }
  .ghost,
  .primary {
    flex: none;
    height: 26px;
    padding: 0 var(--space-2);
    border: 0;
    border-radius: var(--radius-md);
    background: transparent;
    color: var(--text-secondary);
    font-size: var(--text-xs);
  }
  .ghost:hover:not(:disabled) {
    background: var(--surface-hover);
    color: var(--text-primary);
  }
  .ghost:disabled {
    color: var(--text-disabled);
  }
  .primary {
    background: var(--accent);
    color: var(--accent-text);
    font-weight: var(--weight-medium);
  }
  .primary:disabled {
    opacity: 0.5;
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
    border: var(--border-w) solid var(--border-strong);
    border-radius: var(--radius-md);
    background: var(--surface);
    font-size: var(--text-xs);
  }
</style>
