<script lang="ts">
  // Sound effects section of veyra://settings/#sounds (SFX-001, SFX-002, SFX-005, SFX-006): the main switch and
  // volume, the style (sound pack), every event with a preview button, its own volume and switch, and when to stay
  // quiet. A lazy chunk (sections.ts) using the shared row markup (settings.css) and controls (src/lib/controls/).
  // The sounds are made natively; a preview plays at the volumes set here, even while sound effects are off.
  // Contract: docs/bridge/sounds.md; data layer: soundsApi.ts.
  import { onMount } from 'svelte';
  import type { SectionProps } from './sections';
  import { onPageEvent } from './api';
  import { parseSounds, sounds, type SoundSettings, type SoundsPatch } from './soundsApi';
  import StatePanel from '../../components/feedback/StatePanel.svelte';
  import Slider from '../../lib/controls/Slider.svelte';
  import Switch from '../../lib/controls/Switch.svelte';

  let { say, show }: SectionProps = $props();

  let s = $state.raw<SoundSettings | null>(null);
  let failed = $state(false);
  // Volumes while a slider moves (shown at once; stored when it is released).
  let liveVolume = $state<number | null>(null);
  let liveEvent = $state<Record<string, number>>({});
  let playing = $state<Record<string, boolean>>({});
  const message = (e: unknown) => (e instanceof Error ? e.message : String(e));

  async function load(): Promise<void> {
    try {
      s = await sounds.get();
      failed = false;
    } catch {
      failed = true;
    }
  }

  onMount(() => {
    void load();
    return onPageEvent((e) => {
      if (e.event !== 'sounds.changed') return;
      try {
        s = parseSounds(e.data);
      } catch {
        /* Malformed event: keep the current state. */
      }
    });
  });

  async function update(patch: SoundsPatch): Promise<boolean> {
    try {
      s = await sounds.set(patch);
      return true;
    } catch (e) {
      say(`Could not change the setting: ${message(e)}`, true);
      return false;
    }
  }

  async function preview(event: string, pack?: string): Promise<void> {
    playing = { ...playing, [event]: true };
    setTimeout(() => (playing = { ...playing, [event]: false }), 420);
    try {
      const r = await sounds.preview(event, pack);
      if (!r.played && r.reason === 'silent') say('The volume is at 0: turn it up to hear the sounds.');
      else if (!r.played && r.reason === 'eventOff') say('This sound’s volume is at 0.');
      else if (!r.played && r.reason === 'player') say(`Sound effects could not play${s?.error ? `: ${s.error}` : ''}.`, true);
    } catch (e) {
      say(`Could not play the sound: ${message(e)}`, true);
    }
  }

  async function choosePack(pack: string): Promise<void> {
    if (await update({ pack })) void preview('bookmark', pack);
  }

  async function setVolume(volume: number): Promise<void> {
    liveVolume = volume;
    const ok = await update({ volume });
    liveVolume = null;
    if (ok) void preview('tabOpen');
  }

  async function setEventVolume(id: string, volume: number): Promise<void> {
    liveEvent = { ...liveEvent, [id]: volume };
    const ok = await update({ events: { [id]: { volume } } });
    const { [id]: _, ...rest } = liveEvent;
    liveEvent = rest;
    if (ok) void preview(id);
  }

  async function reset(): Promise<void> {
    try {
      s = await sounds.reset();
      say('Sound settings reset');
    } catch (e) {
      say(`Could not reset the sound settings: ${message(e)}`, true);
    }
  }

  // A glyph of each style's sound: a decaying wave, as the pack is made (sfx_synth.cc), in a 64 x 24 box.
  const WAVES: Record<string, { cycles: number; decay: number; noise: number }> = {
    soft: { cycles: 3, decay: 0.16, noise: 0.5 },
    glass: { cycles: 9, decay: 0.75, noise: 0 },
    wood: { cycles: 6, decay: 0.32, noise: 0.25 },
    tones: { cycles: 5, decay: 0.55, noise: 0 },
  };
  function wave(pack: string): string {
    const w = WAVES[pack] ?? WAVES.tones!;
    let d = '';
    for (let i = 0; i <= 96; i++) {
      const x = i / 96;
      const env = Math.exp(-x / w.decay) * Math.min(1, x * 40);
      const jitter = w.noise * Math.sin(i * 12.9898) * Math.exp(-x / 0.05);
      const y = 12 - 10 * env * (Math.sin(2 * Math.PI * w.cycles * x) + jitter);
      d += `${i ? 'L' : 'M'}${(2 + x * 60).toFixed(1)} ${y.toFixed(1)}`;
    }
    return d;
  }
  const PLAY = 'M9 6.5l9 5.5l-9 5.5z';
