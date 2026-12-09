<script lang="ts">
  // Usage meters (WRK-005, MEM-008): Veyra's own CPU, memory and network with the last minute's lines. Samples once
  // a second only while the dashboard is visible (the shared Meters component); nothing leaves the computer.
  import Head from './Head.svelte';
  import Meters from '../../../components/meters/Meters.svelte';
  import { workspace } from '../../../lib/workspace';
  import type { WidgetProps } from '../widgets';

  let { widget }: WidgetProps = $props();
</script>

<Head title={widget.title || 'Veyra usage'} />
<div class="meters"><Meters compact sample={() => workspace.call('meters.sample')} /></div>

<style>
  .meters {
    flex: 1;
    min-height: 0;
    padding: 6px 16px 14px;
    overflow: auto;
  }
</style>
