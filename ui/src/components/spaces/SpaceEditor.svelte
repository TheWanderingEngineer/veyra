<script lang="ts">
  // Editing a space (WS-002), a lazy popover over the switcher (host.ts): its name, its emoji, its colour, its place
  // in the list, and deleting it. Every change applies at once (spaces.update / spaces.reorder); deleting asks where
  // the space's tabs go: to another space, or closed (they stay in Recently closed).
  import { onMount, tick } from 'svelte';
  import { dismissible } from '../../lib/dismiss';
  import { call } from '../../lib/store.svelte';
  import { toast } from '../../lib/toast';
  import { colorCss, iconOf, MAX_NAME, SPACE_COLORS } from './model';
  import { spaces } from './state.svelte';

  let { id, anchor, onclose }: { id: string; anchor: HTMLElement; onclose: (returnFocus: boolean) => void } = $props();

  const space = $derived(spaces.spaces.find((s) => s.id === id));
  const index = $derived(spaces.spaces.findIndex((s) => s.id === id));
  const others = $derived(spaces.spaces.filter((s) => s.id !== id));
  let asking = $state(false);
  let moveTo = $state('');
  let closeTabs = $state(false);
  let box: HTMLElement | undefined = $state();
  let nameEl: HTMLInputElement | undefined = $state();

  // Gone (deleted on another device or in another window): nothing to edit.
  $effect(() => {
    if (!space) onclose(false);
  });

  const failed = (what: string, e: unknown) => toast(`Could not ${what} (${e instanceof Error ? e.message : String(e)})`, { kind: 'error' });
  const update = (args: Record<string, unknown>) => call('spaces.update', { id, ...args }).catch((e) => failed('change the space', e));

  function rename(e: Event): void {
    const v = (e.currentTarget as HTMLInputElement).value.trim();
    if (v && v !== space?.name) void update({ name: v });
  }
  function setIcon(e: Event): void {
    const el = e.currentTarget as HTMLInputElement;
    const v = iconOf(el.value);
    el.value = v;
    if (v !== space?.icon) void update({ icon: v });
  }
  const reorder = (to: number) => call('spaces.reorder', { id, index: to }).catch((e) => failed('move the space', e));

  async function remove(): Promise<void> {
    try {
      await call('spaces.delete', closeTabs ? { id, close: true } : { id, moveTo: moveTo || others[0]?.id });
      onclose(false);
    } catch (e) {
      failed('delete the space', e);
    }
  }

  async function ask(): Promise<void> {
    moveTo = others[Math.max(0, index - 1)]?.id ?? others[0]?.id ?? '';
    closeTabs = false;
    asking = true;
    await tick();
    box?.querySelector<HTMLElement>('[data-first]')?.focus();
  }

  // Above the switcher button, kept inside the sidebar.
  let pos = $state({ left: 8, bottom: 8 });
  onMount(() => {
    const r = anchor.getBoundingClientRect();
    const w = 248;
    pos = { left: Math.max(6, Math.min(r.left + r.width / 2 - w / 2, window.innerWidth - w - 6)), bottom: window.innerHeight - r.top + 6 };
    void tick().then(() => nameEl?.select());
    const outside = (e: PointerEvent) => {
      if (!box?.contains(e.target as Node)) onclose(false);
    };
    document.addEventListener('pointerdown', outside, true);
    const off = dismissible(() => onclose(false));
    return () => {
      document.removeEventListener('pointerdown', outside, true);
      off();
    };
  });

  function keydown(e: KeyboardEvent): void {
    if (e.key === 'Escape') {
      e.preventDefault();
      e.stopPropagation();
      if (asking) asking = false;
      else onclose(true);
    }
  }
</script>

