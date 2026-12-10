<script lang="ts">
  // A widget's options in view mode (WRK-005), a lazy chunk: a light-dismiss popover in the top layer (so the card's
  // rounded clip never cuts it), placed under the card's options button. Settings, Refresh (live widgets) and Remove
  // (undo from the notice or Ctrl/Cmd+Z). Arrow keys move between the items; Esc or a press outside closes it and
  // gives the focus back to the button.
  import { onMount } from 'svelte';
  import WIcon from './WIcon.svelte';
  import './icons-more';

  let {
    anchor,
    label,
    known,
    live,
    onsettings,
    onrefresh,
    onremove,
    onclose,
  }: {
    anchor: HTMLElement;
    label: string;
    known: boolean;
    live: boolean;
    onsettings: () => void;
    onrefresh: () => void;
    onremove: () => void;
    onclose: (refocus: boolean) => void;
  } = $props();

  let el: HTMLDivElement;
  const W = 188;
  let x = $state(0);
  let y = $state(0);
  let chosen = false;

  function place() {
    const r = anchor.getBoundingClientRect();
    const rtl = getComputedStyle(anchor).direction === 'rtl';
    const left = rtl ? r.left : r.right - W;
    x = Math.round(Math.min(Math.max(8, left), innerWidth - W - 8));
    const h = el.offsetHeight || 120;
    // Below the button, or above it when the window ends first.
    y = Math.round(r.bottom + 6 + h > innerHeight - 8 ? Math.max(8, r.top - 6 - h) : r.bottom + 6);
  }

  onMount(() => {
    el.showPopover();
    place();
    el.querySelector<HTMLElement>('[role="menuitem"]')?.focus();
    const close = () => el.matches(':popover-open') && el.hidePopover();
    addEventListener('resize', close);
    addEventListener('scroll', close, { passive: true });
    return () => {
      removeEventListener('resize', close);
      removeEventListener('scroll', close);
    };
  });

  const run = (fn: () => void) => () => {
    chosen = true;
    el.hidePopover();
    fn();
  };

  function key(e: KeyboardEvent) {
    const items = [...el.querySelectorAll<HTMLElement>('[role="menuitem"]')];
    const i = items.indexOf(document.activeElement as HTMLElement);
    let next = -1;
    if (e.key === 'ArrowDown') next = (i + 1) % items.length;
    else if (e.key === 'ArrowUp') next = (i - 1 + items.length) % items.length;
    else if (e.key === 'Home') next = 0;
    else if (e.key === 'End') next = items.length - 1;
    else if (e.key === 'Tab') {
      el.hidePopover();
      return;
    } else return;
    e.preventDefault();
    e.stopPropagation();
    items[next]?.focus();
  }
</script>

<div
  bind:this={el}
  popover="auto"
  class="wmenu"
  role="menu"
  tabindex="-1"
  aria-label="Options for {label}"
  style:left="{x}px"
  style:top="{y}px"
  ontoggle={(e) => e.newState === 'closed' && onclose(!chosen)}
  onkeydown={key}
>
  {#if known}
    <button type="button" role="menuitem" class="item" data-item="settings" onclick={run(onsettings)}>
      <WIcon name="settings" size={16} /><span>Settings</span>
    </button>
  {/if}
  {#if live}
    <button type="button" role="menuitem" class="item" data-item="refresh" onclick={run(onrefresh)}>
      <WIcon name="refresh" size={16} /><span>Refresh now</span>
    </button>
  {/if}
  {#if known || live}<hr />{/if}
  <button type="button" role="menuitem" class="item danger" data-item="remove" aria-keyshortcuts="Delete" onclick={run(onremove)}>
    <WIcon name="trash" size={16} /><span>Remove</span>
  </button>
</div>

<style>
  .wmenu {
    position: fixed;
    inset: auto;
    width: 188px;
    margin: 0;
    padding: 5px;
    border: 0;
    border-radius: var(--radius-lg);
    /* Opaque (not the finishes' glass): it opens over a widget's numbers, which must not show through. */
    background: var(--surface-raised);
    box-shadow: var(--rim), inset 0 0 0 var(--border-w) var(--border), var(--shadow-popover);
    color: var(--text-primary);
    transform-origin: 100% 0;
    transition:
      opacity var(--motion-micro) var(--ease-out),
      scale var(--motion-standard) var(--ease-spring),
      translate var(--motion-standard) var(--ease-spring);
    @starting-style {
      opacity: 0;
      scale: 0.96;
      translate: 0 -4px;
    }
  }
  .item {
    display: flex;
    align-items: center;
    gap: 10px;
    width: 100%;
    height: 32px;
    padding: 0 10px;
    border: 0;
    border-radius: calc(var(--radius-lg) - 4px);
    background: transparent;
    color: var(--text-primary);
    font-size: var(--text-md);
    text-align: start;
    cursor: pointer;
    transition: background-color var(--motion-micro) var(--ease-standard);
  }
  .item :global(.wicon) {
    color: var(--text-secondary);
  }
  .item span {
    flex: 1;
    min-width: 0;
    overflow: hidden;
    white-space: nowrap;
    text-overflow: ellipsis;
  }
  .item:hover,
  .item:focus-visible {
    outline: none;
    background: var(--surface-hover);
    transition-duration: var(--motion-instant);
  }
  .item:focus-visible {
    box-shadow: inset 0 0 0 1.5px var(--focus-ring);
  }
  .danger,
  .danger :global(.wicon) {
    color: var(--danger);
  }
  .danger:hover,
  .danger:focus-visible {
    background: color-mix(in oklab, var(--danger) 10%, transparent);
  }
  hr {
    height: 1px;
    margin: 4px 6px;
    border: 0;
    background: var(--border);
  }
</style>
