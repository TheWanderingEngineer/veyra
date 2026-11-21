<script lang="ts" module>
  // Stroke icons for the bookmark UI (24-unit grid, same style as lib/icons.ts). Kept here so the bookmarks
  // feature does not edit the shared icon set.
  export const BM_ICONS = {
    star: ['M12 3.8l2.5 5.1 5.6.8-4.05 3.95.96 5.6L12 16.6l-5.01 2.65.96-5.6L3.9 9.7l5.6-.8z'],
    folder: ['M3.5 7a1.5 1.5 0 0 1 1.5-1.5h4l2 2h8a1.5 1.5 0 0 1 1.5 1.5v8.5A1.5 1.5 0 0 1 19 19H5a1.5 1.5 0 0 1-1.5-1.5z'],
    chevron: ['M9.5 6.5L15 12l-5.5 5.5'],
    trash: ['M4.5 7h15', 'M9.5 7V4.5h5V7', 'M6.5 7l1 12.5h9l1-12.5'],
    restore: ['M4.5 12a7.5 7.5 0 1 0 2.2-5.3L4.5 9', 'M4.5 4v5h5'],
    plus: ['M12 5v14', 'M5 12h14'],
    sort: ['M7 5v14', 'M4 16l3 3 3-3', 'M13 7h7', 'M13 12h5', 'M13 17h3'],
    search: ['M11 5a6 6 0 1 0 0 12a6 6 0 1 0 0-12z', 'M15.5 15.5L20 20'],
    close: ['M7.5 7.5l9 9', 'M16.5 7.5l-9 9'],
  } as const satisfies Record<string, readonly string[]>;
  export type BmIconName = keyof typeof BM_ICONS;
</script>

<script lang="ts">
  let { name, size = 16, filled = false }: { name: BmIconName; size?: number; filled?: boolean } = $props();
</script>

<svg class="bm-icon" class:filled width={size} height={size} viewBox="0 0 24 24" aria-hidden="true" focusable="false">
  {#each BM_ICONS[name] as d (d)}<path {d} />{/each}
</svg>

<style>
  .bm-icon {
    display: block;
    flex: none;
    fill: none;
    stroke: currentColor;
    stroke-width: 1.75;
    stroke-linecap: round;
    stroke-linejoin: round;
  }
  .filled {
    fill: currentColor;
  }
</style>
