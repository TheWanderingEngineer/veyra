<script lang="ts">
  // Ambient sounds section of veyra://settings/#ambient (AMB-002, AMB-004, AMB-007, AMB-008): the footer button, the
  // default mix and playing at launch, what happens when a tab plays sound, fades, the saved mixes and the sources
  // added from YouTube links (AmbientYoutube.svelte, AMB-006). A lazy chunk
  // (sections.ts) using the shared row markup (settings.css); events arrive through onPageEvent. Contract:
  // docs/bridge/ambient.md; data layer: components/ambient/model.ts.
  import { onMount } from 'svelte';
  import type { SectionProps } from './sections';
  import { api, onPageEvent } from './api';
  import { parseLibrary, parseSettings, parseState, type AmbientSettings, type AmbientState, type Library } from '../../components/ambient/model';
  import StatePanel from '../../components/feedback/StatePanel.svelte';
  import AmbientYoutube from './AmbientYoutube.svelte';
  import Select from '../../lib/controls/Select.svelte';
  import Slider from '../../lib/controls/Slider.svelte';
  import Switch from '../../lib/controls/Switch.svelte';

  let { say, show }: SectionProps = $props();

  let s = $state.raw<AmbientSettings | null>(null);
  let lib: Library = $state.raw({ sounds: [], presets: [], mixes: [], youtube: [] });
  let failed = $state(false);
  // The player (for the seek bar of a source that is part of the mix); null until known.
  let player = $state.raw<AmbientState | null>(null);
  let renaming: string | null = $state(null);
  let newName = $state('');
  const message = (e: unknown) => (e instanceof Error ? e.message : String(e));

  async function load(): Promise<void> {
    try {
      const [settings, library] = await Promise.all([api.call('ambient.getSettings'), api.call('ambient.getLibrary')]);
      s = parseSettings(settings);
      lib = parseLibrary(library);
      failed = false;
    } catch {
      failed = true;
    }
    api.call('ambient.getState').then(
      (v) => (player = parseState(v)),
      () => {},
    );
  }

  onMount(() => {
    void load();
    return onPageEvent((e) => {
      try {
        if (e.event === 'ambient.settingsChanged') s = parseSettings(e.data);
        else if (e.event === 'ambient.mixesChanged') lib = parseLibrary(e.data);
        else if (e.event === 'ambient.changed') player = parseState(e.data);
      } catch {
        /* Malformed event: keep the current state. */
      }
    });
  });

  async function update(patch: Partial<AmbientSettings>): Promise<void> {
    try {
      s = parseSettings(await api.call('ambient.setSettings', patch));
    } catch (e) {
      say(`Could not change the setting: ${message(e)}`, true);
    }
  }

  async function rename(id: string, e: SubmitEvent): Promise<void> {
    e.preventDefault();
    const name = newName.trim();
    if (!name) return;
    try {
      await api.call('ambient.renameMix', { id: Number(id), name });
      renaming = null;
    } catch (err) {
      say(`Could not rename the mix: ${message(err)}`, true);
    }
  }

  async function remove(id: string, name: string): Promise<void> {
    try {
      await api.call('ambient.deleteMix', { id: Number(id) });
      say(`Deleted "${name}"`);
    } catch (e) {
      say(`Could not delete the mix: ${message(e)}`, true);
    }
  }

  const FADES = [0, 500, 1000, 1500, 2000, 3000, 5000];
  const TIMER_FADES = [10, 30, 60, 120, 300];
  const seconds = (ms: number) => (ms === 0 ? 'Off' : `${ms / 1000} s`);
  const minutes = (sec: number) => (sec < 60 ? `${sec} s` : `${sec / 60} min`);
  const names = (ids: string[]) => ids.map((id) => lib.sounds.find((x) => x.id === id)?.name ?? id).join(', ');
  const parts = (mix: Library['presets'][number]['mix']) =>
    [names(mix.layers.map((l) => l.sound)), ...mix.yt.map((l) => lib.youtube.find((y) => y.id === l.source)?.name ?? 'YouTube')]
      .filter(Boolean)
      .join(', ');
  /** The choices, plus the current value when it is none of them (set elsewhere). */
  const choices = (list: number[], cur: number, label: (n: number) => string) =>
    (list.includes(cur) ? list : [...list, cur]).map((n) => ({ value: n, label: label(n) }));
  const mixes = $derived([
    ...lib.presets.map((p) => ({ value: p.id, label: p.name, group: 'Presets' })),
    ...lib.mixes.map((m) => ({ value: `mix:${m.id}`, label: m.name, group: 'Your mixes' })),
  ]);
  const DUCK: { value: AmbientSettings['duckMode']; label: string }[] = [
    { value: 'duck', label: 'Lower the volume' },
    { value: 'pause', label: 'Pause' },
    { value: 'ignore', label: 'Keep playing' },
  ];
</script>

