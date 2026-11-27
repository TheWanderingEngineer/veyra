<script lang="ts">
  // An icon of the vault page's frame (./frameIcons.ts), drawn like components/stash/VIcon.svelte.
  import { FRAME_ICONS, type FrameIconName } from './frameIcons';

  let { name, size = 16 }: { name: FrameIconName; size?: number } = $props();
</script>

<svg class="vi" width={size} height={size} viewBox="0 0 24 24" aria-hidden="true" focusable="false">
  {#each FRAME_ICONS[name] as d (d)}<path {d} />{/each}
</svg>

<style>
  .vi {
    display: block;
    flex: none;
    fill: none;
    stroke: currentColor;
    stroke-width: 1.75;
    stroke-linecap: round;
    stroke-linejoin: round;
  }
</style>