</script>

{#if failed}
  <div class="card"><div class="row"><StatePanel compact kind="error" title="Sound effect settings are not available." action={{ label: 'Try again', run: load }} /></div></div>
{:else if !s}
  <div class="card"><div class="row"><StatePanel compact kind="loading" /></div></div>
{:else}
  {@const v = s}
  {@const volume = liveVolume ?? v.volume}
  {#if show('sounds-enabled') || show('sounds-style')}
    <div class="card">
      {#if show('sounds-enabled')}
        <div class="row" id="sounds-enabled">
          <div class="text">
            <label class="label" for="sfx-enabled">Sound effects</label>
            <span class="hint">
              Short, quiet sounds when you open, close and switch tabs, use menus, pin tabs, add bookmarks and finish
              downloads. They are made on this device: nothing is downloaded or recorded.
            </span>
            {#if !v.available}
              <span class="hint warn">Sound effects are not available on this system yet.</span>
            {:else if v.error}
              <span class="hint warn">The sound output is not available: {v.error}.</span>
            {/if}
          </div>
          <Switch id="sfx-enabled" checked={v.enabled} disabled={!v.available} onchange={(e) => update({ enabled: e.currentTarget.checked })} />
        </div>
        <div class="row">
          <div class="text">
            <label class="label" for="sfx-volume">Volume</label>
            <span class="hint">Of every sound effect. Windows’ volume mixer also lists “Veyra sound effects”.</span>
          </div>
          <div class="range">
            <Slider
              id="sfx-volume"
              min={0}
              max={100}
              step={5}
              value={volume}
              valuetext="{volume} %"
              oninput={(e) => (liveVolume = e.currentTarget.valueAsNumber)}
              onchange={(e) => setVolume(e.currentTarget.valueAsNumber)}
            />
            <output for="sfx-volume">{volume} %</output>
          </div>
        </div>
      {/if}
      {#if show('sounds-style')}
        <div class="row column" id="sounds-style">
          <div class="text">
            <span class="label" id="sfx-style-label">Style</span>
            <span class="hint">Every sound in one voice. Choosing a style plays a sample.</span>
          </div>
          <div class="packs" role="radiogroup" aria-labelledby="sfx-style-label">
            {#each v.packs as p (p.id)}
              <label class="pack" class:selected={v.pack === p.id}>
                <input type="radio" name="sfx-pack" value={p.id} checked={v.pack === p.id} onchange={() => choosePack(p.id)} />
                <svg class="wave" width="64" height="24" viewBox="0 0 64 24" aria-hidden="true"><path d={wave(p.id)} /></svg>
                <span class="name">{p.name}</span>
                <span class="desc">{p.description}</span>
              </label>
            {/each}
          </div>
        </div>
      {/if}
    </div>
  {/if}

  {#if show('sounds-events')}
    <h3>Sounds</h3>
    <div class="card events" class:off={!v.enabled} id="sounds-events">
      {#each v.events as e (e.id)}
        {@const ev = liveEvent[e.id] ?? e.volume}
        <div class="row ev">
          <button
            type="button"
            class="play"
            class:playing={playing[e.id]}
            aria-label="Play “{e.name}”"
            title="Play"
            onclick={() => preview(e.id)}
          >
            <svg class="icon" width="14" height="14" viewBox="0 0 24 24" aria-hidden="true"><path d={PLAY} /></svg>
          </button>
          <div class="text">
            <label class="label" for="sfx-on-{e.id}">{e.name}</label>
            <span class="hint">{e.hint}</span>
          </div>
          <div class="range small">
            <Slider
              id="sfx-vol-{e.id}"
              min={0}
              max={100}
              step={5}
              value={ev}
              label="{e.name} volume"
              valuetext="{ev} %"
              disabled={!e.on}
              oninput={(x) => (liveEvent = { ...liveEvent, [e.id]: x.currentTarget.valueAsNumber })}
              onchange={(x) => setEventVolume(e.id, x.currentTarget.valueAsNumber)}
            />
            <output for="sfx-vol-{e.id}">{ev} %</output>
          </div>
          <Switch id="sfx-on-{e.id}" checked={e.on} onchange={(x) => update({ events: { [e.id]: { on: x.currentTarget.checked } } })} />
        </div>
      {/each}
    </div>
  {/if}

  {#if show('sounds-quiet')}
    <h3>When to stay quiet</h3>
    <div class="card" id="sounds-quiet">
      <div class="row">
        <div class="text">
          <label class="label" for="sfx-private">Play in private windows</label>
          <span class="hint">Off: private windows make no sound effects.</span>
        </div>
        <Switch id="sfx-private" checked={v.private} onchange={(e) => update({ private: e.currentTarget.checked })} />
      </div>
      <div class="row">
        <div class="text">
          <label class="label" for="sfx-busy">Stay quiet while you present or play</label>
          <span class="hint">
            During presentations, full-screen games and apps, and Windows quiet hours. Muting Windows silences them
            too.
          </span>
        </div>
        <Switch id="sfx-busy" checked={v.quietWhenBusy} onchange={(e) => update({ quietWhenBusy: e.currentTarget.checked })} />
      </div>
      <div class="row">
        <div class="text">
          <span class="label">Reset sound settings</span>
          <span class="hint">Style, volumes and every sound back to how they came. Sound effects stay {v.enabled ? 'on' : 'off'}.</span>
        </div>
        <button class="button" type="button" onclick={reset}>Reset</button>
      </div>
    </div>
  {/if}
{/if}

<style>
  /* Only what settings.css has no shared style for: volume sliders, the style cards and the event rows. */
  .range {
    display: flex;
    flex: none;
    align-items: center;
    gap: var(--space-3);
    width: 220px;
  }
  .range.small {
    width: 168px;
  }
  output {
    width: 44px;
    color: var(--text-secondary);
    font-size: var(--text-sm);
    font-variant-numeric: tabular-nums;
    text-align: right;
  }

  .packs {
    display: grid;
    grid-template-columns: repeat(4, minmax(0, 1fr));
    gap: var(--space-3);
  }
  .pack {
    position: relative;
    display: grid;
    justify-items: center;
    gap: 2px;
    padding: var(--space-3) var(--space-2);
    border-radius: var(--st-radius-inner, var(--radius-lg));
    box-shadow: inset 0 0 0 var(--border-w) var(--border-strong);
    text-align: center;
    cursor: pointer;
    transition:
      background-color var(--motion-micro) var(--ease-standard),
      box-shadow var(--motion-micro) var(--ease-standard);
  }
  .pack:hover {
    background: var(--surface-hover);
  }
  .pack.selected {
    box-shadow: inset 0 0 0 var(--focus-w) var(--accent);
  }
  .pack.selected .name {
    color: var(--accent);
    font-weight: var(--weight-semibold);
  }
  .pack:has(:focus-visible) {
    outline: var(--focus-w) solid var(--focus-ring);
    outline-offset: 2px;
  }
  .pack input {
    position: absolute;
    opacity: 0;
    pointer-events: none;
  }
  .wave {
    margin-bottom: var(--space-1);
    fill: none;
    stroke: var(--text-secondary);
    stroke-width: 1.5;
    stroke-linecap: round;
    stroke-linejoin: round;
  }
  .pack.selected .wave {
    stroke: var(--accent);
  }
  .name {
    font-size: var(--text-md);
  }
  .desc {
    color: var(--text-secondary);
    font-size: var(--text-sm);
    line-height: 1.4;
  }

  .events.off .ev .text {
    opacity: 0.62;
  }
  .ev {
    gap: var(--space-3);
  }
  .play {
    display: grid;
    flex: none;
    place-items: center;
    width: 32px;
    height: 32px;
    padding: 0;
    border: 0;
    border-radius: var(--radius-full);
    background: var(--st-inset);
    box-shadow: inset 0 0 0 var(--border-w) var(--border);
    color: var(--text-secondary);
    cursor: pointer;
    transition:
      background-color var(--motion-micro) var(--ease-standard),
      color var(--motion-micro) var(--ease-standard),
      transform var(--motion-micro) var(--ease-standard);
  }
  .play:hover {
    background: var(--surface-hover);
    color: var(--accent);
  }
  .play:active {
    transform: scale(0.94);
  }
  .play .icon {
    margin-left: 2px;
    fill: currentColor;
  }
  .play.playing {
    background: color-mix(in oklab, var(--accent) 16%, transparent);
    box-shadow: inset 0 0 0 var(--border-w) color-mix(in oklab, var(--accent) 45%, transparent);
    color: var(--accent);
  }
  @media (prefers-reduced-motion: reduce) {
    .play {
      transition: none;
    }
    .play:active {
      transform: none;
    }
  }
  @media (max-width: 760px) {
    .packs {
      grid-template-columns: repeat(2, minmax(0, 1fr));
    }
    .range,
    .range.small {
      width: 100%;
    }
  }
  @media (forced-colors: active) {
    .pack.selected {
      outline: 2px solid Highlight;
    }
  }
</style>