{#if failed}
  <div class="card"><div class="row"><StatePanel compact kind="error" title="Ambient sound settings are not available." action={{ label: 'Try again', run: load }} /></div></div>
{:else if !s}
  <div class="card"><div class="row"><StatePanel compact kind="loading" /></div></div>
{:else}
  {@const v = s}
  {#if show('ambient-button') || show('ambient-default') || show('ambient-launch')}
    <div class="card">
      {#if show('ambient-button')}
        <div class="row" id="ambient-button">
          <div class="text">
            <label class="label" for="amb-button">Show the ambient button in the sidebar</label>
            <span class="hint">Click it to play or pause; right-click it or use its arrow for the mixer. The command palette always has "Play or pause ambient sounds".</span>
          </div>
          <Switch id="amb-button" checked={v.showButton} onchange={(e) => update({ showButton: e.currentTarget.checked })} />
        </div>
      {/if}
      {#if show('ambient-default')}
        <div class="row" id="ambient-default">
          <div class="text">
            <label class="label" for="amb-default">Default mix</label>
            <span class="hint">Plays the first time you start ambient sounds, and when Veyra starts if that is on.</span>
          </div>
          <Select id="amb-default" value={v.defaultMix} options={mixes} onchange={(m) => update({ defaultMix: m })} />
        </div>
      {/if}
      {#if show('ambient-launch')}
        <div class="row" id="ambient-launch">
          <div class="text">
            <label class="label" for="amb-launch">Play when Veyra starts</label>
            <span class="hint">Starts the default mix with the first window.</span>
          </div>
          <Switch id="amb-launch" checked={v.startOnLaunch} onchange={(e) => update({ startOnLaunch: e.currentTarget.checked })} />
        </div>
      {/if}
    </div>
  {/if}

  {#if show('ambient-ducking')}
    <h3>When a tab plays sound</h3>
    <div class="card">
      <div class="row" id="ambient-ducking">
        <div class="text">
          <label class="label" for="amb-duck">While a video, call or other page sound plays</label>
          <span class="hint">Muted tabs do not count. The sound comes back gently when the tab is quiet again.</span>
        </div>
        <Select id="amb-duck" value={v.duckMode} options={DUCK} onchange={(m) => update({ duckMode: m })} />
      </div>
      <div class="row">
        <div class="text">
          <label class="label" for="amb-level">Lowered volume</label>
          <span class="hint">Of the mix's volume, while the tab plays.</span>
        </div>
        <div class="range">
          <Slider
            id="amb-level"
            min={0}
            max={80}
            step={5}
            value={v.duckLevel}
            disabled={v.duckMode !== 'duck'}
            onchange={(e) => update({ duckLevel: e.currentTarget.valueAsNumber })}
          />
          <output for="amb-level">{v.duckLevel} %</output>
        </div>
      </div>
    </div>
  {/if}

  {#if show('ambient-fades')}
    <h3>Fades</h3>
    <div class="card" id="ambient-fades">
      <div class="row">
        <div class="text"><label class="label" for="amb-fade-in">Fade in when playing</label></div>
        <Select id="amb-fade-in" value={v.fadeInMs} options={choices(FADES, v.fadeInMs, seconds)} onchange={(ms) => update({ fadeInMs: ms })} />
      </div>
      <div class="row">
        <div class="text"><label class="label" for="amb-fade-out">Fade out when pausing</label></div>
        <Select id="amb-fade-out" value={v.fadeOutMs} options={choices(FADES, v.fadeOutMs, seconds)} onchange={(ms) => update({ fadeOutMs: ms })} />
      </div>
      <div class="row">
        <div class="text">
          <label class="label" for="amb-timer-fade">Sleep timer fade-out</label>
          <span class="hint">How long the sound fades before the sleep timer stops it.</span>
        </div>
        <Select id="amb-timer-fade" value={v.timerFadeSec} options={choices(TIMER_FADES, v.timerFadeSec, minutes)} onchange={(sec) => update({ timerFadeSec: sec })} />
      </div>
    </div>
  {/if}

  {#if show('ambient-mixes')}
    <h3>Your mixes</h3>
    <div class="card">
      <div class="row column" id="ambient-mixes">
        {#if lib.mixes.length}
          <ul class="list">
            {#each lib.mixes as m (m.id)}
              <li>
                {#if renaming === m.id}
                  <form class="add" onsubmit={(e) => rename(m.id, e)}>
                    <!-- svelte-ignore a11y_autofocus -->
                    <input class="field" bind:value={newName} maxlength="60" aria-label="New name for {m.name}" autofocus />
                    <button class="link-button" type="submit">Save</button>
                    <button class="link-button" type="button" onclick={() => (renaming = null)}>Cancel</button>
                  </form>
                {:else}
                  <span class="text">
                    <span class="label">{m.name}</span>
                    <span class="hint">{parts(m.mix)}</span>
                  </span>
                  <span class="actions">
                    <button class="link-button" type="button" onclick={() => ((renaming = m.id), (newName = m.name))}>Rename</button>
                    <button class="link-button" type="button" aria-label="Delete {m.name}" onclick={() => remove(m.id, m.name)}>Delete</button>
                  </span>
                {/if}
              </li>
            {/each}
          </ul>
        {:else}
          <span class="hint">Mixes you save in the sidebar's ambient mixer appear here.</span>
        {/if}
        <span class="hint">
          The built-in sounds are generated on this device: nothing is downloaded or streamed. Nothing about what or
          when you listen is recorded.
        </span>
      </div>
    </div>
  {/if}

  {#if show('ambient-youtube')}
    <h3>YouTube sources</h3>
    <AmbientYoutube sources={lib.youtube} {player} onstate={(v) => (player = parseState(v))} {say} />
  {/if}
{/if}

<style>
  /* Only what settings.css has no shared style for: the duck level slider and the mix rows' actions. */
  .range {
    display: flex;
    flex: none;
    align-items: center;
    gap: var(--space-3);
    width: 220px;
  }
  output {
    width: 40px;
    color: var(--text-secondary);
    font-size: var(--text-sm);
    font-variant-numeric: tabular-nums;
    text-align: right;
  }
  li .text {
    padding: var(--space-1) 0;
  }
  .actions {
    display: flex;
    flex: none;
    gap: var(--space-2);
  }
  form.add {
    flex: 1;
    align-items: center;
    padding: var(--space-1) 0;
  }
</style>
