<script lang="ts">
  // "Clipboard commands" in Privacy and security (SAFE-004): the switch for the warning when a site puts a command on
  // the clipboard (fake "verify you are human" pages), and the sites whose install commands are not warned about.
  // Data layer: ./clipguardApi.ts.
  import Switch from '../../lib/controls/Switch.svelte';
  import { onMount } from 'svelte';
  import { onPageEvent } from './api';
  import { clipGuard, type ClipGuardStatus } from './clipguardApi';

  let { say }: { say: (message: string, error?: boolean) => void } = $props();

  const message = (e: unknown) => (e instanceof Error ? e.message : String(e));
  let s = $state.raw<ClipGuardStatus | null>(null);
  const load = () => clipGuard.get().then((v) => (s = v), () => (s = null));

  async function setEnabled(enabled: boolean): Promise<void> {
    try {
      s = await clipGuard.setEnabled(enabled);
    } catch (e) {
      say(`Could not change the setting: ${message(e)}`, true);
      void load();
    }
  }
  async function remove(site: string): Promise<void> {
    try {
      s = await clipGuard.removeSite(site);
      say(`Veyra will warn again when ${site} copies a command`);
    } catch (e) {
      say(`Could not remove ${site}: ${message(e)}`, true);
    }
  }

  onMount(() => {
    void load();
    return onPageEvent((e) => {
      if (e.event === 'clipguard.changed') void load();
    });
  });
</script>

<h3>Clipboard commands</h3>
<div class="card">
  <div class="row" id="clipboard-commands">
    <div class="text">
      <label class="label" for="cg-enabled">Warn when a site copies a command</label>
      <span class="hint">
        Fake “verify you are human” pages copy a hidden command and ask you to paste it into Win+R or a terminal. Veyra
        warns you, and removes the command when it is clearly harmful.
      </span>
    </div>
    <Switch id="cg-enabled" disabled={!s} checked={s?.enabled ?? true} onchange={(e) => setEnabled(e.currentTarget.checked)} />
  </div>
  {#if s && s.allowedSites.length > 0}
    <div class="row column" id="clipboard-allowed-sites">
      <div class="text">
        <span class="label">Sites allowed to copy install commands</span>
        <span class="hint">Hidden commands are always removed, even on these sites.</span>
      </div>
      <ul class="list">
        {#each s.allowedSites as site (site)}
          <li>
            <span>{site}</span>
            <button class="link-button" type="button" aria-label="Warn about commands from {site} again" onclick={() => remove(site)}>Remove</button>
          </li>
        {/each}
      </ul>
    </div>
  {/if}
</div>
