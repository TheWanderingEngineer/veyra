<script lang="ts" module>
  // Page-local stroke icons (24-unit grid, straight edges, same drawing rules as src/lib/icons.ts).
  const PATHS = {
    plus: ['M12 5v14', 'M5 12h14'],
    close: ['M7.5 7.5l9 9', 'M16.5 7.5l-9 9'],
    search: ['M11 5a6 6 0 1 0 0 12a6 6 0 1 0 0-12z', 'M15.5 15.5L20 20'],
    sliders: ['M4 7h9', 'M17 7h3', 'M4 17h3', 'M11 17h9', 'M15 4.5v5', 'M9 14.5v5'],
    more: ['M6 12h.01', 'M12 12h.01', 'M18 12h.01'],
    restore: ['M4 12a8 8 0 1 0 2.34-5.66L4 8.5', 'M4 3.5v5h5'],
    edit: ['M5 19l1-4L15.5 5.5a2.1 2.1 0 0 1 3 3L9 18z', 'M13.5 7.5l3 3'],
    left: ['M15 18l-6-6 6-6'],
    right: ['M9 6l6 6-6 6'],
    remove: ['M5 7h14', 'M10 7V5h4v2', 'M7 7l1 12h8l1-12'],
    pin: ['M12 16v5', 'M8 4h8', 'M9 4v5l-3 4h12l-3-4V4'],
    window: ['M4 6h16v12H4z', 'M4 9.5h16'],
    check: ['M5 12.5l4.5 4.5L19 7.5'],
    image: ['M4 5h16v14H4z', 'M4 16l5-5 4 4 2.5-2.5L20 17', 'M15 9h.01'],
  } as const;
  export type GlyphName = keyof typeof PATHS;
</script>

<script lang="ts">
  let { name, size = 16 }: { name: GlyphName; size?: number } = $props();
</script>

<svg class="glyph" width={size} height={size} viewBox="0 0 24 24" aria-hidden="true" focusable="false">
  {#each PATHS[name] as d (d)}<path {d} />{/each}
</svg>

<style>
  .glyph {
    flex: none;
    fill: none;
    stroke: currentColor;
    stroke-width: 1.75;
    stroke-linecap: round;
    stroke-linejoin: round;
  }
</style>
