<script lang="ts">
  // The shared radio button: a native radio (arrow keys move within its name group) drawn by toggle.css.
  // |onchange| gets the native change event.
  import type { ChangeEventHandler } from 'svelte/elements';
  import './toggle.css';

  interface Props {
    name: string;
    checked: boolean;
    onchange: ChangeEventHandler<HTMLInputElement>;
    value?: string;
    id?: string;
    disabled?: boolean;
    /** Accessible name, when no <label> names it. */
    label?: string;
    class?: string;
  }
  let { name, checked, onchange, value, id, disabled = false, label, class: cls = '' }: Props = $props();
</script>

<input {id} class="vc-radio {cls}" type="radio" {name} {value} {checked} {disabled} aria-label={label} {onchange} />
