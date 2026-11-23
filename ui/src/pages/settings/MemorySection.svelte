<script lang="ts">
  // Memory section of veyra://settings/#memory (MEM-001, MEM-002, PERF-044): when background tabs go to sleep, whether
  // pinned tabs may, and the sites that never do. A lazy chunk loaded by Settings.svelte (page JS budget); it renders
  // its own <section> like Profiles.svelte. memory.changed arrives through onPageEvent. Data layer: ./memoryApi.ts.
  import { onMount } from 'svelte';
  import { onPageEvent } from './api';
  import { duration, memory, parseMemory, SITE_MAX, SLEEP_AFTER, type MemorySettings, type SleepAfter } from './memoryApi';
  import StatePanel from '../../components/feedback/StatePanel.svelte';

  let { say }: { say: (message: string, error?: boolean) => void } = $props();

  let m = $state.raw<MemorySettings | null>(null);
  let failed = $state(false);
  let newSite = $state('');
  const message = (e: unknown) => (e instanceof Error ? e.message : String(e));

  const load = () =>
    memory.get().then(
      (s) => ((m = s), (failed = false)),
      () => (failed = true),
    );

  onMount(() => {
    void load();
    return onPageEvent((e) => {
      if (e.event !== 'memory.changed') return;
      try {
        m = parseMemory(e.data);
      } catch {
        /* Malformed event: keep the current state. */
      }
    });
  });

  const label = (v: SleepAfter, s: MemorySettings) =>
    v === 'auto'
      ? `Automatic (${duration(s.autoMinutes)}${s.ramGb ? ` for ${s.ramGb} GB of memory` : ''})`
      : v === 'off'
        ? 'Never'
        : `After ${duration(Number(v))}`;

  async function update(patch: { sleepAfter?: SleepAfter; sleepPinned?: boolean }): Promise<void> {
    try {
      m = await memory.set(patch);
    } catch (e) {
      say(`Could not change the setting: ${message(e)}`, true);
    }
  }

  async function addSite(e: SubmitEvent): Promise<void> {
    e.preventDefault();
    const site = newSite.trim();
    if (!site) return;
    try {
      m = await memory.addSite(site);
      newSite = '';
      say(`Tabs of ${site} will stay awake`);
    } catch (err) {
      say(`Could not add the site: ${message(err)}`, true);
    }
  }

  async function removeSite(site: string): Promise<void> {
    try {
      m = await memory.removeSite(site);
      say(`Tabs of ${site} may sleep again`);
    } catch (e) {
      say(`Could not remove the site: ${message(e)}`, true);
    }
  }
</script>

<section id="memory" aria-labelledby="memory-title">
  <h2 id="memory-title">Memory</h2>
  {#if failed}
    <div class="card"><div class="row"><StatePanel compact kind="error" title="Memory settings are not available." action={{ label: 'Try again', run: load }} /></div></div>
  {:else if !m}
    <div class="card"><div class="row"><StatePanel compact kind="loading" /></div></div>
  {:else}
    {@const s = m}
    <div class="card">
      <div class="row" id="memory-sleep">
        <div class="text">
          <label class="label" for="memory-after">Put inactive tabs to sleep</label>
          <span class="hint">A sleeping tab frees its memory and reloads when you select it again. Tabs playing sound, using the camera or microphone, or with text you typed stay awake.</span>
        </div>
        <select id="memory-after" onchange={(e) => update({ sleepAfter: e.currentTarget.value as SleepAfter })}>
          {#each SLEEP_AFTER as v (v)}
            <option value={v} selected={s.sleepAfter === v}>{label(v, s)}</option>
          {/each}
        </select>
      </div>
      <div class="row" id="memory-pinned">
        <div class="text">
          <label class="label" for="memory-pinned-switch">Let pinned tabs sleep too</label>
          <span class="hint">Off: pinned tabs always stay awake.</span>
        </div>
        <input
          id="memory-pinned-switch"
          class="switch"
          type="checkbox"
          role="switch"
          checked={s.sleepPinned}
          disabled={s.sleepAfter === 'off'}
          onchange={(e) => update({ sleepPinned: e.currentTarget.checked })}
        />
      </div>
      <div class="row column" id="memory-sites">
        <div class="text">
          <span class="label">Sites that never sleep</span>
          <span class="hint">Includes their subdomains.</span>
        </div>
        {#if s.neverSleepSites.length > 0}
          <ul class="list">
            {#each s.neverSleepSites as site (site)}
              <li>
                <span>{site}</span>
                <button class="link-button" type="button" aria-label="Let {site} sleep again" onclick={() => removeSite(site)}>Remove</button>
              </li>
            {/each}
          </ul>
        {/if}
        <form class="add" onsubmit={addSite}>
          <input
            type="text"
            value={newSite}
            maxlength={SITE_MAX}
            oninput={(e) => (newSite = e.currentTarget.value)}
            placeholder="example.com"
            aria-label="Site that never sleeps"
            spellcheck="false"
            autocomplete="off"
          />
          <button class="button" type="submit" disabled={!newSite.trim()}>Add site</button>
        </form>
      </div>
    </div>
  {/if}
</section>

<style>
  /* Mirrors the section/card/row/control styles of Settings.svelte (scoped there). */
  section {
    margin: var(--space-5) 0;
    scroll-margin-top: 76px;
  }
  h2 {
    margin: 0 0 var(--space-2);
    font-size: var(--text-md);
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
  .add input {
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
  .switch:disabled {
    opacity: 0.5;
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
    min-height: 32px;
    border-bottom: var(--border-w) solid var(--border);
  }
  .add {
    display: flex;
    gap: var(--space-2);
  }
  .add input {
    flex: 1;
    min-width: 0;
  }
</style>
