<script lang="ts">
  // Group color picker of the group menu (GRP-001, GRP-005; TabMenu.svelte, lazy chunk): the curated palette
  // (--group-<id> tokens, tuned for both themes) and a custom color (hue and intensity sliders, or a hex value).
  // Live preview: hovering or focusing a swatch, or moving a slider, recolors the group's block in the tab list at
  // once; leaving restores it. Choosing sends groups.update {color}. A custom color is stored as "#rrggbb" and its
  // lightness follows the theme (lib/groupColor.ts), so it stays legible in light and dark mode.
  // Keyboard: the swatches are one radio group (arrows move and choose, one tab stop); the sliders take arrows.
  // (No bind:value, actions or untrack here: their runtime helpers would land in the sidebar's eager chunk.)
  import { send } from '../lib/store.svelte';
  import { isCustomColor, paintGroupColors } from '../lib/groupColor';
  import { groupColorCss } from '../lib/groupColorCss';
  import { GROUP_COLORS, type GroupColor, type TabGroup } from '../lib/types';

  let { group }: { group: TabGroup } = $props();

  const custom = $derived(isCustomColor(group.color));
  /** No swatch matches (an id from a newer build): the first one takes the tab stop. */
  const unknown = $derived(!custom && !(GROUP_COLORS as readonly string[]).includes(group.color));
  let open = $state(false);
  // The custom color being edited (|hex|: the group's own, else a calm indigo to start from) and the sliders' hue and
  // intensity (HSL; the theme sets the lightness, lib/groupColor.ts).
  let hue = $state(250);
  let sat = $state(60);
  let hex = $state(hsToHex(250, 60));
  /** The last color sent from here (not state): its echo must not move the sliders (rounding). */
  let sent = '';
  $effect.pre(() => {
    const c = group.color;
    if (!isCustomColor(c)) return;
    open = true;
    if (c === sent) return;
    hex = c;
    [hue, sat] = hexToHs(c);
  });
  // The custom swatch, the slider tracks and thumbs show the color being edited (CSSOM: allowed by the CSP).
  let anyEl: HTMLElement | undefined = $state();
  let customEl: HTMLElement | undefined = $state();
  $effect(() => {
    const c = groupColorCss(hex);
    anyEl?.style.setProperty('--g', c);
    customEl?.style.setProperty('--c', c);
    customEl?.style.setProperty('--h', String(hue));
  });

  const label = (c: string) => c[0]!.toUpperCase() + c.slice(1);

  // --- preview on the group's rows (they carry data-g, TabList.svelte) ---
  const list = () => document.querySelector<HTMLElement>('.tabs');
  function preview(color: string | null): void {
    if (color === null) return paintGroupColors(list() ?? undefined);
    for (const el of list()?.querySelectorAll<HTMLElement>(`[data-g="${group.id}"]`) ?? []) el.style.setProperty('--g', groupColorCss(color));
  }
  $effect(() => () => preview(null));

  function choose(color: string): void {
    sent = color;
    if (color !== group.color) send('groups.update', { id: group.id, color: color as GroupColor });
  }

  // --- radio group ---
  const radios = (el: Element) => [...(el.closest('[role="radiogroup"]')?.querySelectorAll<HTMLElement>('[role="radio"]') ?? [])];
  function onRadioKey(e: KeyboardEvent): void {
    const d = e.key === 'ArrowRight' || e.key === 'ArrowDown' ? 1 : e.key === 'ArrowLeft' || e.key === 'ArrowUp' ? -1 : 0;
    if (!d) return;
    e.preventDefault();
    e.stopPropagation();
    const all = radios(e.currentTarget as Element);
    const next = all[(all.indexOf(e.currentTarget as HTMLElement) + d + all.length) % all.length]!;
    next.focus();
    next.click();
  }
  function pickCustom(): void {
    open = true;
    choose(hex);
  }

  // --- custom color ---
  /** Sliders and the hex field keep their arrow keys (the menu would move the focus). */
  const keepKeys = (e: KeyboardEvent) => /^(Arrow|Home|End|Page)/.test(e.key) && e.stopPropagation();
  /** A hex value typed in (#rgb or #rrggbb, "#" optional); anything else puts the current one back. */
  function onHex(input: HTMLInputElement): void {
    const m = /^#?([0-9a-f]{6}|[0-9a-f]{3})$/i.exec(input.value.trim());
    if (!m) {
      input.value = hex;
      return;
    }
    const v = m[1]!.toLowerCase();
    hex = `#${v.length === 3 ? [...v].map((c) => c + c).join('') : v}`;
    input.value = hex;
    [hue, sat] = hexToHs(hex);
    choose(hex);
  }
  /** A slider moved: |done| on release (sends), else a live preview. */
  function slide(input: HTMLInputElement, which: 'hue' | 'sat', done: boolean): void {
    if (which === 'hue') hue = input.valueAsNumber;
    else sat = input.valueAsNumber;
    hex = hsToHex(hue, sat);
    if (done) choose(hex);
    else preview(hex);
  }

  function hsToHex(h: number, s: number): string {
    const a = (s / 100) * 0.5;
    const f = (n: number) => {
      const k = (n + h / 30) % 12;
      return Math.round((0.5 - a * Math.max(-1, Math.min(k - 3, 9 - k, 1))) * 255);
    };
    return `#${[f(0), f(8), f(4)].map((x) => x.toString(16).padStart(2, '0')).join('')}`;
  }
  function hexToHs(c: string): [number, number] {
    const [r, g, b] = [1, 3, 5].map((i) => parseInt(c.slice(i, i + 2), 16) / 255) as [number, number, number];
    const max = Math.max(r, g, b);
    const d = max - Math.min(r, g, b);
    if (!d) return [0, 0];
    const l = (max + max - d) / 2;
    const s = d / (1 - Math.abs(2 * l - 1));
    const h = max === r ? ((g - b) / d) % 6 : max === g ? (b - r) / d + 2 : (r - g) / d + 4;
    return [Math.round((h * 60 + 360) % 360), Math.round(Math.min(1, s) * 100)];
  }
