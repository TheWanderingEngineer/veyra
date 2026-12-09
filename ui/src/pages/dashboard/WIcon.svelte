<script lang="ts">
  // A line icon: one of the page's controls (|name|, icons.ts) or given |paths| (a widget kind's, KIcon.svelte).
  import { ICONS, type IconName } from './icons';
  let { name, paths, size = 18 }: { name?: IconName; paths?: readonly string[]; size?: number } = $props();
  const d = $derived(paths ?? (name ? ICONS[name] : []));
</script>

<svg
  class="wicon"
  width={size}
  height={size}
  viewBox="0 0 24 24"
  fill="none"
  stroke="currentColor"
  stroke-width="1.75"
  stroke-linecap="round"
  stroke-linejoin="round"
  aria-hidden="true"
>
  {#each d as p (p)}<path d={p} />{/each}
</svg>

<style>
  .wicon {
    flex: none;
  }
</style>
