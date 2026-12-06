<script lang="ts">
  // The translate button of the sidebar's navigation row (TRN-001, TRN-004): only its markup is in the startup
  // bundle. Its behavior (translate.state of the active tab, the offer, the popover) is control.svelte.ts, a lazy
  // chunk loaded right after mount; the wrapper stays hidden until a page is in another language or translated.
  // Contract: docs/bridge/translate.md.
  let root: HTMLElement;
  $effect(() => {
    let off: (() => void) | undefined;
    void import('./control.svelte').then((m) => (off = m.attach(root)));
    return () => off?.();
  });
</script>

<span class="trn" bind:this={root} hidden>
  <button class="icon-button" type="button" aria-haspopup="dialog" aria-expanded="false" aria-label="Translate page">
    <svg width="20" height="20" viewBox="0 0 24 24" aria-hidden="true" focusable="false"><path d="M4 5.5h8M8 3.5v2M5.5 5.5c.8 3 3 5.5 6 6.5M10.5 5.5c-.8 3-3 5.5-6 6.5M13 20.5l4-9l4 9M14.4 17.5h5.2" /></svg>
  </button>
</span>
