<script lang="ts">
  // Ambient sounds in the sidebar footer (AMB-002, AMB-013). Click: play/pause the last mix. The chevron or a
  // right-click: the mini-player (open.ts + AmbientPopover.svelte, a lazy chunk). While playing, the icon turns into
  // a small animated level indicator: its styles (ambient.css) load on the first play, so this startup part stays
  // tiny. The chevron is hidden in the icon rail (styles/rail.css). Contract: docs/bridge/ambient.md.
  import Icon from '../Icon.svelte';
  import { call, onFeatureEvent, ui } from '../../lib/store.svelte';

  let st: Record<string, unknown> = $state.raw({});
  const apply = (d: unknown) => {
    if (d && typeof d === 'object') {
      st = d as Record<string, unknown>;
      if (st.playing) void import('./ambient.css');
    }
  };
  const run = (cmd: string) => call(cmd).then(apply, () => {});
  $effect(() => {
    if (ui.connected) void run('ambient.getState');
  });
  $effect(() => onFeatureEvent('ambient.changed', apply));

  function expand(e: Event): void {
    e.preventDefault();
    const from = e.currentTarget as HTMLElement;
    void import('./open').then((m) => m.toggle(from));
  }
</script>

{#if st.showButton === true}
  <button
    data-amb
    class="icon-button"
    class:amb-on={st.playing}
    type="button"
    aria-pressed={st.playing === true}
    aria-label="Ambient sounds"
    title="Ambient sounds"
    onclick={() => run('ambient.toggle')}
    oncontextmenu={expand}
  >
    <Icon name="ambient" /><span class="amb-eq" hidden><i></i><i></i><i></i><i></i></span>
  </button>
  <button data-amb class="icon-button amb-x" type="button" aria-label="Ambient sounds mixer" aria-haspopup="dialog" aria-expanded="false" onclick={expand}>
    <svg class="icon" width="12" height="12" viewBox="0 0 24 24" aria-hidden="true"><path d="M6 15l6-6 6 6" /></svg>
  </button>
{/if}

<style>
  .amb-x {
    width: 14px;
  }
</style>
