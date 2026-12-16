<script lang="ts">
  // A submenu's flyout (UI-052): the list of a menu item with a "›", shown next to its menu (lib/submenu.ts has the
  // behaviour, the menu that owns it drives it). This draws the sheet, places it (placeFlyout: right, left, or over
  // the menu where the sidebar has no room; level with its item; scrolling when long) and handles the keys inside it:
  // Up / Down / Home / End move, Enter / Space activate (the items are the owner's buttons), Left / Esc close it back
  // to its item, Tab closes the whole menu. The owner renders the items (its own styles apply) as |children|.
  // The link between the two: while the flyout is open its item stays lit in the accent (data-fly on the item, its
  // side as value), with an accent edge facing the flyout, and the flyout grows out of that row (transform-origin on the
  // row's middle) with a matching accent pip on its own edge: one bridge across the seam.
  import { onMount, tick, type Snippet } from 'svelte';
  import { placeFlyout, type Placement } from '../../lib/submenu';

  let {
    anchor,
    menu,
    label,
    id,
    focus = false,
    onElement,
    onClose,
    onTab,
    onEnter,
    class: extra = '',
    children,
  }: {
    /** The item whose list this is. */
    anchor: HTMLElement;
    /** The menu the item is in. */
    menu: HTMLElement;
    label: string;
    id: string;
    /** Opened with the keyboard: the focus goes to the first item. */
    focus?: boolean;
    /** Its element: shown (|on|), then gone. A callback rather than a bindable prop, whose runtime support would land
     *  in the sidebar's eager bundle. */
    onElement: (el: HTMLDivElement, on: boolean) => void;
    /** Left / Esc: close, the focus back on |anchor|. */
    onClose: () => void;
    /** Tab: the whole menu closes. */
    onTab: () => void;
    /** The pointer came in (the owner's hover intent keeps it open). */
    onEnter: () => void;
    class?: string;
    children: Snippet;
  } = $props();

  let element: HTMLDivElement | undefined;
  let side = $state<Placement['side']>('right');
  /** Placed: the entrance runs from its side (an animation started after placing, so it knows the side). */
  let shown = $state(false);
  const still = matchMedia('(prefers-reduced-motion: reduce)').matches;

  const items = () => [...(element?.querySelectorAll<HTMLElement>('[role^="menuitem"]:not([aria-disabled="true"])') ?? [])];

  function place() {
    const el = element;
    if (!el || !anchor.isConnected) return;
    const at = () =>
      placeFlyout(anchor.getBoundingClientRect(), menu.getBoundingClientRect(), { width: el.offsetWidth, height: el.scrollHeight + 2 }, {
        width: innerWidth,
        height: innerHeight,
      });
    el.style.maxWidth = '';
    const item = anchor.getBoundingClientRect();
    let p = at();
    // Over the menu (a narrow sidebar): narrower, so the start of the menu's rows stays in sight; measured again (a
    // long label may wrap).
    if (p.maxWidth && el.offsetWidth > p.maxWidth) {
      el.style.maxWidth = `${p.maxWidth}px`;
      p = at();
    }
    side = p.side;
    anchor.setAttribute('data-fly', p.side);
    const o = { x: p.side === 'left' ? el.offsetWidth : 0, y: Math.round(Math.max(8, (item.top + item.bottom) / 2 - p.y)) };
    el.style.setProperty('--fly-o', `${o.x}px ${o.y}px`);
    el.style.setProperty('--fly-y', `${o.y}px`);
    el.style.left = `${p.x}px`;
    el.style.top = `${p.y}px`;
    el.style.maxHeight = `${p.maxHeight}px`;
    shown = true;
  }

  onMount(() => {
    const el = element!;
    onElement(el, true);
    place();
    if (focus) void tick().then(() => items()[0]?.focus({ preventScroll: true }));
    // The list can change while open (loading, then the documents): placed again.
    const ro = new ResizeObserver(() => place());
    ro.observe(el);
    return () => {
      ro.disconnect();
      anchor.removeAttribute('data-fly');
      onElement(el, false);
      // Closed by the pointer while the keyboard focus was inside: the focus goes back to the item, so the menu's
      // keys keep working.
      if (el.contains(document.activeElement)) anchor.focus({ preventScroll: true });
    };
  });

  function onKeydown(e: KeyboardEvent) {
    const all = items();
    const i = all.indexOf(document.activeElement as HTMLElement);
    let next = -1;
    switch (e.key) {
      case 'ArrowDown':
        next = (i + 1) % all.length;
        break;
      case 'ArrowUp':
        next = i < 0 ? all.length - 1 : (i - 1 + all.length) % all.length;
        break;
      case 'Home':
        next = 0;
        break;
      case 'End':
        next = all.length - 1;
        break;
      case 'ArrowLeft':
      case 'Escape':
        e.preventDefault();
        e.stopPropagation();
        anchor.focus({ preventScroll: true });
        onClose();
        return;
      case 'ArrowRight':
        e.preventDefault();
        e.stopPropagation();
        return;
      case 'Tab':
        e.preventDefault();
        e.stopPropagation();
        onTab();
        return;
      default:
        return;
    }
    e.preventDefault();
    e.stopPropagation();
    all[next]?.focus({ preventScroll: false });
  }
