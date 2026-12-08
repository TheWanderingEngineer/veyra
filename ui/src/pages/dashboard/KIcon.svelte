<script lang="ts">
  // A widget kind's icon (kinds.ts); used by the lazy parts only (picker, settings, starters, empty states).
  import WIcon from './WIcon.svelte';
  import { KIND_ICONS } from './kinds';
  import type { WidgetType } from './model';
  let { name, size = 18 }: { name: WidgetType; size?: number } = $props();
</script>

<WIcon paths={KIND_ICONS[name]} {size} />
