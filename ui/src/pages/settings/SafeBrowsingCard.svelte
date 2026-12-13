<script lang="ts">
  // "Dangerous sites" in Privacy and security (SAFE-001..003): the switch for warnings about phishing and malware
  // sites, and the local lists behind them (name, size, last update, Update now). Data layer: ./safebrowsingApi.ts.
  import Switch from '../../lib/controls/Switch.svelte';
  import { onMount } from 'svelte';
  import { onPageEvent } from './api';
  import { listLine, safeBrowsing, type SafeBrowsingStatus } from './safebrowsingApi';

  let { say }: { say: (message: string, error?: boolean) => void } = $props();

  const message = (e: unknown) => (e instanceof Error ? e.message : String(e));
  let s = $state.raw<SafeBrowsingStatus | null>(null);
  const load = () => safeBrowsing.get().then((v) => (s = v), () => (s = null));

  async function setEnabled(enabled: boolean): Promise<void> {
    try {
      s = await safeBrowsing.setEnabled(enabled);
    } catch (e) {
      say(`Could not change the setting: ${message(e)}`, true);
      void load();
    }
  }
  async function update(): Promise<void> {
    try {
      await safeBrowsing.update();
      void load();
    } catch (e) {
      say(`Could not update the lists: ${message(e)}`, true);
    }
  }

  onMount(() => {
    void load();
    return onPageEvent((e) => {
      if (e.event === 'safebrowsing.changed') void load();
    });
  });
</script>

<h3>Dangerous sites</h3>
<div class="card">
  <div class="row" id="safe-browsing">
    <div class="text">
      <label class="label" for="sb-enabled">Warn about dangerous sites</label>
      <span class="hint">
        Veyra checks every site you open against lists of phishing and malware sites kept on this computer. Nothing
        about the sites you visit is sent anywhere.
      </span>
    </div>
    <Switch id="sb-enabled" disabled={!s} checked={s?.enabled ?? true} onchange={(e) => setEnabled(e.currentTarget.checked)} />
  </div>
  <div class="row column" id="safe-browsing-lists">
    <div class="text">
      <span class="label">Lists</span>
      <span class="hint">
        Downloaded from the malware-filter project every 12 hours.
        {#if s?.lastCheck}Last checked {new Date(s.lastCheck).toLocaleString()}.{/if}
      </span>
    </div>
    {#if s}
      <ul class="list">
        {#each s.lists as l (l.id)}
          <li>
            <span>
              <strong>{l.name}</strong>
              <span class="hint">{listLine(l)}</span>
              <span class="hint">From {l.sources}. Licence: {l.license}.</span>
            </span>
          </li>
        {/each}
      </ul>
      <div class="add">
        <button class="button" type="button" id="sb-update" disabled={s.updating} onclick={update}>
          {s.updating ? 'Updating…' : 'Update now'}
        </button>
      </div>
    {/if}
  </div>
</div>
