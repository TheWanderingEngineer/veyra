<script lang="ts" generics="V extends string | number">
  // The shared segmented choice: a radio group (native radios, visually hidden: arrow keys move the choice) shown
  // as one row of segments, drawn by segmented.css.
  import './segmented.css';

  interface Props {
    /** The radios' name (unique in the page). */
    name: string;
    options: readonly (readonly [V, string])[];
    value: V;
    onchange: (value: V) => void;
    disabled?: boolean;
    label?: string;
    labelledby?: string;
    class?: string;
  }
  let { name, options, value, onchange, disabled = false, label, labelledby, class: cls = '' }: Props = $props();
</script>

<div class="vc-seg {cls}" role="radiogroup" aria-label={label} aria-labelledby={labelledby}>
  {#each options as [v, text] (v)}
    <label>
      <input type="radio" {name} value={v} checked={value === v} {disabled} onchange={() => onchange(v)} />
      <span>{text}</span>
    </label>
  {/each}
</div>