{#if space}
  <!-- svelte-ignore a11y_no_noninteractive_element_interactions -->
  <div class="pop" role="dialog" tabindex="-1" aria-label="Edit space {space.name}" bind:this={box} style:left="{pos.left}px" style:bottom="{pos.bottom}px" style:--sc={colorCss(space.color)} onkeydown={keydown}>
    {#if !asking}
      <div class="line">
        <input
          class="icon-field"
          type="text"
          aria-label="Emoji"
          title="An emoji or a letter (empty: the first letter of the name)"
          placeholder={iconOf(space.name).toLocaleUpperCase()}
          value={space.icon}
          maxlength="16"
          onchange={setIcon}
        />
        <input
          class="name"
          type="text"
          dir="auto"
          aria-label="Space name"
          maxlength={MAX_NAME}
          value={space.name}
          bind:this={nameEl}
          onchange={rename}
          onkeydown={(e) => e.key === 'Enter' && (rename(e), onclose(true))}
        />
      </div>
      <div class="swatches" role="radiogroup" aria-label="Colour">
        {#each SPACE_COLORS as c (c)}
          <button
            type="button"
            class="swatch"
            role="radio"
            aria-checked={space.color === c}
            aria-label={c}
            title={c[0]!.toUpperCase() + c.slice(1)}
            style:--c={colorCss(c)}
            onclick={() => void update({ color: c })}
          ></button>
        {/each}
      </div>
      <div class="actions">
        <button type="button" class="act" disabled={index <= 0} onclick={() => reorder(index - 1)} aria-label="Move earlier" title="Move earlier">
          <svg width="14" height="14" viewBox="0 0 24 24" aria-hidden="true"><path d="M15 6l-6 6 6 6" /></svg>
        </button>
        <button type="button" class="act" disabled={index >= spaces.spaces.length - 1} onclick={() => reorder(index + 1)} aria-label="Move later" title="Move later">
          <svg width="14" height="14" viewBox="0 0 24 24" aria-hidden="true"><path d="M9 6l6 6-6 6" /></svg>
        </button>
        <span class="grow"></span>
        <button type="button" class="act danger" disabled={!others.length} onclick={ask}>Delete space…</button>
      </div>
    {:else}
      <p class="q">Delete “<bdi>{space.name}</bdi>”?</p>
      {#if space.tabs > 0}
        <fieldset>
          <legend>Its {space.tabs === 1 ? 'tab' : `${space.tabs} tabs`}</legend>
          <label class="opt">
            <input type="radio" name="where" data-first checked={!closeTabs} onchange={() => (closeTabs = false)} />
            Move to
            <!-- (No value={…} on the select: its runtime helper would land in the sidebar's eager chunk.) -->
            <select aria-label="Space to move the tabs to" onchange={(e) => ((moveTo = e.currentTarget.value), (closeTabs = false))}>
              {#each others as o (o.id)}<option value={o.id} selected={o.id === moveTo}>{o.name}</option>{/each}
            </select>
          </label>
          <label class="opt">
            <input type="radio" name="where" checked={closeTabs} onchange={() => (closeTabs = true)} />
            Close {space.tabs === 1 ? 'it' : 'them'} (kept in Recently closed)
          </label>
        </fieldset>
      {/if}
      <div class="actions">
        <span class="grow"></span>
        <button type="button" class="act" data-first={space.tabs === 0 ? '' : undefined} onclick={() => (asking = false)}>Cancel</button>
        <button type="button" class="act solid" onclick={remove}>Delete</button>
      </div>
    {/if}
  </div>
{/if}

<style>
  .pop {
    position: fixed;
    z-index: 20;
    width: 248px;
    display: flex;
    flex-direction: column;
    gap: var(--space-2);
    padding: var(--space-2);
    border-radius: var(--radius-lg);
    background: var(--surface-raised);
    box-shadow: var(--rim), var(--shadow-popover);
    animation: pop var(--motion-standard) var(--ease-spring) both;
    transform-origin: 50% 100%;
  }
  @keyframes pop {
    from {
      opacity: 0;
      transform: translateY(4px) scale(0.97);
    }
  }
  @media (prefers-reduced-motion: reduce) {
    .pop {
      animation: none;
    }
  }
  .line {
    display: flex;
    gap: var(--space-1);
  }
  input[type='text'],
  select {
    height: 30px;
    min-width: 0;
    padding: 0 8px;
    border: 0;
    border-radius: var(--radius-md);
    background: var(--surface-hover);
    box-shadow: inset 0 0 0 var(--border-w, 1px) var(--border);
    color: var(--text-primary);
    font: inherit;
    font-size: var(--text-sm);
  }
  input[type='text']:focus-visible,
  select:focus-visible {
    outline: 2px solid var(--focus-ring);
    outline-offset: -1px;
  }
  .icon-field {
    width: 38px;
    flex: none;
    text-align: center;
    color: var(--sc);
    font-weight: 600;
  }
  .name {
    flex: 1;
  }
  .swatches {
    display: flex;
    justify-content: space-between;
  }
  .swatch {
    width: 20px;
    height: 20px;
    padding: 0;
    border: 0;
    border-radius: 50%;
    background: var(--c);
    cursor: pointer;
    transition: transform var(--motion-standard) var(--ease-spring);
  }
  .swatch:hover {
    transform: scale(1.12);
  }
  .swatch[aria-checked='true'] {
    box-shadow:
      0 0 0 2px var(--surface-raised),
      0 0 0 4px var(--c);
  }
  .swatch:focus-visible {
    outline: 2px solid var(--focus-ring);
    outline-offset: 3px;
  }
  .actions {
    display: flex;
    align-items: center;
    gap: var(--space-1);
  }
  .grow {
    flex: 1;
  }
  .act {
    display: inline-flex;
    align-items: center;
    justify-content: center;
    min-width: 28px;
    height: 28px;
    padding: 0 8px;
    border: 0;
    border-radius: var(--radius-md);
    background: transparent;
    color: var(--text-secondary);
    font: inherit;
    font-size: var(--text-sm);
    cursor: pointer;
  }
  .act:hover:not(:disabled) {
    background: var(--surface-hover);
    color: var(--text-primary);
  }
  .act:disabled {
    color: var(--text-disabled);
    cursor: default;
  }
  .act:focus-visible {
    outline: 2px solid var(--focus-ring);
    outline-offset: 1px;
  }
  .danger {
    color: var(--danger);
  }
  .solid {
    background: var(--danger);
    color: var(--group-on);
  }
  .solid:hover {
    background: color-mix(in oklab, var(--danger) 88%, black) !important;
    color: var(--group-on) !important;
  }
  svg {
    fill: none;
    stroke: currentColor;
    stroke-width: 1.8;
    stroke-linecap: round;
    stroke-linejoin: round;
  }
  .q {
    margin: 0;
    font-weight: 600;
    overflow-wrap: anywhere;
  }
  fieldset {
    display: flex;
    flex-direction: column;
    gap: var(--space-1);
    margin: 0;
    padding: 0;
    border: 0;
  }
  legend {
    padding: 0;
    margin-bottom: var(--space-1);
    color: var(--text-secondary);
    font-size: var(--text-sm);
  }
  .opt {
    display: flex;
    align-items: center;
    gap: var(--space-1);
    font-size: var(--text-sm);
  }
  .opt select {
    flex: 1;
  }
</style>
