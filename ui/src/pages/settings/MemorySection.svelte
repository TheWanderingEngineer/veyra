<script lang="ts">
  // Memory section of veyra://settings/#memory (MEM-001, MEM-002, PERF-044): when background tabs go to sleep, whether
  // pinned tabs may, and the sites that never do; MEM-008: Veyra's own usage, live (meters.sample once a second while shown). A lazy chunk (sections.ts). memory.changed arrives through
  // onPageEvent. Data layer: ./memoryApi.ts.
  import { onMount } from 'svelte';
  import Select from '../../lib/controls/Select.svelte';
  import Switch from '../../lib/controls/Switch.svelte';
  import type { SectionProps } from './sections';
  import { api, onPageEvent } from './api';
  import { duration, memory, parseMemory, SITE_MAX, SLEEP_AFTER, type MemorySettings, type SleepAfter } from './memoryApi';
  import StatePanel from '../../components/feedback/StatePanel.svelte';
  import Meters from '../../components/meters/Meters.svelte';

  let { say, show }: SectionProps = $props();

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

{#if show('memory-usage')}
  <div class="card">
    <div class="row column" id="memory-usage">
      <div class="text">
        <span class="label">Veyra's usage right now</span>
        <span class="hint">All of Veyra's processes together: tabs, extensions and the browser itself.</span>
      </div>
      <Meters sample={() => api.call('meters.sample')} />
    </div>
  </div>
{/if}

{#if failed}
  <div class="card"><div class="row"><StatePanel compact kind="error" title="Memory settings are not available." action={{ label: 'Try again', run: load }} /></div></div>
{:else if !m}
  <div class="card"><div class="row"><StatePanel compact kind="loading" /></div></div>
{:else}
  {@const s = m}
  {#if show('memory-sleep') || show('memory-pinned')}
    <div class="card">
      {#if show('memory-sleep')}
        <div class="row" id="memory-sleep">
          <div class="text">
            <label class="label" for="memory-after">Put inactive tabs to sleep</label>
            <span class="hint">A sleeping tab frees its memory and reloads when you select it again. Tabs playing sound, using the camera or microphone, or with text you typed stay awake.</span>
          </div>
          <Select
            id="memory-after"
            value={s.sleepAfter}
            options={SLEEP_AFTER.map((v) => ({ value: v, label: label(v, s) }))}
            onchange={(v) => update({ sleepAfter: v })}
          />
        </div>
      {/if}
      {#if show('memory-pinned')}
        <div class="row" id="memory-pinned">
          <div class="text">
            <label class="label" for="memory-pinned-switch">Let pinned tabs sleep too</label>
            <span class="hint">Off: pinned tabs always stay awake.</span>
          </div>
          <Switch
            id="memory-pinned-switch"
            checked={s.sleepPinned}
            disabled={s.sleepAfter === 'off'}
            onchange={(e) => update({ sleepPinned: e.currentTarget.checked })}
          />
        </div>
      {/if}
    </div>
  {/if}

  {#if show('memory-sites')}
    <h3>Exceptions</h3>
    <div class="card">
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
          <input class="field"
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
{/if}
