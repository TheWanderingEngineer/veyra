<script lang="ts">
  // Tone picker (lib/tones.ts): "theme" (none), the presets and a custom color. A radio group, arrow keys move.
  import { TONES, isCustomTone } from '../../lib/tones';

  let { value, onpick, label = 'Color', none = 'Theme' }: { value: string; onpick: (t: string) => void; label?: string; none?: string } = $props();
  const all = ['', ...TONES];

  function key(e: KeyboardEvent) {
    const d = e.key === 'ArrowRight' || e.key === 'ArrowDown' ? 1 : e.key === 'ArrowLeft' || e.key === 'ArrowUp' ? -1 : 0;
    if (!d) return;
    e.preventDefault();
    const i = Math.max(0, all.indexOf(value));
    const next = all[(i + d + all.length) % all.length]!;
    onpick(next);
    queueMicrotask(() => (e.currentTarget as HTMLElement)?.querySelector<HTMLElement>('[aria-checked="true"]')?.focus());
  }
</script>

<div class="sw" role="radiogroup" aria-label={label} tabindex="-1" onkeydown={key}>
  {#each all as t (t)}
    <button
      type="button"
      role="radio"
      class="swatch {t ? `tone tone-${t}` : 'plain'}"
      aria-checked={value === t}
      aria-label={t || none}
      title={t || none}
      tabindex={value === t || (!all.includes(value) && t === '') ? 0 : -1}
      onclick={() => onpick(t)}
    ></button>
  {/each}
  <label class="swatch custom" class:on={isCustomTone(value)} title="Custom color" style:--tone-fill={isCustomTone(value) ? value : null}>
    <input type="color" aria-label="Custom color" value={isCustomTone(value) ? value : '#9b8cff'} onchange={(e) => onpick(e.currentTarget.value.toLowerCase())} />
  </label>
</div>

<style>
  .sw {
    display: flex;
    flex-wrap: wrap;
    align-items: center;
    gap: 8px;
    outline: none;
  }
  .plain {
    background: linear-gradient(135deg, var(--surface) 50%, var(--bg) 50%);
  }
  .custom {
    position: relative;
    display: inline-block;
    overflow: hidden;
    background: conic-gradient(#ff6b6b, #ffd93d, #6bcb77, #4d96ff, #9b5de5, #ff6b6b);
  }
  .custom.on {
    background: var(--tone-fill);
    box-shadow:
      0 0 0 2px var(--bg),
      0 0 0 4px var(--accent);
  }
  .custom input {
    position: absolute;
    inset: 0;
    width: 100%;
    height: 100%;
    opacity: 0;
    cursor: pointer;
  }
  .custom:focus-within {
    outline: var(--focus-w) solid var(--focus-ring);
    outline-offset: 2px;
  }
</style>
