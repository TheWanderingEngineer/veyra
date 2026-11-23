<script lang="ts">
  // Ambient sounds section of veyra://settings/#ambient (AMB-002, AMB-004, AMB-007, AMB-008): the footer button, the
  // default mix and playing at launch, what happens when a tab plays sound, fades, and the saved mixes. A lazy chunk
  // (sections.ts) using the shared row markup (settings.css); events arrive through onPageEvent. Contract:
  // docs/bridge/ambient.md; data layer: components/ambient/model.ts.
  import { onMount } from 'svelte';
  import type { SectionProps } from './sections';
  import { api, onPageEvent } from './api';
  import { parseLibrary, parseSettings, type AmbientSettings, type Library } from '../../components/ambient/model';
  import StatePanel from '../../components/feedback/StatePanel.svelte';

  let { say, show }: SectionProps = $props();

  let s = $state.raw<AmbientSettings | null>(null);
  let lib: Library = $state.raw({ sounds: [], presets: [], mixes: [] });
  let failed = $state(false);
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
  }

  onMount(() => {
    void load();
    return onPageEvent((e) => {
      try {
        if (e.event === 'ambient.settingsChanged') s = parseSettings(e.data);
        else if (e.event === 'ambient.mixesChanged') lib = parseLibrary(e.data);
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
          <input id="amb-button" class="switch" type="checkbox" role="switch" checked={v.showButton} onchange={(e) => update({ showButton: e.currentTarget.checked })} />
        </div>
      {/if}
      {#if show('ambient-default')}
        <div class="row" id="ambient-default">
          <div class="text">
            <label class="label" for="amb-default">Default mix</label>
            <span class="hint">Plays the first time you start ambient sounds, and when Veyra starts if that is on.</span>
          </div>
          <select id="amb-default" onchange={(e) => update({ defaultMix: e.currentTarget.value })}>
            <optgroup label="Presets">
              {#each lib.presets as p (p.id)}<option value={p.id} selected={v.defaultMix === p.id}>{p.name}</option>{/each}
            </optgroup>
            {#if lib.mixes.length}
              <optgroup label="Your mixes">
                {#each lib.mixes as m (m.id)}<option value="mix:{m.id}" selected={v.defaultMix === `mix:${m.id}`}>{m.name}</option>{/each}
              </optgroup>
            {/if}
          </select>
        </div>
      {/if}
      {#if show('ambient-launch')}
        <div class="row" id="ambient-launch">
          <div class="text">
            <label class="label" for="amb-launch">Play when Veyra starts</label>
            <span class="hint">Starts the default mix with the first window.</span>
          </div>
          <input id="amb-launch" class="switch" type="checkbox" role="switch" checked={v.startOnLaunch} onchange={(e) => update({ startOnLaunch: e.currentTarget.checked })} />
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
        <select id="amb-duck" onchange={(e) => update({ duckMode: e.currentTarget.value as AmbientSettings['duckMode'] })}>
          <option value="duck" selected={v.duckMode === 'duck'}>Lower the volume</option>
          <option value="pause" selected={v.duckMode === 'pause'}>Pause</option>
          <option value="ignore" selected={v.duckMode === 'ignore'}>Keep playing</option>
        </select>
      </div>
      <div class="row">
        <div class="text">
          <label class="label" for="amb-level">Lowered volume</label>
          <span class="hint">Of the mix's volume, while the tab plays.</span>
        </div>
        <div class="range">
          <input
            id="amb-level"
            type="range"
            min="0"
            max="80"
            step="5"
            value={v.duckLevel}
            style:--v={v.duckLevel / 80}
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
        <select id="amb-fade-in" onchange={(e) => update({ fadeInMs: Number(e.currentTarget.value) })}>
          {#each FADES as ms (ms)}<option value={ms} selected={v.fadeInMs === ms}>{seconds(ms)}</option>{/each}
          {#if !FADES.includes(v.fadeInMs)}<option value={v.fadeInMs} selected>{seconds(v.fadeInMs)}</option>{/if}
        </select>
      </div>
      <div class="row">
        <div class="text"><label class="label" for="amb-fade-out">Fade out when pausing</label></div>
        <select id="amb-fade-out" onchange={(e) => update({ fadeOutMs: Number(e.currentTarget.value) })}>
          {#each FADES as ms (ms)}<option value={ms} selected={v.fadeOutMs === ms}>{seconds(ms)}</option>{/each}
          {#if !FADES.includes(v.fadeOutMs)}<option value={v.fadeOutMs} selected>{seconds(v.fadeOutMs)}</option>{/if}
        </select>
      </div>
      <div class="row">
        <div class="text">
          <label class="label" for="amb-timer-fade">Sleep timer fade-out</label>
          <span class="hint">How long the sound fades before the sleep timer stops it.</span>
        </div>
        <select id="amb-timer-fade" onchange={(e) => update({ timerFadeSec: Number(e.currentTarget.value) })}>
          {#each TIMER_FADES as sec (sec)}<option value={sec} selected={v.timerFadeSec === sec}>{minutes(sec)}</option>{/each}
          {#if !TIMER_FADES.includes(v.timerFadeSec)}<option value={v.timerFadeSec} selected>{minutes(v.timerFadeSec)}</option>{/if}
        </select>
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
                    <span class="hint">{names(m.mix.layers.map((l) => l.sound))}</span>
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
          All sounds are generated on this device: nothing is downloaded or streamed, and nothing about what or when you
          listen is recorded.
        </span>
      </div>
    </div>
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
  .range input {
    flex: 1;
    height: 18px;
    margin: 0;
    background: transparent;
    appearance: none;
  }
  .range input::-webkit-slider-runnable-track {
    height: 4px;
    border-radius: var(--radius-full);
    background: linear-gradient(to right, var(--accent) calc(var(--v) * 100%), var(--border-strong) 0);
  }
  .range input::-webkit-slider-thumb {
    width: 16px;
    height: 16px;
    margin-top: -6px;
    border-radius: 50%;
    background: var(--surface);
    box-shadow:
      0 0 0 var(--border-w) var(--border-strong),
      0 1px 3px rgb(0 0 0 / 0.25);
    appearance: none;
  }
  .range input:disabled {
    opacity: 0.45;
  }
  .range input:focus-visible {
    outline: none;
  }
  .range input:focus-visible::-webkit-slider-thumb {
    box-shadow: 0 0 0 var(--focus-w) var(--focus-ring);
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
