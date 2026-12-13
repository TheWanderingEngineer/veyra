<script lang="ts">
  // Downloads section of veyra://settings/#downloads (DL-*): where files are saved, whether to ask, and
  // whether risky downloads wait for Keep / Discard (DL-010). A lazy chunk
  // (sections.ts); preferences through ./prefs.svelte.ts.
  import Switch from '../../lib/controls/Switch.svelte';
  import type { SectionProps } from './sections';
  import { prefs } from './prefs.svelte';
  import StatePanel from '../../components/feedback/StatePanel.svelte';

  let { show }: SectionProps = $props();

  const dir = $derived(prefs.get('downloads.directory'));
  const ask = $derived(prefs.get('downloads.askWhere'));
  const warn = $derived(prefs.get('downloads.warnRisky'));
</script>

<div class="card">
  {#if !dir && !ask}
    <div class="row">
      {#if prefs.settled}
        <StatePanel compact kind="error" title="Download options are not available in this build." />
      {:else}
        <StatePanel compact kind="loading" />
      {/if}
    </div>
  {/if}
  {#if dir && show('download-folder')}
    <div class="row" id="download-folder">
      <div class="text">
        <span class="label">Location</span>
        <span class="hint mono">{dir.value === '' ? 'Default Downloads folder' : String(dir.value)}</span>
      </div>
      {#if dir.value !== ''}
        <button class="button" type="button" onclick={() => prefs.reset('downloads.directory')}>Use default</button>
      {/if}
    </div>
  {/if}
  {#if ask && show('download-ask')}
    <div class="row" id="download-ask">
      <div class="text">
        <label class="label" for="dl-ask">Ask where to save each file</label>
        <span class="hint">Off: files go straight to the location above.</span>
      </div>
      <Switch id="dl-ask" checked={ask.value === true} disabled={!ask.editable} onchange={(e) => prefs.set('downloads.askWhere', e.currentTarget.checked)} />
    </div>
  {/if}
  {#if warn && show('download-warn')}
    <div class="row" id="download-warn">
      <div class="text">
        <label class="label" for="dl-warn">Warn about risky downloads</label>
        <span class="hint"
          >Asks before saving a program a site starts without your click, one sent over http or named to look like a
          document, and Windows files that can leak your sign-in. Ordinary downloads never ask.</span
        >
      </div>
      <Switch id="dl-warn" checked={warn.value !== false} disabled={!warn.editable} onchange={(e) => prefs.set('downloads.warnRisky', e.currentTarget.checked)} />
    </div>
  {/if}
</div>
