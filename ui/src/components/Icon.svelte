<script lang="ts">
  import { ICONS, type IconName } from '../lib/icons';

  let { name, size = 16 }: { name: IconName; size?: number } = $props();
</script>

<svg class="icon" width={size} height={size} viewBox="0 0 24 24" aria-hidden="true" focusable="false">
  {#each ICONS[name] as d (d)}<path {d} />{/each}
</svg>
