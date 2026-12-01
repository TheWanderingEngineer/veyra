<script lang="ts" module>
  import type { VaultIconName } from '../../components/stash/icons';
  export interface Row {
    id: string;
    label: string;
    key?: string;
    danger?: boolean;
    disabled?: boolean;
    /** A choice (sort key): a check mark when true. */
    checked?: boolean;
    icon?: VaultIconName;
  }
</script>

<script lang="ts">
  // Menus of veyra://vault/ (a lazy chunk): the item context menu (right-click, the context-menu key, Shift+F10),
  // the empty-space menu, and the Sort and New buttons' menus. WAI-ARIA menu: Up/Down/Home/End move, Enter/Space
  // pick, Esc closes and returns focus, type-ahead by first letter; a press outside, a scroll or the window losing
  // focus closes it. Placed at the pointer, kept inside the window.
  import { onMount, tick } from 'svelte';
  import VIcon from '../../components/stash/VIcon.svelte';

  interface Props {
    rows: (Row | 'sep')[];
    x: number;
    y: number;
    label: string;
    onpick: (id: string) => void;
    onclose: (returnFocus: boolean) => void;
  }
  let { rows, x, y, label, onpick, onclose }: Props = $props();
  let el: HTMLDivElement;

  const items = () => [...el.querySelectorAll<HTMLElement>('[role^="menuitem"]:not([aria-disabled="true"])')];

  onMount(() => {
    const w = el.offsetWidth;
    const h = el.offsetHeight;
    el.style.left = `${Math.max(8, Math.min(x, innerWidth - w - 8))}px`;
    el.style.top = `${y + h > innerHeight - 8 ? Math.max(8, y - h) : y}px`;
    void tick().then(() => items()[0]?.focus());
    const press = (e: PointerEvent) => !el.contains(e.target as Node) && onclose(false);
    const away = () => onclose(false);
    document.addEventListener('pointerdown', press, true);
    addEventListener('blur', away);
    addEventListener('resize', away);
    document.addEventListener('scroll', away, true);
    return () => {
      document.removeEventListener('pointerdown', press, true);
      removeEventListener('blur', away);
      removeEventListener('resize', away);
      document.removeEventListener('scroll', away, true);
    };
  });

  function onKeydown(e: KeyboardEvent): void {
    const all = items();
    const i = all.indexOf(document.activeElement as HTMLElement);
    let next = -1;
    if (e.key === 'ArrowDown') next = (i + 1) % all.length;
    else if (e.key === 'ArrowUp') next = (i - 1 + all.length) % all.length;
    else if (e.key === 'Home') next = 0;
    else if (e.key === 'End') next = all.length - 1;
    else if (e.key === 'Escape') {
      e.preventDefault();
      e.stopPropagation();
      return onclose(true);
    } else if (e.key === 'Tab') {
      e.preventDefault();
      return onclose(true);
    } else if (e.key.length === 1 && /\S/.test(e.key)) {
      const k = e.key.toLowerCase();
      const from = all.slice(i + 1).concat(all.slice(0, i + 1));
      const hit = from.find((b) => b.textContent?.trim().toLowerCase().startsWith(k));
      if (hit) next = all.indexOf(hit);
    } else return;
    e.preventDefault();
    e.stopPropagation();
    all[next]?.focus();
  }

  function pick(r: Row): void {
    if (r.disabled) return;
    // Read the handler before closing: closing clears the menu state the props come from.
    const run = onpick;
    onclose(r.checked === undefined);
    run(r.id);
  }
</script>

<div bind:this={el} class="menu vmenu" role="menu" aria-label={label} tabindex="-1" onkeydown={onKeydown} oncontextmenu={(e) => e.preventDefault()}>
  {#each rows as r, i (typeof r === 'string' ? `sep${i}` : r.id)}
    {#if r === 'sep'}
      <div class="sep" role="separator"></div>
    {:else}
      <button
        type="button"
        role={r.checked === undefined ? 'menuitem' : 'menuitemradio'}
        aria-checked={r.checked === undefined ? undefined : r.checked}
        aria-disabled={r.disabled || undefined}
        class:danger={r.danger}
        tabindex="-1"
        onclick={() => pick(r)}
      >
        <span class="ic">
          {#if r.checked}<VIcon name="check" size={14} />{:else if r.icon}<VIcon name={r.icon} size={16} />{/if}
        </span>
        <span class="lb">{r.label}</span>
        {#if r.key}<kbd>{r.key}</kbd>{/if}
      </button>
    {/if}
  {/each}
</div>

<style>
  /* A raised sheet (vault.css .menu): 30 px items with 7 px corners, concentric with its 10 px; shortcut hints in
     tertiary ink with tabular figures; separators as hairlines with 4 px of air. */
  .vmenu {
    min-width: 220px;
  }
  button {
    display: flex;
    align-items: center;
    gap: var(--space-2);
    width: 100%;
    height: 30px;
    padding: 0 10px 0 6px;
    border: 0;
    border-radius: var(--radius-md);
    background: none;
    color: var(--text-primary);
    font-size: var(--text-md);
    text-align: left;
    cursor: default;
  }
  button:hover,
  button:focus-visible {
    background: var(--surface-hover);
    outline: none;
  }
  button:active:not([aria-disabled='true']) {
    background: var(--surface-pressed);
  }
  button:focus-visible {
    box-shadow: inset 0 0 0 var(--focus-w) var(--focus-ring);
  }
  button[aria-disabled='true'] {
    color: var(--text-disabled);
  }
  .danger {
    color: var(--danger);
  }
  .ic {
    display: grid;
    place-items: center;
    width: 20px;
    color: var(--text-secondary);
  }
  .danger .ic {
    color: inherit;
  }
  [aria-checked='true'] .ic {
    color: var(--accent);
  }
  .lb {
    flex: 1;
  }
  kbd {
    min-width: 0;
    padding: 0;
    background: none;
    box-shadow: none;
    color: var(--text-tertiary);
    font-size: var(--text-xs);
  }
  .sep {
    height: 1px;
    margin: var(--space-1) var(--space-2);
    background: var(--border);
  }
  @media (forced-colors: active) {
    button:focus-visible {
      outline: 2px solid Highlight;
    }
  }
</style>
