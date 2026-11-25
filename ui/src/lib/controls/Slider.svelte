<script lang="ts">
  // The shared slider: a native range input (keyboard and screen readers as is) with its track filled up to the
  // value, drawn by slider.css. |oninput| fires while dragging, |onchange| when it ends; both get the native
  // event (e.currentTarget.valueAsNumber). |onkeydown| may take over keys (preventDefault) for steps of its own.
  import type { FormEventHandler, KeyboardEventHandler } from 'svelte/elements';
  import './slider.css';

  interface Props {
    value: number;
    min?: number;
    max?: number;
    step?: number;
    oninput?: FormEventHandler<HTMLInputElement>;
    onchange?: FormEventHandler<HTMLInputElement>;
    onkeydown?: KeyboardEventHandler<HTMLInputElement>;
    id?: string;
    disabled?: boolean;
    /** Accessible name, when no <label> names it. */
    label?: string;
    describedby?: string;
    /** Spoken value, e.g. "60 %". */
    valuetext?: string;
    class?: string;
  }
  let { value, min = 0, max = 100, step = 1, oninput, onchange, onkeydown, id, disabled = false, label, describedby, valuetext, class: cls = '' }: Props = $props();
  // The fill follows a drag at once (the value may only change when it ends).
  let live = $derived(value);
</script>

<input
  {id}
  class="vc-range {cls}"
  type="range"
  {min}
  {max}
  {step}
  {value}
  {disabled}
  style:--v={max > min ? (live - min) / (max - min) : 0}
  aria-label={label}
  aria-describedby={describedby}
  aria-valuetext={valuetext}
  oninput={(e) => {
    live = e.currentTarget.valueAsNumber;
    oninput?.(e);
  }}
  {onchange}
  {onkeydown}
/>
