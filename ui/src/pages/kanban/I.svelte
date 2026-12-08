<script lang="ts">
  // One stroke icon (./icons.ts); decorative: the button around it carries the name.
  let { d, size = 16 }: { d: string; size?: number } = $props();
</script>

<svg class="i" width={size} height={size} viewBox="0 0 24 24" aria-hidden="true" focusable="false"><path {d} /></svg>

<style>
  .i {
    flex: none;
    fill: none;
    stroke: currentColor;
    stroke-width: 1.75;
    stroke-linecap: round;
    stroke-linejoin: round;
  }
</style>
