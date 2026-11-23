<script lang="ts">
  // Ambient sounds in the sidebar footer (AMB-002, AMB-013): only one static button in the startup bundle. Its
  // behavior (state, click = play/pause, the chevron and right-click = mini-player, the level indicator) is control.ts,
  // a lazy chunk loaded right after mount; the button stays hidden until it knows the state. Contract:
  // docs/bridge/ambient.md.
  import Icon from '../Icon.svelte';

  let main: HTMLButtonElement;
  $effect(() => {
    void import('./control').then((m) => m.attach(main));
  });
</script>

<button bind:this={main} data-amb class="icon-button" type="button" hidden aria-label="Ambient sounds" title="Ambient sounds">
  <Icon name="ambient" /><span class="amb-eq" hidden><i></i><i></i><i></i><i></i></span>
</button>
