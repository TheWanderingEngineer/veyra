<script lang="ts">
  // New tab page section of veyra://settings/#newtab (NTP-*): layout, shortcuts, clock, greeting, recently closed,
  // background sync.
  // A lazy chunk (sections.ts). Contract: docs/bridge/newtab.md; newtab.changed arrives through onPageEvent.
  import Select from '../../lib/controls/Select.svelte';
  import Switch from '../../lib/controls/Switch.svelte';
  import { onMount } from 'svelte';
  import type { SectionProps } from './sections';
  import { api, onPageEvent, type NtpConfig } from './api';
  import StatePanel from '../../components/feedback/StatePanel.svelte';

  let { say, show }: SectionProps = $props();

  let ntp: NtpConfig | null = $state(null);
  let failed = $state(false);
  const message = (e: unknown) => (e instanceof Error ? e.message : String(e));

  const load = () =>
    api.newtab().then(
      (c) => ((ntp = c), (failed = false)),
      () => (failed = ntp === null),
    );

  let greetingTimer: ReturnType<typeof setTimeout> | undefined;
  onMount(() => {
    void load();
    const off = onPageEvent((e) => {
      if (e.event === 'newtab.changed' && e.data.what === 'config') void load();
    });
    return () => {
      off();
      clearTimeout(greetingTimer);
    };
  });

  async function set(partial: Record<string, unknown>): Promise<void> {
    try {
      ntp = await api.setNewtab(partial);
    } catch (e) {
      say(`Could not change the new tab page: ${message(e)}`, true);
      void load();
    }
  }

  function onGreetingInput(value: string): void {
    clearTimeout(greetingTimer);
    greetingTimer = setTimeout(() => void set({ greetingName: value }), 400);
  }
</script>

{#if !ntp}
  <div class="card">
    <div class="row">
      {#if failed}
        <StatePanel compact kind="error" title="New tab page options are not available." action={{ label: 'Try again', run: load }} />
      {:else}
        <StatePanel compact kind="loading" />
      {/if}
    </div>
  </div>
{:else}
  {@const style = ntp.style}
  {#if show('ntp-style') || (show('ntp-tiles') && style !== 'minimal')}
    <div class="card">
      {#if show('ntp-style')}
        <div class="row" id="ntp-style">
          <div class="text">
            <label class="label" for="ntp-style-select">Layout</label>
            <span class="hint">What a new tab shows first: a search field, a large clock, or just the Veyra mark.</span>
          </div>
          <Select
            id="ntp-style-select"
            value={style as string}
            options={[
              { value: 'search', label: 'Search' },
              { value: 'minimal', label: 'Minimal' },
              { value: 'clock', label: 'Clock' },
            ]}
            onchange={(v) => set({ style: v })}
          />
        </div>
      {/if}
      {#if show('ntp-tiles') && style !== 'minimal'}
        <div class="row" id="ntp-tiles">
          <div class="text">
            <label class="label" for="ntp-shortcuts">Show shortcuts</label>
            <span class="hint">For the {style === 'clock' ? 'Clock' : 'Search'} layout.</span>
          </div>
          <Switch id="ntp-shortcuts" checked={ntp.tiles[style].shortcuts} onchange={(e) => set({ [style]: { shortcuts: e.currentTarget.checked } })} />
        </div>
        <div class="row">
          <div class="text">
            <label class="label" for="ntp-topsites">Fill free tiles with most visited sites</label>
            <span class="hint">Sites you visit often.</span>
          </div>
          <Switch id="ntp-topsites" checked={ntp.tiles[style].topSites} onchange={(e) => set({ [style]: { topSites: e.currentTarget.checked } })} />
        </div>
      {/if}
    </div>
  {/if}

  {#if show('ntp-clock') || show('ntp-greeting') || show('ntp-closed')}
    <h3>Widgets</h3>
    <div class="card">
      {#if show('ntp-clock')}
        <div class="row" id="ntp-clock">
          <div class="text"><label class="label" for="ntp-24h">24-hour clock</label></div>
          <Switch id="ntp-24h" checked={ntp.clock24h} onchange={(e) => set({ clock24h: e.currentTarget.checked })} />
        </div>
      {/if}
      {#if show('ntp-greeting')}
        <div class="row" id="ntp-greeting">
          <div class="text">
            <label class="label" for="ntp-name">Name in the greeting</label>
            <span class="hint">Stays on this device.</span>
          </div>
          <input id="ntp-name" class="field" type="text" maxlength="40" value={ntp.greetingName} placeholder="Optional" autocomplete="off" oninput={(e) => onGreetingInput(e.currentTarget.value)} />
        </div>
      {/if}
      {#if show('ntp-closed')}
        <div class="row" id="ntp-closed">
          <div class="text"><label class="label" for="ntp-recent">Show recently closed tabs</label></div>
          <Switch id="ntp-recent" checked={ntp.recentlyClosed} onchange={(e) => set({ recentlyClosed: e.currentTarget.checked })} />
        </div>
      {/if}
    </div>
  {/if}

  {#if show('ntp-sync')}
    <h3>Background</h3>
    <div class="card">
      <div class="row" id="ntp-sync">
        <div class="text">
          <label class="label" for="ntp-sync-bg">Sync background across devices</label>
          <span class="hint">
            Devices signed in to sync share the new tab background and its dim, blur and brightness. Your own picture
            stays on this device. When off, this device keeps its own background.
          </span>
        </div>
        <Switch id="ntp-sync-bg" checked={ntp.syncBackground} onchange={(e) => set({ syncBackground: e.currentTarget.checked })} />
      </div>
    </div>
  {/if}
{/if}
