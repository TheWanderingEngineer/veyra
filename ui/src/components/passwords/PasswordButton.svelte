<script lang="ts">
  // The key button of the sidebar's navigation row (PWD-002): only its markup is in the startup bundle. Its behavior
  // (passwords.forTab for the active tab, the account count badge, the account chooser opening by itself when a
  // sign-in field gets focus) is control.svelte.ts, a lazy chunk loaded right after mount; the wrapper stays hidden
  // until it knows the tab has an http(s) page. Contract: docs/bridge/passwords.md.
  let root: HTMLElement;
  $effect(() => {
    let off: (() => void) | undefined;
    void import('./control.svelte').then((m) => (off = m.attach(root)));
    return () => off?.();
  });
</script>

<span class="pw-key" bind:this={root} hidden>
  <button class="icon-button" type="button" aria-haspopup="dialog" aria-expanded="false" aria-label="Saved passwords">
    <svg width="20" height="20" viewBox="0 0 20 20" aria-hidden="true" focusable="false"><path d="M6.5 10a3.5 3.5 0 1 0 0 7a3.5 3.5 0 0 0 0-7zM9 11.5L16.5 4M14 6.5l2 2M11.8 8.7l1.6 1.6" /></svg>
    <span class="pw-n"></span>
  </button>
</span>
