<script lang="ts">
  // The translate button of the sidebar's navigation row (TRN-001, TRN-004): only an empty, hidden wrapper is in the
  // startup bundle. The button and its behavior (translate.state of the active tab, the offer, the popover) are
  // control.svelte.ts, a lazy chunk loaded right after mount; the wrapper stays hidden until a page is in another
  // language or translated. Contract: docs/bridge/translate.md.
  let root: HTMLElement;
  $effect(() => {
    let off: (() => void) | undefined;
    void import('./control.svelte').then((m) => (off = m.attach(root)));
    return () => off?.();
  });
</script>

<span class="trn" bind:this={root} hidden></span>
