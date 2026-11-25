<script lang="ts">
  // The shared checkbox: a native checkbox drawn by toggle.css. |onchange| gets the native change event.
  import type { ChangeEventHandler } from 'svelte/elements';
  import './toggle.css';

  interface Props {
    checked: boolean;
    onchange: ChangeEventHandler<HTMLInputElement>;
    id?: string;
    disabled?: boolean;
    /** Accessible name, when no <label> names it. */
    label?: string;
    class?: string;
  }
  let { checked, onchange, id, disabled = false, label, class: cls = '' }: Props = $props();
</script>

<input {id} class="vc-check {cls}" type="checkbox" {checked} {disabled} aria-label={label} {onchange} />
