<script lang="ts">
  // One widget's card (WRK-005): loads the kind's component (a lazy chunk) behind a skeleton of the same size, so
  // nothing jumps. View mode: the widget works as usual; an options button (Settings, Refresh, Remove: WidgetMenu,
  // lazy) shows on hover or focus in the card's top corner. That corner is kept free: the widget's header row
  // (widgets/Head.svelte) ends --tools before the edge, so the button never covers a title or a value. Edit mode: the
  // content is inert, the whole card drags, the corner resizes, the bar has Settings and Remove.
  import type { Component } from 'svelte';
  import WIcon from './WIcon.svelte';
  import { isWidgetType, REFRESH_EVENT, SPECS, type Cfg, type Widget } from './model';
  import { loadWidget, type WidgetProps } from './widgets';

  let {
    widget,
    editing,
    narrow,
    ondown,
    onresize,
    onkey,
    onremove,
    onsettings,
    update,
    setCache,
  }: {
    widget: Widget;
    editing: boolean;
    narrow: boolean;
    ondown: (e: PointerEvent) => void;
    onresize: (e: PointerEvent) => void;
    onkey: (e: KeyboardEvent) => void;
    onremove: () => void;
    onsettings: () => void;
    update: (patch: Cfg, undo?: boolean) => void;
    setCache: (patch: Cfg) => void;
  } = $props();

  const known = $derived(isWidgetType(widget.type));
  const name = $derived(isWidgetType(widget.type) ? SPECS[widget.type].name : 'Widget');
  const live = $derived(isWidgetType(widget.type) && SPECS[widget.type].live);
  let View = $state.raw<Component<WidgetProps> | null>(null);
  // The name the card shows in its own header (a countdown's label, a feed's site), so edit mode and the menu use
  // the same words; the calendar's header is the month, so it keeps its kind's name.
  let body = $state<HTMLElement>();
  let shown = $state('');
  $effect(() => {
    void widget.cfg;
    void widget.cache;
    void View;
    void editing;
    shown = widget.type === 'calendar' ? '' : (body?.querySelector('.head h2')?.textContent?.trim() ?? '');
  });
  const label = $derived(widget.title || shown || name);
  let failed = $state(false);

  $effect(() => {
    const t = widget.type;
    if (!isWidgetType(t)) return;
    let alive = true;
    loadWidget(t)
      .then((c) => alive && (View = c))
      .catch(() => alive && (failed = true));
    return () => (alive = false);
  });

  // The edit-mode controls (EditBar.svelte, lazy): loaded the first time edit mode starts.
  let Bar = $state.raw<Component<any> | null>(barLoaded); // eslint-disable-line @typescript-eslint/no-explicit-any
  $effect(() => {
    if (editing && !Bar) void loadBar().then((c) => (Bar = c));
  });

  // The options menu (WidgetMenu.svelte, lazy): fetched when the pointer first comes over a card.
  let more: HTMLButtonElement | undefined = $state();
  let Menu = $state.raw<Component<any> | null>(menuLoaded); // eslint-disable-line @typescript-eslint/no-explicit-any
  let menuOpen = $state(false);
  function openMenu() {
    void loadMenu().then((c) => {
      Menu = c;
      menuOpen = true;
    });
  }
  function closeMenu(refocus: boolean) {
    menuOpen = false;
    if (refocus) more?.focus();
  }
  function onMoreKey(e: KeyboardEvent) {
    if (e.key === 'Delete' || e.key === 'Backspace') {
      e.preventDefault();
      onremove();
    } else if (e.key === 'ArrowDown') {
      e.preventDefault();
      openMenu();
    }
  }
  const refresh = () => dispatchEvent(new CustomEvent(REFRESH_EVENT, { detail: widget.id }));
</script>

<script lang="ts" module>
  import type { Component as C } from 'svelte';
  let barLoaded: C<any> | null = null; // eslint-disable-line @typescript-eslint/no-explicit-any
  let barPromise: Promise<C<any>> | null = null; // eslint-disable-line @typescript-eslint/no-explicit-any
  function loadBar() {
    barPromise ??= import('./EditBar.svelte').then((m) => (barLoaded = m.default));
    return barPromise;
  }
  let menuLoaded: C<any> | null = null; // eslint-disable-line @typescript-eslint/no-explicit-any
  let menuPromise: Promise<C<any>> | null = null; // eslint-disable-line @typescript-eslint/no-explicit-any
  function loadMenu() {
    menuPromise ??= import('./WidgetMenu.svelte').then((m) => (menuLoaded = m.default));
    return menuPromise;
  }
</script>

<!-- svelte-ignore a11y_no_noninteractive_tabindex, a11y_no_noninteractive_element_interactions -->
<article
  class="card lg frame"
  class:editing
  class:menu-open={menuOpen}
  tabindex={editing ? 0 : -1}
  aria-label={editing ? `${label}. Arrow keys move, Shift and arrow keys resize, Delete removes, Enter opens its settings` : label}
  aria-roledescription="widget"
  onpointerdown={ondown}
  onkeydown={onkey}
  onpointerenter={() => !editing && !Menu && void loadMenu()}
