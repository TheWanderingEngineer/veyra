<script lang="ts">
  // Usage meters (WRK-005, MEM-008): Veyra's own CPU, memory and network with the last minute's lines. Samples once
  // a second only while the dashboard is visible (the shared Meters component); nothing leaves the computer. In a card
  // the four columns are narrow: each value is one line (an ellipsis if it must), "of 32 GB" goes under it.
  import Head from './Head.svelte';
  import Meters from '../../../components/meters/Meters.svelte';
  import { workspace } from '../../../lib/workspace';
  import type { WidgetProps } from '../widgets';

  let { widget }: WidgetProps = $props();
</script>

<Head title={widget.title || 'Veyra usage'} />
<div class="wrap"><Meters compact sample={() => workspace.call('meters.sample')} /></div>

<style>
  .wrap {
    flex: 1;
    min-height: 0;
    padding: 8px 16px 12px;
    overflow: hidden;
  }
  .wrap :global(.meters) {
    column-gap: var(--space-4);
  }
  .wrap :global(.value) {
    overflow: hidden;
    text-overflow: ellipsis;
  }
  .wrap :global(.value .sub) {
    display: block;
    margin: 0;
    overflow: hidden;
    font-size: var(--text-xs);
    text-overflow: ellipsis;
  }
  .wrap :global(.label) {
    font-size: var(--text-xs);
  }
  /* The lines sit on one baseline whether a value has a second line or not. */
  .wrap :global(.cell svg) {
    margin-top: auto;
    padding-top: 4px;
  }
  .wrap :global(polyline) {
    color: var(--accent);
    opacity: 0.7;
  }
</style>