</script>

<div class="colors" role="radiogroup" aria-label="Group color">
  {#each GROUP_COLORS as color (color)}
    <button
      type="button"
      role="radio"
      class="swatch"
      data-gc={color}
      aria-checked={group.color === color}
      aria-label={label(color)}
      title={label(color)}
      tabindex={group.color === color || (unknown && color === GROUP_COLORS[0]) ? 0 : -1}
      onclick={() => choose(color)}
      onkeydown={onRadioKey}
      onpointerenter={() => preview(color)}
      onpointerleave={() => preview(null)}
      onfocus={() => preview(color)}
      onblur={() => preview(null)}
    ></button>
  {/each}
  <button
    type="button"
    role="radio"
    class="swatch any"
    class:set={custom}
    aria-checked={custom}
    aria-label="Custom color"
    title="Custom color"
    tabindex={custom ? 0 : -1}
    bind:this={anyEl}
    onclick={pickCustom}
    onkeydown={onRadioKey}
  ></button>
</div>
{#if open}
  <div class="custom" bind:this={customEl}>
    <label>
      <span>Hue</span>
      <input
        class="hue"
        type="range"
        min="0"
        max="359"
        value={hue}
        oninput={(e) => slide(e.currentTarget, 'hue', false)}
        onchange={(e) => slide(e.currentTarget, 'hue', true)}
        onkeydown={keepKeys}
      />
    </label>
    <label>
      <span>Intensity</span>
      <input
        class="sat"
        type="range"
        min="15"
        max="100"
        value={sat}
        oninput={(e) => slide(e.currentTarget, 'sat', false)}
        onchange={(e) => slide(e.currentTarget, 'sat', true)}
        onkeydown={keepKeys}
      />
    </label>
    <label>
      <span>Hex</span>
      <input
        class="hex"
        type="text"
        maxlength="7"
        spellcheck="false"
        value={hex}
        onchange={(e) => onHex(e.currentTarget)}
        onkeydown={(e) => {
          keepKeys(e);
          if (e.key === 'Enter') {
            e.preventDefault();
            onHex(e.currentTarget);
          }
        }}
      />
    </label>
  </div>
{/if}

<style>
  .colors {
    display: grid;
    grid-template-columns: repeat(5, 1fr);
    gap: 6px 2px;
    margin-top: 10px;
  }
  /* 24 px targets (A11Y-005): an 18 px dot; the selected one gets a ring of its own color around it with a hairline
     of air between, drawn inside the target so it never touches a neighbour (and shows whatever lies behind, glass
     included). */
  .swatch {
    justify-self: center;
    width: 24px;
    height: 24px;
    padding: 3px;
    border-radius: 50%;
    background: var(--g);
    background-clip: content-box;
    transition:
      scale var(--motion-standard) var(--ease-spring),
      box-shadow var(--motion-micro) var(--ease-standard);
  }
  .swatch:hover {
    scale: 1.12;
  }
  .swatch:active {
    scale: 0.92;
    transition-duration: var(--motion-instant), var(--motion-micro);
  }
  .swatch[aria-checked='true'] {
    box-shadow: inset 0 0 0 1.5px var(--g);
  }
  .swatch:focus-visible {
    outline-offset: 1px;
  }
  /* "Custom": a hue wheel until a custom color is set, then that color. */
  .any:not(.set) {
    background-image: conic-gradient(in hsl longer hue, hsl(0 70% 60%), hsl(0 70% 60%));
  }

  .custom {
    display: grid;
    gap: 6px;
    margin-top: var(--space-2);
    padding: var(--space-2);
    border-radius: var(--radius-md);
    background: var(--surface-hover);
  }
  label {
    display: grid;
    grid-template-columns: 58px 1fr;
    align-items: center;
    gap: var(--space-2);
    color: var(--text-secondary);
    font-size: var(--text-sm);
  }
  input[type='range'] {
    width: 100%;
    height: 12px;
    margin: 0;
    border-radius: var(--radius-full);
    appearance: none;
    cursor: pointer;
  }
  .hue {
    background: linear-gradient(90deg in hsl longer hue, hsl(0 75% 55%), hsl(0 75% 55%));
  }
  .sat {
    background: linear-gradient(90deg, hsl(var(--h) 15% 55%), hsl(var(--h) 100% 50%));
  }
  input[type='range']::-webkit-slider-thumb {
    width: 16px;
    height: 16px;
    border: 2px solid var(--surface);
    border-radius: 50%;
    background: var(--c);
    box-shadow: 0 0 0 1px var(--border-strong), 0 1px 3px rgb(0 0 0 / 0.3);
    appearance: none;
  }
  input[type='range']:focus-visible {
    outline: var(--focus-w) solid var(--focus-ring);
    outline-offset: 2px;
  }
  .hex {
    width: 100%;
    height: 26px;
    padding: 0 var(--space-2);
    border: 0;
    border-radius: var(--radius-sm);
    outline: none;
    background: var(--surface);
    box-shadow: inset 0 0 0 var(--border-w) var(--border-strong);
    color: var(--text-primary);
    font-family: var(--font-mono);
    font-size: var(--text-sm);
    user-select: text;
  }
  .hex:focus-visible {
    box-shadow:
      inset 0 0 0 1.5px var(--focus-ring),
      0 0 0 3px color-mix(in oklab, var(--focus-ring) 24%, transparent);
  }
  @media (forced-colors: active) {
    .swatch {
      border: 1px solid CanvasText;
      forced-color-adjust: none;
    }
  }
</style>
