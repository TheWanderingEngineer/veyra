<script lang="ts">
  // Default browser section of veyra://settings/#default (ONB-002, ONB-003). Windows 11 does not let apps make
  // themselves the default: "Make default" opens Settings > Default apps on Veyra's page, and the state is read again
  // whenever this page gets the focus back. A lazy chunk (sections.ts). Contract:
  // docs/bridge/defaultbrowser.md; replies are untrusted and validated here.
  import { onMount } from 'svelte';
  import { api } from './api';
  import StatePanel from '../../components/feedback/StatePanel.svelte';

  interface State {
    supported: boolean;
    installed: boolean;
    registered: boolean;
    state: 'default' | 'partial' | 'other';
  }

  let s = $state.raw<State | null>(null);
  let error = $state('');

  function parse(v: unknown): State {
    const o = (typeof v === 'object' && v !== null ? v : {}) as Record<string, unknown>;
    const state = o.state === 'default' || o.state === 'partial' ? o.state : 'other';
    return { supported: o.supported === true, installed: o.installed === true, registered: o.registered === true, state };
  }

  const load = () =>
    api.call('defaultbrowser.getState').then(
      (v) => ((s = parse(v)), (error = '')),
      () => (error = 'Default browser settings are not available.'),
    );

  onMount(() => {
    void load();
    const again = () => {
      if (document.visibilityState === 'visible') void load();
    };
    window.addEventListener('focus', again);
    document.addEventListener('visibilitychange', again);
    return () => {
      window.removeEventListener('focus', again);
      document.removeEventListener('visibilitychange', again);
    };
  });

  async function makeDefault(): Promise<void> {
    try {
      await api.call('defaultbrowser.openSettings');
      error = '';
    } catch (e) {
      error = `Could not open Windows Settings: ${e instanceof Error ? e.message : String(e)}`;
    }
  }
</script>

<div class="card">
  <div class="row" id="default-state">
    <div class="text">
      {#if s}
        <span class="label">
          {s.state === 'default'
            ? 'Veyra is your default browser'
            : s.state === 'partial'
              ? 'Veyra opens only some web links'
              : 'Veyra is not your default browser'}
        </span>
        <span class="hint">
          {#if !s.supported}
            Making Veyra the default browser is not available on this system yet.
          {:else if !s.installed}
            This copy of Veyra is not installed, so Windows cannot open links with it. Install Veyra with its
            installer (veyra-setup) first.
          {:else if !s.registered}
            Windows does not know this copy of Veyra yet. Run the Veyra installer again to register it.
          {:else if s.state !== 'default'}
            Make default opens Windows Settings at Default apps for Veyra: choose Set default there. Veyra never
            changes this on its own.
          {:else}
            Links and web pages from other apps open in Veyra.
          {/if}
        </span>
      {/if}
      {#if error}<span class="hint warn" role="alert">{error}</span>{:else if !s}<StatePanel compact kind="loading" />{/if}
    </div>
    {#if s && s.registered && s.state !== 'default'}
      <button class="button" type="button" onclick={makeDefault}>Make default</button>
    {/if}
  </div>
</div>
