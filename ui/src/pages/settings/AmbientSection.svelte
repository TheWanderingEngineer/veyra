<script lang="ts">
  // Ambient sounds section of veyra://settings/#ambient (AMB-002, AMB-004, AMB-007, AMB-008): the footer button, the
  // default mix and playing at launch, what happens when a tab plays sound, fades, and the saved mixes. A lazy chunk
  // that renders its own <section> (like MemorySection.svelte); events arrive through onPageEvent. Contract:
  // docs/bridge/ambient.md; data layer: components/ambient/model.ts.
  import { onMount, tick } from 'svelte';
  import { api, onPageEvent } from './api';
  import { parseLibrary, parseSettings, type AmbientSettings, type Library } from '../../components/ambient/model';
  import StatePanel from '../../components/feedback/StatePanel.svelte';

  let { say }: { say: (message: string, error?: boolean) => void } = $props();

  let s = $state.raw<AmbientSettings | null>(null);
  let lib: Library = $state.raw({ sounds: [], presets: [], mixes: [] });
  let failed = $state(false);
  let renaming: string | null = $state(null);
  let newName = $state('');
  let section: HTMLElement | undefined = $state();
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
    // A deep link (the mini-player's settings button) may arrive before this chunk: scroll once loaded.
    void load().then(async () => {
      if (location.hash !== '#ambient') return;
      await tick();
      section?.scrollIntoView({ block: 'start' });
    });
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
  const sounds = (ids: string[]) =>
    ids.map((id) => lib.sounds.find((x) => x.id === id)?.name ?? id).join(', ');
</script>