</script>

<svelte:window onresize={place} />

<!-- svelte-ignore a11y_no_noninteractive_element_interactions -->
<div
  bind:this={element}
  {id}
  class="flyout {extra}"
  class:still
  class:shown
  role="menu"
  tabindex="-1"
  aria-label={label}
  data-side={side}
  onkeydown={onKeydown}
  onpointerenter={onEnter}
  onpointermove={onEnter}
>
  {@render children()}
</div>

<style>
  /* A raised sheet like its menu (docs/design/REDESIGN.md, "Menus"), one step above it (it may overlap it in a narrow
     sidebar). It slides in a few pixels from its menu's side. */
  .flyout {
    position: fixed;
    left: 0;
    top: 0;
    z-index: 11;
    width: max-content;
    min-width: 176px;
    max-width: min(264px, calc(100vw - 8px));
    overflow-y: auto;
    overscroll-behavior: contain;
    padding: var(--space-1);
    border: var(--border-w) solid var(--border);
    border-radius: var(--radius-lg);
    background: var(--surface-raised);
    box-shadow: var(--rim), var(--shadow-popover);
    scrollbar-width: thin;
    scrollbar-color: var(--border-strong) transparent;
    opacity: 0;
  }
  .flyout.shown {
    opacity: 1;
    transform-origin: var(--fly-o, 0 0);
    animation: flyout-in var(--motion-standard) var(--ease-out);
  }
  /* It grows out of its item's row: from that point, a short fade, a few pixels and 96 %. */
  @keyframes flyout-in {
    from {
      opacity: 0;
      scale: 0.96;
      translate: var(--fly-from, -6px 0);
    }
  }
  /* The pip on its edge, level with its item's row: the other half of the bridge (the row's accent edge). */
  .flyout:is([data-side='right'], [data-side='left'])::before {
    content: '';
    position: absolute;
    top: calc(var(--fly-y, 16px) - 7px);
    left: 0;
    width: 2px;
    height: 14px;
    border-radius: 0 2px 2px 0;
    background: var(--accent);
  }
  .flyout[data-side='left']::before {
    left: auto;
    right: 0;
    border-radius: 2px 0 0 2px;
  }
  /* Its item, while it is open: lit in the accent (over the menu's own hover and pressed faces), its icon and chevron
     in the accent, an accent edge on the side of the flyout. */
  :global([role^='menuitem'][data-fly][data-fly]) {
    background: var(--accent-soft);
    transition-duration: var(--motion-instant);
  }
  :global([role^='menuitem'][data-fly='right'][data-fly]) {
    box-shadow: inset -2px 0 0 var(--accent);
  }
  :global([role^='menuitem'][data-fly='left'][data-fly]) {
    box-shadow: inset 2px 0 0 var(--accent);
  }
  :global([role^='menuitem'][data-fly] :is(.glyph, .chev)) {
    color: var(--accent);
  }
  .flyout[data-side='left'] {
    --fly-from: 6px 0;
  }
  /* Over its menu (no room beside it): a deeper shadow keeps the two sheets apart; it drops in a little. */
  .flyout[data-side='over'] {
    --fly-from: 0 -4px;
    box-shadow:
      var(--rim),
      var(--shadow-popover),
      0 10px 28px rgb(0 0 0 / 0.28);
  }
  .flyout.still {
    --fly-from: 0 0;
    animation-name: flyout-fade;
  }
  @keyframes flyout-fade {
    from {
      opacity: 0;
    }
  }
  .flyout:focus-visible {
    outline: none;
  }
  @media (forced-colors: active) {
    .flyout {
      border-color: CanvasText;
    }
    :global([role^='menuitem'][data-fly][data-fly]) {
      outline: 2px solid Highlight;
      outline-offset: -2px;
    }
  }
</style>
