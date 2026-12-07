<script lang="ts">
  // A staged update in the sidebar (UPD-001, UPD-006; docs/bridge/update.md): a lazy chunk mounted by
  // UpdatePrompt.svelte while an update waits for a restart. It shows
  //  - the "Update" pill in the footer (UpdatePill.svelte), before the Stash / ambient / settings buttons. The footer
  //    itself carries no update code (sidebar JS budget): the pill is mounted into it from here;
  //  - for a security update, also the one-line prompt under the navigation row (CriticalUpdate.svelte).
  import { mount, onMount, unmount } from 'svelte';
  import { update } from '../../lib/update.svelte';
  import CriticalUpdate from './CriticalUpdate.svelte';
  import UpdatePill from './UpdatePill.svelte';

  onMount(() => {
    const footer = document.querySelector<HTMLElement>('.footer');
    if (!footer) return;
    const pill = mount(UpdatePill, { target: footer, anchor: footer.querySelector(':scope > .actions') ?? undefined });
    return () => void unmount(pill);
  });
</script>

{#if update.critical}<CriticalUpdate />{/if}