<section id="ambient" aria-labelledby="ambient-title" bind:this={section}>
  <h2 id="ambient-title">Ambient sounds</h2>
  {#if failed}
    <div class="card"><div class="row"><StatePanel compact kind="error" title="Ambient sound settings are not available." action={{ label: 'Try again', run: load }} /></div></div>
  {:else if !s}
    <div class="card"><div class="row"><StatePanel compact kind="loading" /></div></div>
  {:else}
    {@const v = s}
    <div class="card">
      <div class="row" id="ambient-button">
        <div class="text">
          <label class="label" for="amb-button">Show the ambient button in the sidebar</label>
          <span class="hint">Click it to play or pause; right-click or use its arrow for the mixer. The command palette always has "Play or pause ambient sounds".</span>
        </div>
        <input id="amb-button" class="switch" type="checkbox" role="switch" checked={v.showButton} onchange={(e) => update({ showButton: e.currentTarget.checked })} />
      </div>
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
      <div class="row" id="ambient-launch">
        <div class="text">
          <label class="label" for="amb-launch">Play when Veyra starts</label>
          <span class="hint">Starts the default mix with the first window.</span>
        </div>
        <input id="amb-launch" class="switch" type="checkbox" role="switch" checked={v.startOnLaunch} onchange={(e) => update({ startOnLaunch: e.currentTarget.checked })} />
      </div>
    </div>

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
      <div class="row" id="ambient-duck-level">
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

    <h3>Fades</h3>
    <div class="card">
      <div class="row" id="ambient-fade-in">
        <div class="text"><label class="label" for="amb-fade-in">Fade in when playing</label></div>
        <select id="amb-fade-in" onchange={(e) => update({ fadeInMs: Number(e.currentTarget.value) })}>
          {#each FADES as ms (ms)}<option value={ms} selected={v.fadeInMs === ms}>{seconds(ms)}</option>{/each}
          {#if !FADES.includes(v.fadeInMs)}<option value={v.fadeInMs} selected>{seconds(v.fadeInMs)}</option>{/if}
        </select>
      </div>
      <div class="row" id="ambient-fade-out">
        <div class="text"><label class="label" for="amb-fade-out">Fade out when pausing</label></div>
        <select id="amb-fade-out" onchange={(e) => update({ fadeOutMs: Number(e.currentTarget.value) })}>
          {#each FADES as ms (ms)}<option value={ms} selected={v.fadeOutMs === ms}>{seconds(ms)}</option>{/each}
          {#if !FADES.includes(v.fadeOutMs)}<option value={v.fadeOutMs} selected>{seconds(v.fadeOutMs)}</option>{/if}
        </select>
      </div>
      <div class="row" id="ambient-timer-fade">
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

    <h3>Your mixes</h3>
    <div class="card">
      <div class="row column" id="ambient-mixes">
        {#if lib.mixes.length}
          <ul class="list">
            {#each lib.mixes as m (m.id)}
              <li>
                {#if renaming === m.id}
                  <form class="rename" onsubmit={(e) => rename(m.id, e)}>
                    <!-- svelte-ignore a11y_autofocus -->
                    <input bind:value={newName} maxlength="60" aria-label="New name for {m.name}" autofocus />
                    <button class="link-button" type="submit">Save</button>
                    <button class="link-button" type="button" onclick={() => (renaming = null)}>Cancel</button>
                  </form>
                {:else}
                  <span class="mix">
                    <span class="name">{m.name}</span>
                    <span class="hint">{sounds(m.mix.layers.map((l) => l.sound))}</span>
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
      </div>
    </div>
    <p class="note">
      All sounds are generated on this device: nothing is downloaded or streamed, and nothing about what or when you
      listen is recorded.
    </p>
  {/if}
</section>

<style>
  /* Mirrors the section/card/row/control styles of Settings.svelte (scoped there), like MemorySection.svelte. */
  section {
    margin: var(--space-5) 0;
    scroll-margin-top: 76px;
  }
  h2 {
    margin: 0 0 var(--space-2);
    font-size: var(--text-md);
    font-weight: var(--weight-semibold);
  }
  h3 {
    margin: var(--space-4) 0 var(--space-2);
    color: var(--text-secondary);
    font-size: var(--text-sm);
    font-weight: var(--weight-semibold);
  }
  .card {
    border-radius: var(--radius-lg);
    background: var(--surface);
    box-shadow: inset 0 0 0 var(--border-w) var(--border);
    overflow: hidden;
  }
  .row {
    display: flex;
    align-items: center;
    gap: var(--space-4);
    min-height: 52px;
    padding: var(--space-3) var(--space-4);
    scroll-margin-top: 76px;
  }
  .row + .row {
    border-top: var(--border-w) solid var(--border);
  }
  .row.column {
    flex-direction: column;
    align-items: stretch;
    gap: var(--space-3);
  }
  .text {
    display: flex;
    flex: 1;
    flex-direction: column;
    gap: 2px;
    min-width: 0;
  }
  .label {
    font-weight: var(--weight-medium);
  }
  select,
  .rename input {
    height: var(--control-h);
    padding: 0 var(--space-3);
    border: var(--border-w) solid var(--border-strong);
    border-radius: var(--radius-md);
    background: var(--surface);
  }
  select {
    min-width: 180px;
    max-width: 50%;
  }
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
  .switch {
    appearance: none;
    position: relative;
    flex: none;
    width: 36px;
    height: 20px;
    margin: 0;
    border-radius: var(--radius-full);
    background: var(--border-strong);
    transition: background-color var(--motion-micro) var(--ease-standard);
  }
  .switch::after {
    content: '';
    position: absolute;
    top: 2px;
    left: 2px;
    width: 16px;
    height: 16px;
    border-radius: 50%;
    background: var(--surface);
    box-shadow: 0 1px 2px rgb(0 0 0 / 0.25);
    transition: transform var(--motion-standard) var(--ease-standard);
  }
  .switch:checked {
    background: var(--accent);
  }
  .switch:checked::after {
    transform: translateX(16px);
  }
  .list {
    margin: 0;
    padding: 0;
    list-style: none;
  }
  .list li {
    display: flex;
    align-items: center;
    justify-content: space-between;
    gap: var(--space-3);
    min-height: 44px;
    border-bottom: var(--border-w) solid var(--border);
  }
  .list li:last-child {
    border-bottom: 0;
  }
  .mix {
    display: grid;
    min-width: 0;
  }
  .mix .name {
    font-weight: var(--weight-medium);
  }
  .mix .hint {
    overflow: hidden;
    text-overflow: ellipsis;
    white-space: nowrap;
  }
  .actions,
  .rename {
    display: flex;
    flex: none;
    align-items: center;
    gap: var(--space-2);
  }
  .rename {
    flex: 1;
  }
  .rename input {
    flex: 1;
  }
  .link-button {
    padding: 2px var(--space-1);
    border: 0;
    border-radius: var(--radius-sm);
    background: none;
    color: var(--accent);
    font-size: var(--text-sm);
  }
  .link-button:hover {
    text-decoration: underline;
  }
  .note {
    margin: var(--space-3) var(--space-1) 0;
    color: var(--text-secondary);
    font-size: var(--text-sm);
  }
</style>
