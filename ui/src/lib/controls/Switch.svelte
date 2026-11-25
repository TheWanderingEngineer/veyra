<script lang="ts">
  // The shared On/Off switch: a native checkbox with role="switch" (keyboard, forms and screen readers as is),
  // drawn by toggle.css. |onchange| gets the native change event (e.currentTarget.checked).
  import type { ChangeEventHandler } from 'svelte/elements';
  import './toggle.css';

  interface Props {
    checked: boolean;
    onchange: ChangeEventHandler<HTMLInputElement>;
    id?: string;
    disabled?: boolean;
    /** Accessible name, when no <label> names it. */
    label?: string;
    labelledby?: string;
    describedby?: string;
    keyshortcuts?: string;
    /** Smaller, for the sidebar's popovers. */
    small?: boolean;
    class?: string;
  }
  let { checked, onchange, id, disabled = false, label, labelledby, describedby, keyshortcuts, small = false, class: cls = '' }: Props = $props();
</script>

<input
  {id}
  class="vc-switch {cls}"
  class:sm={small}
  type="checkbox"
  role="switch"
  {checked}
  {disabled}
  aria-label={label}
  aria-labelledby={labelledby}
  aria-describedby={describedby}
  aria-keyshortcuts={keyshortcuts}
  {onchange}
/>
