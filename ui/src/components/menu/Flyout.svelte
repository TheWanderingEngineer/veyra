<script lang="ts">
  // A submenu's flyout (UI-052): the list of a menu item with a "›", shown next to its menu (lib/submenu.ts has the
  // behaviour, the menu that owns it drives it). This draws the sheet, places it (placeFlyout: right, left, or over
  // the menu where the sidebar has no room; level with its item; scrolling when long) and handles the keys inside it:
  // Up / Down / Home / End move, Enter / Space activate (the items are the owner's buttons), Left / Esc close it back
  // to its item, Tab closes the whole menu. The owner renders the items (its own styles apply) as |children|.
  // The link between the two (owner's brief: a small, clean visual link): while the flyout is open its item is
  // selected (data-fly on the item, its side as value): an accent tint and a 2 px accent bar on its start edge, its
  // chevron in the accent (turned down when the flyout hangs under it). The flyout's edge takes the accent and a small
  // caret on that edge points at the item (on the row, under its chevron when the flyout hangs below); the flyout
  // grows out of the caret (transform-origin there). Transform and opacity only.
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
  let caret: HTMLSpanElement | undefined;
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
    // The caret: on the edge facing the item, level with its row (beside the menu) or under its chevron (over it:
    // below the item, or above it when there is no room below; none when it covers the item).
    const w = el.offsetWidth;
    const h = Math.min(el.scrollHeight + 2, p.maxHeight);
    const clamp = (v: number, a: number, b: number) => Math.round(Math.max(a, Math.min(b, v)));
    const dir =
      p.side === 'right' ? 'left' : p.side === 'left' ? 'right' : p.y >= item.bottom - 4 ? 'up' : p.y + h <= item.top + 4 ? 'down' : '';
    const across = dir === 'up' || dir === 'down';
    const cx = across ? clamp(item.right - 22, p.x + 16, p.x + w - 16) : dir === 'right' ? p.x + w : p.x;
    const cy = across ? (dir === 'up' ? p.y : p.y + h) : clamp((item.top + item.bottom) / 2, p.y + 14, p.y + h - 14);
    if (caret) {
      // A corner pointing up, left (at the menu on its left), right or down.
      caret.hidden = !dir;
      caret.style.setProperty('--caret-r', `${({ up: 45, left: -45, right: 135, down: 225 } as Record<string, number>)[dir] ?? 45}deg`);
      caret.style.left = `${cx}px`;
      caret.style.top = `${cy}px`;
    }
    el.style.setProperty('--fly-o', `${cx - p.x}px ${cy - p.y}px`);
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

<span bind:this={caret} class="fly-caret" class:still class:shown aria-hidden="true"></span>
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
  /* The link (see the top): the flyout's edge and the caret take the accent, mixed into the hairline so a pale or ink
     accent still reads (Onyx, Contrast). */
  .flyout,
  .fly-caret {
    --fly-edge: color-mix(in oklab, var(--accent) 70%, var(--border-strong));
  }
  .flyout {
    border-color: var(--fly-edge);
  }
  /* A square turned so one corner points at the item, only its outer half drawn (with the flyout's face, over the
     flyout's edge): a caret that continues the edge. */
  .fly-caret {
    position: fixed;
    left: 0;
    top: 0;
    z-index: 12;
    width: 14px;
    height: 14px;
    margin: -7px 0 0 -7px;
    box-sizing: border-box;
    border: 1.5px solid var(--fly-edge);
    border-right: 0;
    border-bottom: 0;
    border-top-left-radius: 2px;
    background: var(--surface-raised);
    clip-path: polygon(0 0, 100% 0, 100% 3px, 3px 100%, 0 100%);
    rotate: var(--caret-r, 45deg);
    pointer-events: none;
    opacity: 0;
  }
  .fly-caret.shown {
    opacity: 1;
    animation: flyout-fade var(--motion-standard) var(--ease-out);
  }
  /* Its item, while it is open: selected (over the menu's own hover and expanded faces). */
  :global([role^='menuitem'][data-fly][data-fly][aria-expanded]) {
    background: color-mix(in oklab, var(--accent) 20%, transparent);
    box-shadow: inset 2px 0 0 var(--accent);
    transition-duration: var(--motion-instant);
  }
  :global([role^='menuitem'][data-fly][data-fly][aria-expanded] :is(.glyph, .chev)) {
    color: var(--accent);
  }
  :global([role^='menuitem'][aria-haspopup] .chev) {
    transition: rotate var(--motion-micro) var(--ease-out);
  }
  :global([role^='menuitem'][data-fly='over'][data-fly][aria-expanded] .chev) {
    rotate: 90deg;
  }
  .flyout[data-side='left'] {
    --fly-from: 6px 0;
  }
  /* Over its menu (no room beside it): a deeper shadow keeps the two sheets apart; it drops in a little. */
  .flyout[data-side='over'] {
    --fly-from: 0 -4px;
    /* As narrow as its list allows: it covers less of the menu. */
    min-width: 132px;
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
    .fly-caret {
      border-color: CanvasText;
      background: Canvas;
    }
    :global([role^='menuitem'][data-fly][data-fly][aria-expanded]) {
      outline: 2px solid Highlight;
      outline-offset: -2px;
    }
  }
</style>
