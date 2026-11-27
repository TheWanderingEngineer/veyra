<script lang="ts">
  // The modal frame of every vault dialog: a native <dialog> shown with showModal() (top layer, focus kept inside,
  // Esc closes), a title, the content and the action row. Focus returns to where it was when it closes.
  import { onMount, type Snippet } from 'svelte';

  interface Props {
    title: string;
    onclose: () => void;
    children: Snippet;
    actions?: Snippet;
    wide?: boolean;
    /** Submitting the form (Enter in a field, the primary button). */
    onsubmit?: () => void;
  }
  let { title, onclose, children, actions, wide = false, onsubmit }: Props = $props();
  let el: HTMLDialogElement;
  const uid = $props.id();

  onMount(() => {
    const back = document.activeElement as HTMLElement | null;
    el.showModal();
    return () => back?.isConnected && back.focus({ preventScroll: true });
  });

  function submit(e: SubmitEvent): void {
    e.preventDefault();
    onsubmit?.();
  }
</script>

<dialog bind:this={el} class:wide aria-labelledby="{uid}-t" oncancel={(e) => (e.preventDefault(), onclose())} onclose={onclose}>
  <form class="dlg" onsubmit={submit}>
    <h2 id="{uid}-t">{title}</h2>
    {@render children()}
    {#if actions}<div class="dlg-actions">{@render actions()}</div>{/if}
  </form>
</dialog>

<style>
  dialog.wide {
    width: min(560px, calc(100vw - 32px));
  }
</style>