>
  <div class="body" inert={editing} bind:this={body}>
    {#if !known}
      <div class="note">This widget needs a newer version of Veyra.</div>
    {:else if failed}
      <div class="note">This widget could not load. Reload the page to try again.</div>
    {:else if View}
      <View {widget} {editing} {update} {setCache} openSettings={onsettings} />
    {:else}
      <div class="skeleton" aria-hidden="true"><span></span><span></span><span></span></div>
    {/if}
  </div>
  {#if editing}
    {#if Bar}<Bar {label} {known} {narrow} {onsettings} {onremove} {onresize} />{/if}
  {:else}
    <button
      bind:this={more}
      type="button"
      class="tool more"
      aria-label="Options for {label}"
      title="Options"
      aria-haspopup="menu"
      aria-expanded={menuOpen}
      aria-keyshortcuts="Delete"
      data-action="widget-menu"
      onclick={openMenu}
      onkeydown={onMoreKey}
    >
      <WIcon name="more" size={16} weight={2.6} />
    </button>
    {#if menuOpen && Menu && more}
      <Menu anchor={more} {label} {known} {live} {onsettings} onrefresh={refresh} {onremove} onclose={closeMenu} />
    {/if}
  {/if}
</article>

<style>
  .frame {
    /* The corner the options button takes: widget header rows end this far from the edge (Head.svelte). */
    --tools: 36px;
    position: relative;
    display: flex;
    flex-direction: column;
    width: 100%;
    height: 100%;
    overflow: hidden;
    container-type: size;
    transition:
      box-shadow var(--motion-standard) var(--ease-standard),
      translate var(--motion-standard) var(--ease-spring),
      scale var(--motion-standard) var(--ease-spring);
  }
  .body {
    flex: 1;
    min-height: 0;
    display: flex;
    flex-direction: column;
  }
  .note {
    margin: auto;
    padding: var(--space-4) var(--space-5);
    color: var(--text-secondary);
    font-size: var(--text-sm);
    text-align: center;
  }
  .skeleton {
    display: grid;
    gap: 10px;
    padding: 16px 18px;
  }
  .skeleton span {
    height: 10px;
    border-radius: 5px;
    background: linear-gradient(90deg, var(--skeleton) 30%, color-mix(in oklab, var(--skeleton), var(--text-primary) 4%) 50%, var(--skeleton) 70%) 0 0 / 300% 100%;
    animation: shimmer 1.6s linear infinite;
  }
  .skeleton span:first-child {
    width: 38%;
    margin-bottom: 6px;
  }
  .skeleton span:last-child {
    width: 64%;
  }
  @keyframes shimmer {
    to {
      background-position: -150% 0;
    }
  }

  /* Edit mode: a quiet accent rim, the whole card is the handle; the header row makes way for the bar. */
  .editing {
    cursor: grab;
    box-shadow:
      var(--rim),
      inset 0 0 0 1.5px color-mix(in oklab, var(--accent) 38%, var(--border)),
      0 1px 2px light-dark(rgb(19 18 26 / 0.04), rgb(0 0 0 / 0.2));
  }
  .editing .body {
    opacity: 0.6;
    filter: saturate(0.8);
  }
  .editing :global(.head) {
    visibility: hidden;
  }
  :global(.cell.own) .frame {
    cursor: grabbing;
    scale: 1.02;
    box-shadow: var(--rim), inset 0 0 0 1.5px var(--accent), var(--shadow-3);
  }
  /* View mode: a card lifts a little under the pointer (the shadow is the cell's, Grid.svelte). */
  :global(.grid:not(.editing) .cell:hover) .frame,
  .menu-open {
    translate: 0 -2px;
  }
  .tool {
    display: grid;
    place-items: center;
    width: 28px;
    height: 28px;
    padding: 0;
    border: 0;
    border-radius: var(--radius-md);
    background: transparent;
    color: var(--text-secondary);
    cursor: pointer;
    transition:
      background-color var(--motion-micro) var(--ease-standard),
      color var(--motion-micro) var(--ease-standard),
      opacity var(--motion-micro) var(--ease-standard);
  }
  .tool:hover,
  .tool[aria-expanded='true'] {
    background: var(--surface-hover);
    color: var(--text-primary);
    transition-duration: var(--motion-instant);
  }
  /* View mode: the options button appears on hover or when the card has the focus, in the corner kept free. */
  .more {
    position: absolute;
    top: 8px;
    inset-inline-end: 8px;
    opacity: 0;
  }
  .frame:hover .more,
  .frame:focus-within .more,
  .menu-open .more {
    opacity: 1;
  }
  @media (hover: none) {
    .more {
      opacity: 1;
    }
  }
  @media (prefers-reduced-motion: reduce) {
    .skeleton span {
      animation: none;
    }
  }
</style>
