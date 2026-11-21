<script lang="ts">
  // The Fold mark (branding/icon-fold-flat*.svg geometry). Colors come from the --fold-* tokens, so it follows
  // light/dark; over a gradient background the parent switches it to the mono-white treatment.
  let { size = 48 }: { size?: number } = $props();
</script>

<svg class="fold" width={size} height={size} viewBox="260.84 272.84 502.33 502.33" role="img" aria-label="Veyra">
  <path class="back" d="M604 340L728 340L584.84 682.1L522.84 533.94Z" />
  <path class="front" d="M296 340L420 340L574 708L450 708Z" />
</svg>

<style>
  .back {
    fill: var(--fold-back);
  }
  .front {
    fill: var(--fold-front);
  }
</style>
